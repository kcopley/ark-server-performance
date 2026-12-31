// Bee hives: a wild bee queen looks close by for a place for her hive before she looks far away.
//
// What ARK does
//   A wild bee queen without a hive collects every tree part within 120 m and picks one to put the hive on. In a dense
//   forest that takes 10 to 39 ms in one tick.
//
// What this changes
//   She looks within 40 m first. If that finds fewer than 20 parts, she looks within 120 m as before.
//
// Side effects
//   In dense forests, wild hives end up closer to where the queen appeared.
//   If there are 20 parts or more within 40 m but none is suitable, she gets no hive.
//
// ARK functions hooked
//   UVictoryCore::OverlappingActorsTraceBP    the search. Only changed when a bee queen asks

#include "Features.h"

namespace
{
    constexpr float kNear = 4000.f;      // cm
    constexpr float kWide = 2.f * kNear; // a search that isn't wider than this isn't worth doing twice
    constexpr int kEnough = 20;          // tree parts. With this many, as many queens found a place as ARK's way
    long long g_near = 0, g_far = 0;

    bool IsBeeQueen(UObject* asker)
    {
        try { return asker && ClassName(asker).starts_with("Bee_Queen_Character_BP"); }
        catch (...) { return false; } // an exception that leaves a hook ends the server
    }
}

DECLARE_HOOK(Hives_Search, bool, UObject*, TArray<void*>*, void*, float, int, AActor*, FName, bool);
bool Hook_Hives_Search(UObject* asker, TArray<void*>* found, void* at, float radius, int channel, AActor* ignored, FName name, bool complex)
{
    if (BeeHivesFeature().On && radius > kWide && OnGameThread() && IsBeeQueen(asker))
    {
        const bool any = Hives_Search_original(asker, found, at, kNear, channel, ignored, name, complex);
        if (found->Num() >= kEnough) { ++g_near; return any; }
        ++g_far; // ARK empties the list itself before the next search
    }
    return Hives_Search_original(asker, found, at, radius, channel, ignored, name, complex);
}

namespace
{
    Hook g_hooks[] = { HOOK("UVictoryCore.OverlappingActorsTraceBP(UObject*,TArray<FOverlapResult,TSizedDefaultAllocator<32>>&,UE::Math::TVector<double>,float,ECollisionChannel,AActor*,FName,bool)", Hives_Search) };

    class BeeHives : public Feature
    {
    public:
        BeeHives() : Feature("BeeHives", "hives", "ARK_BEE_HIVES_PLUGIN", true) {}

        GameNames::List Needs() const override
        {
            GameNames::List list{ kNamesForClassName };
            list.Add({ kNamesForText });
            return list;
        }
        std::span<Hook> Hooks() override { return g_hooks; }
        void ResetCounters() override { g_near = g_far = 0; }
        std::string Details() const override { return std::to_string(g_near) + " searches ended close by, " + std::to_string(g_far) + " needed the wide one"; }
    } g_feature;
}

Feature& BeeHivesFeature() { return g_feature; }
