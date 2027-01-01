// Background loading: don't stop the server while a piece of the map loads, unless a player is close to it.
//
// What ARK does
//   Big maps load pieces of themselves as players move. ARK freezes the server until each piece is loaded, which
//   can take 170 ms.
//
// What this changes
//   The piece loads in the background while the server goes on. ARK's own wait is kept when a player is within 150 m of
//   the piece (their view or their body), for example after a teleport or a respawn, when the piece is always loaded, and when we can't tell.
//   If a player comes that close while a piece is still loading, the server waits for the rest of it.
//   After 30 seconds in which something was always loading, new pieces are waited for until nothing is, because ARK doesn't
//   start its regular clean-ups while anything is loading.
//
// Side effects
//   A piece can arrive a few ticks later. Something awake and more than 150 m from every player could get to it before
//   its ground is there, and could fall through the map.
//
// ARK functions hooked
//   ULevelStreaming::RequestLevel    asks for a piece, with or without waiting for it
//   LoadPackageAsync                 only to know the number of the request, which it takes to wait for it later

#include "Features.h"

#include <algorithm>
#include <cmath>
#include <unordered_map>

namespace
{
    constexpr const char* kGetCell = "UWorldPartitionLevelStreamingDynamic.GetWorldPartitionCell()";
    constexpr const char* kGetBounds = "UWorldPartitionRuntimeCell.GetCellBounds()";
    constexpr const char* kGetLocation = "APlayerController.GetStreamingSourceLocationAndRotation(UE::Math::TVector<double>&,UE::Math::TRotator<double>&)";
    constexpr const char* kPawn = "AController.Pawn";
    constexpr const char* kCharacter = "AShooterPlayerController.LastControlledPlayerCharacter";
    constexpr const char* kActorLocation = "AActor.GetActorLocation()";
    constexpr int kAlwaysWait = 1, kWaitIfAlwaysLoaded = 0; // ULevelStreaming::EReqLevelBlock, as numbered in ARK build 27643206
    constexpr double kNear = 15000.0; // cm
    constexpr const char* kState = "ULevelStreaming.CurrentState";
    constexpr const char* kWaitFor = "Global.FlushAsyncLoading(int)";
    constexpr unsigned char kStillLoading = 3; // ULevelStreaming's own numbers, build 27643206
    constexpr const char* kPieceClass = "WorldPartitionLevelStreamingDynamic";

    int g_class_offset = -1, g_cell_offset = -1, g_data_offset = -1, g_state_offset = -1;
    std::unordered_map<const void*, bool> g_is_map_piece; // by class
    long long g_background = 0, g_near = 0, g_unknown = 0, g_caught_up = 0;
    double g_longest_ms = 0.0; // that a piece took to load in the background

    struct Loading { TWeakObjectPtr<UObject> Piece; int Request; Clock::time_point Since; };
    std::vector<Loading> g_loading; // in the background now
    constexpr double kMostBusy = 30000.0; // ms. ARK doesn't start its regular clean-up while anything is loading, so there has to be a gap
    Clock::time_point g_busy_since;       // while something is in g_loading
    long long g_gaps = 0;                 // loaded ARK's way to get one
    bool g_asking = false;          // inside a RequestLevel that doesn't wait
    int g_request = 0;              // the number it got

    // Seen from above. Also true when we can't tell
    bool PlayerNear(void* streaming, UWorld* world)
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

        const auto is_near = [&box](const FVector& at)
        {
            const double x = (std::max)({ box.Min[0] - at.X, 0.0, at.X - box.Max[0] });
            const double y = (std::max)({ box.Min[1] - at.Y, 0.0, at.Y - box.Max[1] });
            return !(std::isfinite(at.X) && std::isfinite(at.Y)) || std::sqrt(x * x + y * y) < kNear;
        };
        const auto body_is_near = [&is_near](const void* body)
        {
            FVector at(0, 0, 0);
            return body && is_near(*NativeCall<FVector*, FVector*>(body, kActorLocation, &at));
        };
        for (TWeakObjectPtr<APlayerController>& weak : world->PlayerControllerListField())
        {
            APlayerController* player = weak.Get();
            if (!player) continue;
            FVector at(0, 0, 0);
            FRotator facing(0, 0, 0);
            NativeCall<void, FVector*, FRotator*>(player, kGetLocation, &at, &facing);
            if (is_near(at)) return true;
            // ARK also loads the map around the body when the view is somewhere else, for example while controlling something from afar
            if (body_is_near(player->PawnField().Get()) || body_is_near(static_cast<AShooterPlayerController*>(player)->LastControlledPlayerCharacterField().Get())) return true;
        }
        return false;
    }
}

