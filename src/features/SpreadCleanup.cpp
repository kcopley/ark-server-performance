// Spread clean-up: Unreal's garbage collection, a little every tick instead of all in one.
// Two features in one file, each with its own switch, because they share the same two hooks.
//
// What ARK does
//   From time to time it looks for objects nothing uses any more (the search) and deletes them. It asks Unreal to do
//   all of it in one tick, which can take a few hundred ms.
//
// What this changes
//   SpreadDeleting   Asks Unreal for a clean-up that isn't a full one, so Unreal deletes the objects over the next
//                    ticks. Each tick gets 3 ms for it, or 10% of a normal tick if that is more, and then 15 ms at most.
//                    If a clean-up isn't done after 20 seconds, this climbs to 25 ms over the next 20.
//   SpreadSearch     Turns on Unreal's own setting for spreading the search (gc.AllowIncrementalReachability).
//                    With SpreadDeleting off, everything it found is still deleted in one go.
//
// Side effects
//   SpreadDeleting   Memory is freed over seconds instead of at once, or over about a minute on a busy server.
//   SpreadSearch     Unreal calls it experimental. An object still in use could be deleted. That can crash the server or
//                    make things disappear, and the loss could be saved.
//
// ARK functions hooked
//   TryCollectGarbage          the start of a clean-up
//   IncrementalPurgeGarbage    one tick's deleting

#include "Features.h"

#include <algorithm>

namespace
{
    constexpr const char* kSearchPending = "Global.IsIncrementalReachabilityAnalysisPending()";
    constexpr const char* kDeletingPending = "Global.IsIncrementalPurgePending()";
    constexpr const char* kSearchSetting = "Global.GAllowIncrementalReachability";

    constexpr Limits kBudget = { 0.5, 50.0 };        // ms per tick
    constexpr Limits kBudgetPercent = { 0.0, 50.0 }; // of a normal tick
    constexpr Limits kMost = { 0.5, 50.0 };         // ms. ARK itself never gives more than 50
    constexpr double kNormalBudget = 3.0, kNormalPercent = 10.0, kNormalMost = 25.0;
    constexpr double kPatience = 20.0, kClimb = 20.0; // seconds
    constexpr double kMostFromPercent = 15.0;       // ms, so that a clean-up never makes a slow server much slower
    constexpr double kFreeze = 500.0;               // ms. A tick this long isn't normal, it's a save or a freeze
    constexpr double kSmoothing = 0.02;             // how much each tick counts for the normal one, so about the last 50 do
    constexpr double kTooLong = 120000.0;           // ms

    double g_config_budget = kNormalBudget, g_budget_ms = kNormalBudget;
    double g_most_ms = kNormalMost;
    double g_tick_share = kNormalPercent / 100.0;
    double g_normal_tick_ms = 0.0;
    const unsigned char* g_search_setting = nullptr; // null while SpreadSearch isn't enabled
    bool g_spreading = false;    // this clean-up's deleting is spread. Stays so if it's turned off halfway
    bool g_delete_whole = false; // this clean-up's search is spread, its deleting isn't
    bool g_warned = false;       // that this clean-up takes too long
    Clock::time_point g_started;
    long long g_cleanups = 0, g_spread_cleanups = 0;
    double g_longest_s = 0.0;

    // With many players the ticks are long and few, and 3 ms never catches up. So it's a part of the tick if that is more,
    // and it climbs while a clean-up goes on for long
    double BudgetNow()
    {
        const double start = (std::max)(g_budget_ms, (std::min)(kMostFromPercent, g_normal_tick_ms * g_tick_share));
        if (!g_spreading || start >= g_most_ms) return start;
        return start + (g_most_ms - start) * std::clamp((MsSince(g_started) / 1000.0 - kPatience) / kClimb, 0.0, 1.0);
    }

    bool SearchIsSpread() { return g_search_setting && *g_search_setting != 0; }
    bool SearchPending() { return NativeCall<bool>(nullptr, kSearchPending); } // also when someone else turned the setting on
    bool DeletingPending() { return NativeCall<bool>(nullptr, kDeletingPending); }
}

DECLARE_HOOK(Cleanup_TryCollect, bool, int, bool);
bool Hook_Cleanup_TryCollect(int keep_flags, bool full)
{
    if (!OnGameThread()) return Cleanup_TryCollect_original(keep_flags, full);
    const bool spread_deleting = full && SpreadDeletingFeature().On;
    // Unreal doesn't spread the search of a full clean-up. So it gets one that isn't, and the hook below deletes everything at once
    const bool only_search = full && !spread_deleting && SearchIsSpread();
    const bool done = Cleanup_TryCollect_original(keep_flags, spread_deleting || only_search ? false : full);
    if (done)
    {
        g_spreading = SpreadDeletingFeature().On; // also when another plugin already made it one that isn't full
        g_delete_whole = only_search;
        g_started = Clock::now();
        g_warned = false;
        ++g_cleanups;
        if (g_spreading) ++g_spread_cleanups;
    }
    return done;
}

constexpr double kNoLimit = 1e9; // seconds. Still a limit to Unreal, which only tidies its memory afterwards when there is one

