// Waking creatures: less time per tick for waking up stasised creatures.
//
// What ARK does
//   When a player gets near, the creatures there come out of stasis. On the Island ARK wakes them all in one tick, however
//   long that takes. On Dragontopia it wakes the nearest first and stops after 100 ms, and does the rest in the next ticks.
//
// What this changes
//   Every map gets a limit. It starts at 20 ms. If creatures have to wait for more than half a second, it climbs to ARK's
//   own limit, or 100 ms where ARK has none, over the next two seconds. Once none have waited for a quarter of a second, it goes back to 20 ms.
//
// Side effects
//   After a teleport, creatures can wake up a little later, the farthest most of all.
//   While this is on, a change to stasis.UnstasisBudgetMs in the console only changes how far the limit can climb.
//
// ARK functions hooked
//   ABasePrimalWorldSettings::Tick    does the waking, and next to nothing else

#include "Features.h"

#include <algorithm>

namespace
{
    constexpr const char* kLimit = "Global.GUnstasisBudgetMs"; // the console variable stasis.UnstasisBudgetMs
    constexpr Limits kStart = { 5.0, 100.0 };       // ms
    constexpr Limits kMost = { 0.0, 200.0 };        // ms. 0 is ARK's own, or kMostWithoutArks
    constexpr float kMostWithoutArks = 100.f;       // ms, where ARK has no limit. It's what ARK uses where it has one
    constexpr Limits kBelievable = { 5.0, 1000.0 }; // ms, for ARK's own
    constexpr double kNormalStart = 20.0, kNormalMost = 0.0;
    constexpr double kPatience = 0.5, kClimb = 2.0, kClear = 0.25; // seconds
    constexpr double kLongestTick = 0.15; // seconds. More is a save or a freeze, and that time isn't spent waiting
    constexpr int kMaxTries = 300; // ticks. Still 0 after so many means that ARK has no limit on this map

    double g_config_start = kNormalStart, g_config_most = kNormalMost;
    float* g_limit = nullptr;
    bool g_known = false; // whether ARK's own limit has been read
    float g_written = -1.f; // what we last set
    float g_arks_limit = 0.f, g_start = 0.f, g_most = 0.f; // ms. 0 for g_arks_limit is no limit
    int g_tries = 0;
    double g_waited = 0.0; // seconds creatures have had to wait
    double g_quiet = 0.0;  // seconds since a tick used the whole limit
    long long g_full_ticks = 0, g_raised_ticks = 0;

    void SetLimits(double start)
    {
        g_start = static_cast<float>(start);
        g_most = (std::max)(g_start, g_config_most > 0.0 ? static_cast<float>(g_config_most) : g_arks_limit > 0.f ? g_arks_limit : kMostWithoutArks);
    }

    float LimitNow() { return g_start + (g_most - g_start) * static_cast<float>(std::clamp((g_waited - kPatience) / kClimb, 0.0, 1.0)); }

    // ARK sets its own limit after the plugins load, and only on some maps. 0 means no limit
    void ReadArksLimit()
    {
        const float limit = *g_limit;
        ++g_tries;
        if (kBelievable.Allow(limit) || (limit == 0.f && g_tries > kMaxTries))
        {
            g_known = true;
            g_arks_limit = g_written = limit;
            SetLimits(g_config_start);
        }
        else if (g_tries > kMaxTries) WakingCreaturesFeature().Fail("ARK's own limit (stasis.UnstasisBudgetMs) is " + std::to_string(static_cast<int>(limit)) + " ms, and this needs 0 or 5 to 1000. "
                                                                       "Someone may have set it, or an ARK update changed it");
    }

    void AfterWaking(double ms, float limit, float tick_seconds)
    {
        const bool full = ms >= limit;
        if (full) ++g_full_ticks;
        if (limit > g_start) ++g_raised_ticks;
        const double seconds = std::clamp(static_cast<double>(tick_seconds), 0.0, kLongestTick);
        g_quiet = full ? 0.0 : g_quiet + seconds; // ARK looks for creatures in batches, so one light tick doesn't mean the queue is empty
        if (full || g_waited > 0.0) g_waited += seconds;
        if (g_quiet >= kClear) g_waited = 0.0;
    }
}

DECLARE_HOOK(Waking_WorldTick, void, void*, float);
void Hook_Waking_WorldTick(void* settings, float seconds)
{
    if (WakingCreaturesFeature().On && !g_known && OnGameThread())
        try { ReadArksLimit(); } catch (...) {} // an exception that leaves a hook ends the server
    if (!WakingCreaturesFeature().On || !g_known || !OnGameThread()) return Waking_WorldTick_original(settings, seconds);
    // Changed by ARK, a mod or the console since the last tick: keep it, to put back later
    if (*g_limit != g_written && (*g_limit == 0.f || kBelievable.Allow(*g_limit)))
    {
        g_arks_limit = *g_limit;
        SetLimits(g_start);
    }
    const float limit = *g_limit = g_written = LimitNow();
    const auto start = Clock::now();
    Waking_WorldTick_original(settings, seconds);
    AfterWaking(MsSince(start), limit, seconds);
}

namespace
{
    Hook g_hooks[] = { HOOK("ABasePrimalWorldSettings.Tick(float)", Waking_WorldTick) };

    class WakingCreatures : public Feature
    {
    public:
        WakingCreatures() : Feature("WakingCreatures", "waking", "ARK_WAKING_LIMIT_PLUGIN", true) {}

        void ReadConfig(const ConfigBlock& block) override
        {
            g_config_start = block.Number("StartMs", kNormalStart, kStart);
            g_config_most = block.Number("MaxMs", kNormalMost, kMost);
        }
        GameNames::List Needs() const override { return { { kLimit } }; }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            g_limit = reinterpret_cast<float*>(GetDataAddress(kLimit));
            return g_limit ? "" : "ARK's own limit wasn't found";
        }
        void SetOn(bool on) override
        {
            // Only put back if it's still ours, or it would undo a change made in the console
            if (!on && On && g_known && *g_limit == g_written) *g_limit = g_written = g_arks_limit;
            else if (on && !On && g_known && (*g_limit == 0.f || kBelievable.Allow(*g_limit))) g_arks_limit = *g_limit; // someone may have changed it meanwhile
            Feature::SetOn(on);
            g_waited = g_quiet = 0.0;
            g_tries = 0;
            if (g_known) SetLimits(g_config_start);
        }
        std::string SetValue(double ms) override
        {
            if (!kStart.Allow(ms)) return UseANumber(kStart, "ms");
            if (!g_known) return "ARK's own limit isn't known yet. If this is on, try again in a few seconds. If it's off, turn it on first. ";
            SetOn(true);
            SetLimits(ms);
            return "";
        }
        void ResetCounters() override { g_full_ticks = g_raised_ticks = 0; }
        std::string Details() const override
        {
            if (!g_known) return "ARK's own limit isn't known yet";
            char line[200];
            std::snprintf(line, sizeof(line), "Now %.0f ms per tick (%.0f to %.0f, ARK's own is %s). %lld ticks used all of it, %lld ticks had a raised limit",
                          *g_limit, g_start, g_most, g_arks_limit > 0.f ? std::to_string(static_cast<int>(g_arks_limit)).c_str() : "no limit", g_full_ticks, g_raised_ticks);
            return line;
        }
    } g_feature;
}

Feature& WakingCreaturesFeature() { return g_feature; }
