// Waking creatures: less time per tick for waking up stasised creatures.
//
// What ARK does
//   When a player gets near, the creatures there come out of stasis, nearest first. ARK spends up to 100 ms of one tick
//   on that, so arriving somewhere can make a few very long ticks in a row.
//
// What this changes
//   The limit starts at 20 ms. If creatures have to wait for more than half a second, it climbs to ARK's own limit over
//   the next two seconds. Once none have waited for a quarter of a second, it goes back to 20 ms.
//
// Side effects
//   After a teleport the creatures farthest from the player can wake up a little later.
//
// ARK functions hooked
//   ABasePrimalWorldSettings::Tick    does the waking, and next to nothing else

#include "Features.h"

#include <algorithm>

namespace
{
    constexpr const char* kLimit = "Global.GUnstasisBudgetMs"; // the console variable stasis.UnstasisBudgetMs
    constexpr double kPatience = 0.5, kClimb = 2.0, kClear = 0.25; // seconds
    constexpr int kMaxTries = 300;

    double g_config_start = 20.0, g_config_most = 0.0;
    float* g_limit = nullptr;
    float g_arks = 0.f, g_start = 0.f, g_most = 0.f; // ms. g_arks is 0 until it's known
    int g_tries = 0;
    double g_waited = 0.0; // seconds creatures have had to wait
    double g_quiet = 0.0;  // seconds since a tick used the whole limit
    long long g_full_ticks = 0, g_raised_ticks = 0;

    void SetLimits(double start)
    {
        g_start = static_cast<float>(start);
        g_most = (std::max)(g_start, g_config_most > 0.0 ? static_cast<float>(g_config_most) : g_arks);
    }

    float LimitNow() { return g_start + (g_most - g_start) * static_cast<float>(std::clamp((g_waited - kPatience) / kClimb, 0.0, 1.0)); }

    // ARK sets its own limit after the plugins load. Until then it is 0, which means no limit
    void ReadArksLimit()
    {
        const float limit = *g_limit;
        if (limit >= 5.f && limit <= 1000.f)
        {
            g_arks = limit;
            SetLimits(g_config_start);
        }
        else if (++g_tries > kMaxTries) WakingCreaturesFeature().Fail("ARK's own limit is " + std::to_string(limit) + " ms, which can't be right. Probably an ARK update");
    }

    void AfterWaking(double ms, float limit, float tick_seconds)
    {
        const bool full = ms >= limit;
        if (full) ++g_full_ticks;
        if (limit > g_start) ++g_raised_ticks;
        const double seconds = std::clamp(static_cast<double>(tick_seconds), 0.0, 0.15); // a save or a freeze isn't waiting
        g_quiet = full ? 0.0 : g_quiet + seconds; // ARK looks for creatures in batches, so one light tick doesn't mean the queue is empty
        if (full || g_waited > 0.0) g_waited += seconds;
        if (g_quiet >= kClear) g_waited = 0.0;
    }
}

DECLARE_HOOK(Waking_WorldTick, void, void*, float);
void Hook_Waking_WorldTick(void* settings, float seconds)
{
    if (WakingCreaturesFeature().On && g_arks == 0.f && OnGameThread()) ReadArksLimit();
    if (!WakingCreaturesFeature().On || g_arks == 0.f || !OnGameThread()) return Waking_WorldTick_original(settings, seconds);
    const float limit = *g_limit = LimitNow();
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
            g_config_start = block.Number("StartMs", 20.0, 5.0, 100.0);
            g_config_most = block.Number("MaxMs", 0.0, 0.0, 200.0);
        }
        std::vector<std::string> Names() const override { return { kLimit }; }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            g_limit = reinterpret_cast<float*>(GetDataAddress(kLimit));
            return g_limit ? "" : "ARK's own limit wasn't found";
        }
        void SetOn(bool on) override
        {
            // Only put back if it was ours, or it would undo a change made in the console
            if (!on && On && g_arks > 0.f) *g_limit = g_arks;
            On = on;
            g_waited = g_quiet = 0.0;
            g_full_ticks = g_raised_ticks = 0;
            g_tries = 0;
            if (g_arks > 0.f) SetLimits(g_config_start);
        }
        std::string SetValue(double ms) override
        {
            if (ms < 5.0 || ms > 100.0) return "Say 5 to 100 ms. ";
            if (g_arks == 0.f) return "ARK's own limit isn't known yet. ";
            SetOn(true);
            SetLimits(ms);
            return "";
        }
        std::string Details() const override
        {
            if (g_arks == 0.f) return "ARK's own limit isn't known yet";
            char line[200];
            std::snprintf(line, sizeof(line), "Now %.0f ms per tick (%.0f to %.0f, ARK's own is %.0f). %lld ticks used all of it, %lld were raised",
                          *g_limit, g_start, g_most, g_arks, g_full_ticks, g_raised_ticks);
            return line;
        }
    } g_feature;
}

Feature& WakingCreaturesFeature() { return g_feature; }