DECLARE_HOOK(Loading_RequestLevel, bool, void*, void*, bool, int);
bool Hook_Loading_RequestLevel(void* streaming, void* world, bool allow_loading, int wait)
{
    if (!BackgroundLoadingFeature().On || wait != kAlwaysWait || !OnGameThread()) return Loading_RequestLevel_original(streaming, world, allow_loading, wait);
    const long long unknown_before = g_unknown;
    bool near_player = true;
    try { near_player = PlayerNear(streaming, static_cast<UWorld*>(world)); }
    catch (...) { ++g_unknown; } // an exception that leaves a hook ends the server
    const bool need_gap = !near_player && !g_loading.empty() && MsSince(g_busy_since) > kMostBusy;
    if (near_player || need_gap)
    {
        if (need_gap) ++g_gaps;
        else if (g_unknown == unknown_before) ++g_near;
        return Loading_RequestLevel_original(streaming, world, allow_loading, wait);
    }
    ++g_background;
    g_request = 0;
    g_asking = true;
    const bool asked = Loading_RequestLevel_original(streaming, world, allow_loading, kWaitIfAlwaysLoaded);
    g_asking = false;
    if (g_loading.empty()) g_busy_since = Clock::now();
    try { if (g_request > 0) g_loading.push_back({ GetWeakReference(static_cast<UObject*>(streaming)), g_request, Clock::now() }); }
    catch (...) {}
    return asked;
}

DECLARE_HOOK(Loading_LoadPackage, int, void*, std::uint64_t, void*, std::uint64_t, std::uint64_t, std::uint64_t, void*, std::uint64_t);
int Hook_Loading_LoadPackage(void* path, std::uint64_t name, void* when_done, std::uint64_t flags, std::uint64_t a, std::uint64_t b, void* context, std::uint64_t c)
{
    const int request = Loading_LoadPackage_original(path, name, when_done, flags, a, b, context, c);
    if (g_asking && OnGameThread()) g_request = request;
    return request;
}

namespace
{
    Hook g_hooks[] = {
        HOOK("ULevelStreaming.RequestLevel(UWorld*,bool,ULevelStreaming::EReqLevelBlock)", Loading_RequestLevel),
        HOOK("Global.LoadPackageAsync(FPackagePath&,FName,TDelegate<void__cdecl(FName&,UPackage*,EAsyncLoadingResult::Type)>,EPackageFlags,int,int,FLinkerInstancingContext*,unsignedint)", Loading_LoadPackage),
    };

    class BackgroundLoading : public Feature
    {
    public:
        BackgroundLoading() : Feature("BackgroundLoading", "loading", "ARK_BACKGROUND_LOADING_PLUGIN", true) {}

        GameNames::List Needs() const override
        {
            GameNames::List list{ { kGetCell, kGetBounds, kGetLocation, kPawn, kCharacter, kActorLocation, kState, kWaitFor, "UWorld.PlayerControllerList", "FWeakObjectPtr.Get(bool)", "FWeakObjectPtr.operator=(FObjectPtr)",
                                    "UWorldPartitionLevelStreamingDynamic.StreamingCell", "UWorldPartitionRuntimeCell.RuntimeCellData" } };
            list.Add({ kNamesForClassName });
            list.Add({ kNamesForText });
            return list;
        }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            if (const std::string why = GameNames::WhyNotTested(); !why.empty()) return why;
            g_class_offset = GameNames::FieldOffset("UObjectBase.ClassPrivate");
            g_cell_offset = GameNames::FieldOffset("UWorldPartitionLevelStreamingDynamic.StreamingCell");
            g_data_offset = GameNames::FieldOffset("UWorldPartitionRuntimeCell.RuntimeCellData");
            g_state_offset = GameNames::FieldOffset(kState);
            return g_class_offset > 0 && g_cell_offset > 0 && g_data_offset > 0 && g_state_offset > 0 ? "" : "unexpected field offsets, probably an ARK update";
        }
        // Also while it's off, for what is still loading from before
        void BeginTick(UWorld* world) override
        {
            for (std::size_t i = 0; i < g_loading.size();)
            {
                UObject* piece = g_loading[i].Piece.Get();
                if (piece && ReadAt<unsigned char>(piece, g_state_offset) == kStillLoading)
                {
                    if (!PlayerNear(piece, world)) { ++i; continue; }
                    ++g_caught_up;
                    NativeCall<void, int>(nullptr, kWaitFor, g_loading[i].Request);
                }
                g_longest_ms = (std::max)(g_longest_ms, MsSince(g_loading[i].Since));
                g_loading.erase(g_loading.begin() + static_cast<std::ptrdiff_t>(i));
            }
        }
        void ResetCounters() override { g_background = g_near = g_unknown = g_caught_up = g_gaps = 0; g_longest_ms = 0.0; }
        std::string Details() const override
        {
            char line[300];
            std::snprintf(line, sizeof(line), "%lld pieces loaded in the background, the slowest in %.0f ms. Waited for %lld with a player near, %lld that a player came near to, %lld where the distance was unknown, and %lld to make room for a clean-up",
                          g_background, g_longest_ms, g_near, g_caught_up, g_unknown, g_gaps);
            return line;
        }
    } g_feature;
}

Feature& BackgroundLoadingFeature() { return g_feature; }