DECLARE_HOOK(Cleanup_Purge, void, bool, double);
void Hook_Cleanup_Purge(bool use_limit, double seconds)
{
    if (use_limit && OnGameThread())
    {
        if (g_delete_whole)
        {
            try { if (!SearchPending()) seconds = kNoLimit; } catch (...) {} // an exception that leaves a hook ends the server
        }
        else if (g_spreading || SpreadDeletingFeature().On) seconds = (std::min)(seconds, BudgetNow() / 1000.0);
    }
    Cleanup_Purge_original(use_limit, seconds);
}

namespace
{
    // Both features need these two. Whichever starts first puts them in
    Hook g_hooks[] = {
        HOOK("Global.TryCollectGarbage(EObjectFlags,bool)", Cleanup_TryCollect),
        HOOK("Global.IncrementalPurgeGarbage(bool,double)", Cleanup_Purge),
    };

    class SpreadDeleting : public Feature
    {
    public:
        SpreadDeleting() : Feature("SpreadDeleting", "deleting", "ARK_SPREAD_DELETING_PLUGIN", true) {}

        void ReadConfig(const ConfigBlock& block) override
        {
            g_config_budget = g_budget_ms = block.Number("BudgetMs", kNormalBudget, kBudget);
            g_most_ms = block.Number("MaxMs", kNormalMost, kMost);
            g_tick_share = block.Number("BudgetPercentOfTick", kNormalPercent, kBudgetPercent) / 100.0;
        }
        GameNames::List Needs() const override { return { { kDeletingPending, kSearchPending } }; }
        std::span<Hook> Hooks() override { return g_hooks; }
        void SetOn(bool on) override
        {
            Feature::SetOn(on);
            g_budget_ms = g_config_budget;
        }
        std::string SetValue(double ms) override
        {
            if (!kBudget.Allow(ms)) return UseANumber(kBudget, "ms");
            SetOn(true);
            g_budget_ms = ms;
            return "";
        }
        void EndTick(double ms) override
        {
            if (ms < kFreeze) g_normal_tick_ms += (ms - g_normal_tick_ms) * kSmoothing;
            if (!g_spreading) return;
            if (!DeletingPending() && !SearchPending())
            {
                g_spreading = false;
                g_longest_s = (std::max)(g_longest_s, MsSince(g_started) / 1000.0);
            }
            else if (!g_warned && MsSince(g_started) > kTooLong)
            {
                g_warned = true;
                Log::GetLog()->warn("A clean-up has been going on for 2 minutes. ARK starts no new one until it ends, so memory can grow. "
                                    "A higher MaxMs in SpreadDeleting makes it quicker");
            }
        }
        void ResetCounters() override { g_cleanups = g_spread_cleanups = 0; g_longest_s = 0.0; }
        std::string Details() const override
        {
            char line[200];
            std::snprintf(line, sizeof(line), "At most %.1f ms per tick now (up to %.0f), %lld of %lld clean-ups spread, the longest took %.0f s%s", BudgetNow(), (std::max)(g_most_ms, BudgetNow()), g_spread_cleanups, g_cleanups,
                          g_longest_s, g_spreading ? (", one has been going on for " + std::to_string(static_cast<int>(MsSince(g_started) / 1000.0)) + " s").c_str() : "");
            return line;
        }
    } g_deleting;

    class SpreadSearch : public Feature
    {
    public:
        SpreadSearch() : Feature("SpreadSearch", "search", "ARK_SPREAD_SEARCH_PLUGIN", false) {}

        GameNames::List Needs() const override
        {
            GameNames::List list{ { kSearchPending, kSearchSetting } };
            list.Add({ kNamesForText });
            list.Add({ kNamesForConsoleCommand });
            return list;
        }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            // Unreal keeps some of its switches as one byte and some as four. The first byte says enough for both
            g_search_setting = static_cast<const unsigned char*>(GetDataAddress(kSearchSetting));
            return g_search_setting ? "" : "Unreal's setting for this wasn't found";
        }
        // Unreal looks at the setting at every step of a search, and one that is switched off halfway may never end.
        // So it's only changed between two searches.
        void BeginTick(UWorld*) override
        {
            if (m_check_due)
            {
                m_check_due = false;
                if (On && !SearchIsSpread()) return Fail("Unreal didn't take the console command");
            }
            if (On == m_applied || SearchPending()) return;
            m_applied = On;
            if (On) m_before = SearchIsSpread();
            ConsoleCommand(std::string("gc.AllowIncrementalReachability ") + (On || m_before ? "1" : "0"));
            m_check_due = true;
            if (On) Log::GetLog()->warn("SpreadSearch is on. Unreal calls it experimental, so keep backups. If the server crashes or things disappear, turn this off first");
        }
        std::string Details() const override
        {
            return std::string("Unreal's setting is ") + (SearchIsSpread() ? "on" : "off") + (On != m_applied ? " and changes after the current search" : "");
        }

    private:
        bool m_applied = false;   // what the console command was last sent for
        bool m_check_due = false; // see at the next tick whether it worked
        bool m_before = false;    // what the setting was
    } g_search;
}

Feature& SpreadDeletingFeature() { return g_deleting; }
Feature& SpreadSearchFeature() { return g_search; }
