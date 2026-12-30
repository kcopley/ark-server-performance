// Spread clean-up: Unreal's garbage collection, a little every tick instead of all in one. Two features, each with its own switch.
//
// What ARK does
//   About once every few minutes it looks for objects nothing uses any more (the search) and deletes them. It asks
//   Unreal to do all of it in one tick, which can take a few hundred ms.
//
// What this changes
//   SpreadDeleting   Asks Unreal for a clean-up that isn't a full one, so Unreal deletes the objects over the next
//                    ticks. Each tick gets 3 ms for it, or 10% of a usual tick if that is more, and 15 ms at most.
//   SpreadSearch     Turns on Unreal's own setting for spreading the search (gc.AllowIncrementalReachability).
//                    With SpreadDeleting off, everything it found is still deleted in one go.
//
// Side effects
//   SpreadDeleting   Memory is given back over some seconds instead of right away.
//   SpreadSearch     Unreal calls it experimental. If a mod or plugin keeps an object in a way the search doesn't notice,
//                    the object can be deleted while it's still in use, and the server can crash.
//
// ARK functions hooked
//   TryCollectGarbage          the start of a clean-up
//   IncrementalPurgeGarbage    one tick's deleting

#include "Features.h"
#include "GameNames.h"

#include <algorithm>

namespace
{
    constexpr const char* kSearchPending = "Global.IsIncrementalReachabilityAnalysisPending()";
    constexpr const char* kSearchSetting = "Global.GAllowIncrementalReachability";
    constexpr double kMostMs = 15.0; // the most that BudgetPercentOfTick can add up to

    double g_config_budget = 3.0, g_budget_ms = 3.0;
    double g_tick_share = 0.10;
    double g_usual_tick_ms = 0.0;
    const int* g_search_setting = nullptr;
    bool g_can_ask_search = false; // whether a search is still going
    bool g_spreading = false;      // this clean-up's deleting is spread. Stays so if it's turned off halfway
    bool g_delete_whole = false;   // this clean-up's search is spread, its deleting isn't
    long long g_cleanups = 0, g_spread_cleanups = 0;

    // With many players the ticks are long and few, and 3 ms never catches up
    double BudgetNow() { return (std::max)(g_budget_ms, (std::min)(kMostMs, g_usual_tick_ms * g_tick_share)); }

    bool SearchIsSpread() { return g_search_setting && (*g_search_setting & 0xff) != 0; }
    bool SearchPending() { return g_can_ask_search && NativeCall<bool>(nullptr, kSearchPending); }
    bool DeletingPending() { return NativeCall<bool>(nullptr, "Global.IsIncrementalPurgePending()"); }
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
        g_spreading = spread_deleting;
        g_delete_whole = only_search;
        ++g_cleanups;
        if (spread_deleting) ++g_spread_cleanups;
    }
    return done;
}

DECLARE_HOOK(Cleanup_Purge, void, bool, double);
void Hook_Cleanup_Purge(bool use_limit, double seconds)
{
    if (use_limit && OnGameThread())
    {
        if (g_delete_whole)
        {
            if (!SearchPending()) seconds = 1e9; // still a limit, because Unreal only tidies its memory afterwards when there is one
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
            g_config_budget = g_budget_ms = block.Number("BudgetMs", 3.0, 0.5, 50.0);
            g_tick_share = block.Number("BudgetPercentOfTick", 10.0, 0.0, 50.0) / 100.0;
        }
        std::vector<std::string> Names() const override { return { "Global.IsIncrementalPurgePending()" }; }
        std::span<Hook> Hooks() override { return g_hooks; }
        void SetOn(bool on) override
        {
            On = on;
            g_budget_ms = g_config_budget;
        }
        std::string SetValue(double ms) override
        {
            if (ms < 0.5 || ms > 50.0) return "Say 0.5 to 50 ms. ";
            SetOn(true);
            g_budget_ms = ms;
            return "";
        }
        void EndTick(double ms) override
        {
            if (ms < 500.0) g_usual_tick_ms += (ms - g_usual_tick_ms) * 0.02; // freezes left out
            if (g_spreading && !DeletingPending() && !SearchPending()) g_spreading = false;
        }
        std::string Details() const override
        {
            char line[200];
            std::snprintf(line, sizeof(line), "At most %.1f ms per tick, %lld of %lld clean-ups spread%s", BudgetNow(), g_spread_cleanups, g_cleanups, g_spreading ? ", one is going on now" : "");
            return line;
        }
    } g_deleting;

    class SpreadSearch : public Feature
    {
    public:
        SpreadSearch() : Feature("SpreadSearch", "search", "ARK_SPREAD_SEARCH_PLUGIN", true) {}

        std::vector<std::string> Names() const override
        {
            std::vector<std::string> names = { kSearchPending, kSearchSetting };
            names.insert(names.end(), kConsoleNames.begin(), kConsoleNames.end());
            return names;
        }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            (void)GetAddress(kSearchPending);
            g_search_setting = static_cast<const int*>(GetDataAddress(kSearchSetting));
            g_can_ask_search = g_search_setting != nullptr;
            return g_can_ask_search ? "" : "Unreal's setting for this wasn't found";
        }
        void SetOn(bool on) override
        {
            if (on == On) return;
            if (on && !m_due) m_before = SearchIsSpread();
            On = on;
            m_due = true;
        }
        // Unreal looks at the setting at every step of a search, and one that is switched off halfway may never end.
        // So it's only changed between two searches.
        void BeginTick(UWorld*) override
        {
            if (!m_due || SearchPending()) return;
            m_due = false;
            ConsoleCommand(std::string("gc.AllowIncrementalReachability ") + (On || m_before ? "1" : "0"));
            if (On) Log::GetLog()->warn("SpreadSearch is on. Unreal calls it experimental, so keep backups. If the server crashes or things go missing, turn this off first");
        }
        std::string Details() const override
        {
            return std::string("Unreal's setting is ") + (SearchIsSpread() ? "on" : "off") + (m_due ? " and changes after the current search" : "");
        }

    private:
        bool m_due = false;    // the setting still has to be changed
        bool m_before = false; // what it was
    } g_search;
}

Feature& SpreadDeletingFeature() { return g_deleting; }
Feature& SpreadSearchFeature() { return g_search; }
