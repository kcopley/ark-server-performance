// Map piece removal: don't go through every creature on the map when a piece of it is unloaded.
//
// What ARK does
//   Big maps load and unload pieces of themselves as players move. For every piece it unloads, Unreal goes through all
//   pawns on the map and has each one check for the ground again, in case it stood on that piece. That includes the
//   creatures in stasis, and takes 20 to 40 ms with 85,000 of them.
//
// What this changes
//   Unreal is told to look for a pawn class that nothing uses, so it finds none. At the start of the next tick we tell
//   the awake creatures and players to check for the ground, once for all pieces. A creature in stasis is told when it wakes up.
//   A piece that has a pawn of its own is left to Unreal, because that pawn needs more done.
//   When this is turned off, the creatures that are still in stasis are told at the next tick, and then it changes nothing.
//
// Side effects
//   Creatures check for the ground one tick later than they would have. Nothing moves in between.
//   Modded things that move like characters but aren't creatures or players aren't told.
//
// ARK functions hooked
//   UWorld::RemoveFromWorld                   to know that a piece is being unloaded
//   TOptional<FActorIteratorState>::Emplace   the start of a walk through actors. Only the one inside RemoveFromWorld is changed
//   APrimalDinoCharacter::Unstasis            to tell a creature that wakes up

#include "Features.h"

#include <algorithm>
#include <cstdint>
#include <intrin.h>
#include <utility>

namespace
{
    constexpr const char* kRemoveFromWorld = "UWorld.RemoveFromWorld(ULevel*,bool,TOptional<UE::FTimeout>&,FNetLevelVisibilityTransactionId,ULevelStreaming*)";
    constexpr std::uintptr_t kRemoveFromWorldSize = 0xa00; // bytes of code, in ARK build 27643206

    const void* g_piece = nullptr; // the one being unloaded
    std::uintptr_t g_remove_from_world = 0;
    bool g_tell_due = false;
    bool g_sleepers_due = false; // a piece has gone that creatures in stasis haven't been told about
    UClass *g_pawn = nullptr, *g_unused_pawn = nullptr; // found at the first tick
    int g_actors_offset = -1, g_movement_offset = -1;
    GameNames::Flag g_is_dino, g_is_character, g_stasised, g_check_floor; // of an actor, the last one of its movement
    long long g_quick = 0, g_left = 0, g_walks = 0;
    double g_walk_ms = 0.0, g_worst_ms = 0.0;

    void TellToCheckFloor(const void* creature)
    {
        if (char* const movement = ReadAt<char*>(creature, g_movement_offset))
            movement[g_check_floor.Offset] = static_cast<char>(movement[g_check_floor.Offset] | g_check_floor.Bit);
    }

    // The pawn class to look for instead, or null to leave it to Unreal
    UClass* PawnClassNobodyHas(const UClass* asked)
    {
        if (!MapPieceRemovalFeature().On || !g_unused_pawn || asked != g_pawn) return nullptr;
        AActor* const* actors = ReadAt<AActor* const*>(g_piece, g_actors_offset);
        for (int i = 0, count = ReadAt<int>(g_piece, g_actors_offset + 8); i < count; ++i)
            if (actors[i] && actors[i]->IsA(g_pawn)) { ++g_left; return nullptr; }
        ++g_quick;
        g_tell_due = g_sleepers_due = true;
        return g_unused_pawn;
    }

    void TellCreatures(UWorld* world, bool sleepers_too)
    {
        const auto start = Clock::now();
        for (const TObjectPtr<ULevel>& level : world->LevelsField())
        {
            const ULevel* const piece = level.Get();
            if (!piece) continue;
            const char* const* actors = ReadAt<const char* const*>(piece, g_actors_offset);
            const int count = ReadAt<int>(piece, g_actors_offset + 8);
            constexpr int kAhead = 24; // most of the time goes to fetching the actors from memory, so that starts early. It only makes it quicker
            for (int i = 0; i < count; ++i)
            {
                if (i + kAhead < count && actors[i + kAhead])
                {
                    _mm_prefetch(actors[i + kAhead] + g_is_dino.Offset, _MM_HINT_T0);
                    _mm_prefetch(actors[i + kAhead] + g_stasised.Offset, _MM_HINT_T0);
                }
                const char* const actor = actors[i];
                if (!actor) continue;
                const bool dino = g_is_dino.IsSet(actor);
                if (!dino && !g_is_character.IsSet(actor)) continue;
                if (dino && !sleepers_too && g_stasised.IsSet(actor)) continue; // told when it wakes up
                TellToCheckFloor(actor);
            }
        }
        const double ms = MsSince(start);
        ++g_walks;
        g_walk_ms += ms;
        g_worst_ms = (std::max)(g_worst_ms, ms);
    }
}

DECLARE_HOOK(Pieces_RemoveFromWorld, void, UWorld*, ULevel*, bool, void*, std::uint64_t, void*);
void Hook_Pieces_RemoveFromWorld(UWorld* _this, ULevel* level, bool partly, void* limit, std::uint64_t transaction, void* streaming)
{
    if (!OnGameThread()) return Pieces_RemoveFromWorld_original(_this, level, partly, limit, transaction, streaming);
    const void* const before = std::exchange(g_piece, level);
    Pieces_RemoveFromWorld_original(_this, level, partly, limit, transaction, streaming);
    g_piece = before;
}

