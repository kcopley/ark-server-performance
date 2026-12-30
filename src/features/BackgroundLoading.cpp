// Background loading: don't stop the server while a piece of the map loads, unless a player is close to it.
//
// What ARK does
//   Big maps load pieces of themselves as players move. ARK freezes the server until each piece is loaded, which
//   can take 170 ms.
//
// What this changes
//   The piece loads in the background while the server goes on. ARK's own wait is kept when a player is within 150 m of
//   the piece, for example after a teleport or a respawn, when the piece is always loaded, and when we can't tell.
//
// Side effects
//   A piece can arrive a few ticks later. Something awake and more than 150 m from every player could get to it before
//   its ground is there, and could fall through the map.
//
// ARK functions hooked
//   ULevelStreaming::RequestLevel    asks for a piece, with or without waiting for it

#include "Features.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace
{
    constexpr const char* kGetCell = "UWorldPartitionLevelStreamingDynamic.GetWorldPartitionCell()";
    constexpr const char* kGetBounds = "UWorldPartitionRuntimeCell.GetCellBounds()";
    constexpr const char* kGetLocation = "APlayerController.GetStreamingSourceLocationAndRotation(UE::Math::TVector<double>&,UE::Math::TRotator<double>&)";
    constexpr int kAlwaysWait = 1, kWaitIfAlwaysLoaded = 0; // ULevelStreaming::EReqLevelBlock, as numbered in ARK build 27643206
    constexpr double kNear = 15000.0; // cm
    constexpr const char* kPieceClass = "WorldPartitionLevelStreamingDynamic";

    int g_class_offset = -1, g_cell_offset = -1, g_data_offset = -1;
    std::unordered_map<const void*, bool> g_is_map_piece; // by class
    long long g_background = 0, g_near = 0, g_unknown = 0;

    // True when a player is near, seen from above, and when we can't tell
    bool ShouldWait(void* streaming, UWorld* world)
    {
        UObject* type = ReadAt<UObject*>(streaming, g_class_offset);
        const auto [known, is_new] = g_is_map_piece.try_emplace(type, false);
        if (is_new) known->second = type->NamePrivateField().ToString().ToString() == kPieceClass;
        UObject* cell = known->second ? reinterpret_cast<TWeakObjectPtr<UObject>*>(static_cast<char*>(streaming) + g_cell_offset)->Get() : nullptr;
        if (!cell || !world || !ReadAt<void*>(cell, g_data_offset)) { ++g_unknown; return true; }

        struct Box { double Min[3], Max[3]; unsigned char Valid; } box{};
        static_assert(sizeof(Box) == 56);
        // GetCellBounds needs the cell's interface, which is what GetWorldPartitionCell returns. It isn't the same address as the cell
        NativeCall<void*, Box*>(NativeCall<void*>(streaming, kGetCell), kGetBounds, &box);
        if (!box.Valid) { ++g_unknown; return true; }

        for (TWeakObjectPtr<APlayerController>& weak : world->PlayerControllerListField())
        {
            APlayerController* player = weak.Get();
            if (!player) continue;
            FVector at(0, 0, 0);
            FRotator facing(0, 0, 0);
            NativeCall<void, FVector*, FRotator*>(player, kGetLocation, &at, &facing);
            const double x = (std::max)({ box.Min[0] - at.X, 0.0, at.X - box.Max[0] });
            const double y = (std::max)({ box.Min[1] - at.Y, 0.0, at.Y - box.Max[1] });
            if (std::sqrt(x * x + y * y) < kNear) { ++g_near; return true; }
        }
        return false;
    }
}

DECLARE_HOOK(Loading_RequestLevel, bool, void*, void*, bool, int);
bool Hook_Loading_RequestLevel(void* streaming, void* world, bool allow_loading, int wait)
{
    if (BackgroundLoadingFeature().On && wait == kAlwaysWait && OnGameThread() && !ShouldWait(streaming, static_cast<UWorld*>(world)))
    {
        wait = kWaitIfAlwaysLoaded;
        ++g_background;
    }
    return Loading_RequestLevel_original(streaming, world, allow_loading, wait);
}

namespace
{
    Hook g_hooks[] = { HOOK("ULevelStreaming.RequestLevel(UWorld*,bool,ULevelStreaming::EReqLevelBlock)", Loading_RequestLevel) };

    class BackgroundLoading : public Feature
    {
    public:
        BackgroundLoading() : Feature("BackgroundLoading", "loading", "ARK_BACKGROUND_LOADING_PLUGIN", true) {}

        GameNames::List Needs() const override
        {
            GameNames::List list{ { kGetCell, kGetBounds, kGetLocation, "UWorld.PlayerControllerList", "FWeakObjectPtr.Get(bool)",
                                    "UWorldPartitionLevelStreamingDynamic.StreamingCell", "UWorldPartitionRuntimeCell.RuntimeCellData" } };
            list.Add({ kNamesForClassName });
            list.Add({ kNamesForText });
            return list;
        }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            g_class_offset = GameNames::FieldOffset("UObjectBase.ClassPrivate");
            g_cell_offset = GameNames::FieldOffset("UWorldPartitionLevelStreamingDynamic.StreamingCell");
            g_data_offset = GameNames::FieldOffset("UWorldPartitionRuntimeCell.RuntimeCellData");
            return g_class_offset > 0 && g_cell_offset > 0 && g_data_offset > 0 ? "" : "unexpected field offsets, probably an ARK update";
        }
        void ResetCounters() override { g_background = g_near = g_unknown = 0; }
        std::string Details() const override
        {
            char line[200];
            std::snprintf(line, sizeof(line), "%lld pieces loaded in the background. Waited for %lld with a player near and %lld where the distance was unknown", g_background, g_near, g_unknown);
            return line;
        }
    } g_feature;
}

Feature& BackgroundLoadingFeature() { return g_feature; }
