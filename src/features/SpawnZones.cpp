// Spawn zones: remove surplus wild creatures over several checks instead of all in one tick.
//
// What ARK does
//   A spawn zone with more wild creatures than it should have removes up to 15 of them in one tick, which can take almost 100 ms.
//   Then it pauses before the next round.
//
// What this changes
//   It stops after 3 ms and goes on at the zone's next check, without the pause.
//
// Side effects
//   An overfull zone takes a little longer to get back to its limit.
//
// ARK functions hooked
//   ANPCZoneManager::CheckDecreaseNPC        removes the creatures
//   ANPCZoneManager::GetNumberOfNPCTouching  asked before each one whether the zone is still over its limit

#include "Features.h"

namespace
{
    constexpr double kMostMs = 3.0; // per check
    constexpr const char* kLastTime = "ANPCZoneManager.LastDecreaseNPCTime";

    int g_last_time_offset = -1;
    bool g_removing = false, g_cut_short = false;
    Clock::time_point g_start;
    long long g_times_cut = 0;
}

DECLARE_HOOK(Zones_CheckDecrease, void, void*);
void Hook_Zones_CheckDecrease(void* zone)
{
    if (!SpawnZonesFeature().On || !OnGameThread()) return Zones_CheckDecrease_original(zone);
    double& last_time = *reinterpret_cast<double*>(static_cast<char*>(zone) + g_last_time_offset);
    const double before = last_time;
    g_cut_short = false;
    g_start = Clock::now();
    g_removing = true;
    Zones_CheckDecrease_original(zone);
    g_removing = false;
    if (!g_cut_short) return;
    ++g_times_cut;
    last_time = before; // so there's no pause and the next check goes on
}

DECLARE_HOOK(Zones_CountCreatures, int, void*);
int Hook_Zones_CountCreatures(void* zone)
{
    const int count = Zones_CountCreatures_original(zone);
    if (count <= 0 || !OnGameThread() || !g_removing || MsSince(g_start) < kMostMs) return count;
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

        GameNames::List Needs() const override { return { { kLastTime } }; }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            g_last_time_offset = GameNames::FieldOffset(kLastTime);
            return g_last_time_offset > 0 ? "" : "unexpected field offsets, probably an ARK update";
        }
        void ResetCounters() override { g_times_cut = 0; }
        std::string Details() const override { return "Stopped early " + std::to_string(g_times_cut) + " times"; }
    } g_feature;
}

Feature& SpawnZonesFeature() { return g_feature; }