DECLARE_HOOK(Pieces_StartWalk, void*, void*, UWorld**, UClass**);
void* Hook_Pieces_StartWalk(void* _this, UWorld** world, UClass** kind)
{
    // Whether it was called from inside RemoveFromWorld. An address before the start fails too, because the difference
    // can't be negative and becomes a huge number
    const std::uintptr_t caller = reinterpret_cast<std::uintptr_t>(_ReturnAddress());
    if (OnGameThread() && g_piece && caller - g_remove_from_world < kRemoveFromWorldSize)
    {
        UClass* other = nullptr;
        try { other = PawnClassNobodyHas(*kind); } catch (...) {} // then it's left to Unreal. An exception that leaves a hook ends the server
        if (other) return Pieces_StartWalk_original(_this, world, &other);
    }
    return Pieces_StartWalk_original(_this, world, kind);
}

DECLARE_HOOK(Pieces_Unstasis, void, APrimalDinoCharacter*);
void Hook_Pieces_Unstasis(APrimalDinoCharacter* _this)
{
    const bool slept = g_sleepers_due && OnGameThread() && g_stasised.IsSet(_this);
    Pieces_Unstasis_original(_this);
    if (slept) TellToCheckFloor(_this);
}

namespace
{
    Hook g_hooks[] = {
        HOOK("APrimalDinoCharacter.Unstasis()", Pieces_Unstasis),
        HOOK(kRemoveFromWorld, Pieces_RemoveFromWorld),
        HOOK("TOptional<FActorIteratorState>.Emplace<UWorld const * &,TSubclassOf<AActor> &>(UWorld*&,TSubclassOf<AActor>&)", Pieces_StartWalk),
    };

    class MapPieceRemoval : public Feature
    {
    public:
        MapPieceRemoval() : Feature("MapPieceRemoval", "pieces", "ARK_MAP_PIECE_REMOVAL_PLUGIN", true) {}

        GameNames::List Needs() const override
        {
            return { { "ULevel.Actors2", "ACharacter.CharacterMovement", "UWorld.Levels", "UObjectBase.ClassPrivate", "UStruct.IsChildOf(UStruct*)" },
                     { "UPrimalActor.bIsPrimalDino", "UPrimalActor.bIsPrimalCharacter", "UPrimalActor.bStasised", "UCharacterMovementComponent.bForceNextFloorCheck" } };
        }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            if (const std::string why = GameNames::WhyNotTested(); !why.empty()) return why; // for the size of RemoveFromWorld
            g_remove_from_world = reinterpret_cast<std::uintptr_t>(GetAddress(kRemoveFromWorld));
            g_actors_offset = GameNames::FieldOffset("ULevel.Actors2");
            g_movement_offset = GameNames::FieldOffset("ACharacter.CharacterMovement");
            g_is_dino = GameNames::FindFlag("UPrimalActor.bIsPrimalDino");
            g_is_character = GameNames::FindFlag("UPrimalActor.bIsPrimalCharacter");
            g_stasised = GameNames::FindFlag("UPrimalActor.bStasised");
            g_check_floor = GameNames::FindFlag("UCharacterMovementComponent.bForceNextFloorCheck");
            const bool found = g_remove_from_world && g_actors_offset > 0 && g_movement_offset > 0 &&
                               g_is_dino.Offset > 0 && g_is_character.Offset > 0 && g_stasised.Offset > 0 && g_check_floor.Offset > 0;
            return found ? "" : "unexpected field offsets, probably an ARK update";
        }
        // Before anything moves again. Also once after this is turned off, for the pieces that went before
        void BeginTick(UWorld* world) override
        {
            const bool sleepers_too = !On && std::exchange(g_sleepers_due, false);
            if (std::exchange(g_tell_due, false) || sleepers_too) TellCreatures(world, sleepers_too);
            if (On && !g_unused_pawn) FindClasses();
        }
        void ResetCounters() override
        {
            g_quick = g_left = g_walks = 0;
            g_walk_ms = g_worst_ms = 0.0;
        }
        std::string Details() const override
        {
            char line[200];
            std::snprintf(line, sizeof(line), "%lld pieces the quick way, %lld left to Unreal. Telling the awake ones took %.2f ms on average, %.2f at worst",
                          g_quick, g_left, g_walks ? g_walk_ms / g_walks : 0.0, g_worst_ms);
            return line;
        }

    private:
        void FindClasses()
        {
            std::string error = "Unreal's pawn classes weren't found";
            try
            {
                g_pawn = APawn::StaticClass();
                UClass* const unused = ADefaultPawn::StaticClass(); // a flying camera in Unreal's own examples
                if (g_pawn && unused && unused->IsChildOf(g_pawn)) g_unused_pawn = unused;
            }
            catch (const std::exception& caught) { error = caught.what(); }
            if (!g_unused_pawn) Fail(error);
        }
    } g_feature;
}

Feature& MapPieceRemovalFeature() { return g_feature; }
