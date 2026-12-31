// Spawn zones: remove surplus wild creatures over several checks instead of all in one tick.
//
// What ARK does
//   A spawn zone with more wild creatures than it should have removes up to 15 of them in one tick, which can take almost 100 ms.
//   Then it pauses before the next round.
//
// What this changes
//   All zones together get 3 ms per tick for removing. A zone that isn't done goes on at its next check, without the pause.
//   If zones are still being stopped early after 10 seconds, the 3 ms climbs to 10 ms over the next 20.
//
// Side effects
//   An overfull zone takes a little longer to get back to its limit.
//
// ARK functions hooked
//   ANPCZoneManager::CheckDecreaseNPC        removes the creatures
//   ANPCZoneManager::GetNumberOfNPCTouching  asked before each one whether the zone is still over its limit

#include "Features.h"

#include <algorithm>
#include <utility>
#include <cstdio>

namespace
{
    constexpr double kNormalMs = 3.0, kMostMs = 10.0;    // per tick, for all zones together
    constexpr double kPatience = 10000.0, kClimb = 20000.0; // ms
    constexpr double kCaughtUp = 10000.0;                // ms without a zone that was stopped early
    constexpr const char* kLastTime = "ANPCZoneManager.LastDecreaseNPCTime";
    constexpr const char* kLimit = "ANPCZoneManager.MaxNumberOfNPC";

    int g_last_time_offset = -1, g_limit_offset = -1;
    bool g_removing = false, g_cut_short = false;
    bool g_counted = false; // this zone was over its limit at the first count
    Clock::time_point g_start, g_behind_since, g_last_cut;
    bool g_behind = false;    // zones have been stopped early again and again since g_behind_since
    double g_spent_ms = 0.0;  // in this tick
    long long g_times_cut = 0;

    double LimitNow()
    {
        if (!g_behind) return kNormalMs;
        return kNormalMs + (kMostMs - kNormalMs) * std::clamp((MsSince(g_behind_since) - kPatience) / kClimb, 0.0, 1.0);
    }
}

DECLARE_HOOK(Zones_CheckDecrease, void, void*);
void Hook_Zones_CheckDecrease(void* zone)
{
    if (!SpawnZonesFeature().On || !OnGameThread()) return Zones_CheckDecrease_original(zone);
    if (g_spent_ms >= LimitNow()) return; // even counting takes time. This zone gets its turn at a later check
    double& last_time = *reinterpret_cast<double*>(static_cast<char*>(zone) + g_last_time_offset);
    const double before = last_time;
    g_cut_short = g_counted = false;
    g_removing = true;
    Zones_CheckDecrease_original(zone);
    g_removing = false;
    if (g_counted) g_spent_ms += MsSince(g_start);
    if (!g_cut_short) return;
    ++g_times_cut;
    g_last_cut = Clock::now();
    if (!g_behind) g_behind_since = g_last_cut;
    g_behind = true;
    last_time = before; // so there's no pause and the next check goes on
}

DECLARE_HOOK(Zones_CountCreatures, int, void*);
int Hook_Zones_CountCreatures(void* zone)
{
    const int count = Zones_CountCreatures_original(zone);
    if (count <= 0 || !OnGameThread() || !g_removing) return count;
    if (count <= ReadAt<int>(zone, g_limit_offset)) return count; // it's done, ARK stops by itself
    // The time starts after the first count, so a slow count can't use it all up and leave nothing for removing
    if (!std::exchange(g_counted, true)) g_start = Clock::now();
    if (g_spent_ms + MsSince(g_start) < LimitNow()) return count;
    g_cut_short = true;
    return -1; // under any limit, so ARK stops
}

namespace
{
    Hook g_hooks[] = {
        HOOK("ANPCZoneManager.CheckDecreaseNPC()", Zones_CheckDecrease),
        HOOK("ANPCZoneManager.GetNumberOfNPCTouching()", Zones_CountCreatures),
    };

    class SpawnZones : public Feature
    {
    public:
        SpawnZones() : Feature("SpawnZones", "zones", "ARK_SPAWN_ZONES_PLUGIN", true) {}

        GameNames::List Needs() const override { return { { kLastTime, kLimit } }; }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            g_last_time_offset = GameNames::FieldOffset(kLastTime);
            g_limit_offset = GameNames::FieldOffset(kLimit);
            return g_last_time_offset > 0 && g_limit_offset > 0 ? "" : "unexpected field offsets, probably an ARK update";
        }
        void BeginTick(UWorld*) override
        {
            g_spent_ms = 0.0;
            if (g_behind && MsSince(g_last_cut) > kCaughtUp) g_behind = false;
        }
        void ResetCounters() override { g_times_cut = 0; }
        std::string Details() const override
        {
            char line[120];
            std::snprintf(line, sizeof(line), "At most %.1f ms per tick for removing now. Stopped early %lld times", LimitNow(), g_times_cut);
            return line;
        }
    } g_feature;
}

Feature& SpawnZonesFeature() { return g_feature; }
