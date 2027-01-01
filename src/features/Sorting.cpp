// Sorting: sort stasised creatures into the network grid every 30 ticks instead of every tick.
//
// What ARK does
//   Every tick it goes through every creature on the map to check which grid squares it's in, for sending to players.
//   Most are in stasis and don't move, but they are checked too. This is most of what sending costs on a big map.
//
// What this changes
//   Awake creatures are still sorted every tick. Stasised ones only when it's their turn, spread evenly over the ticks.
//   ARK keeps the actors in a list with one "in use" bit per entry. We clear the bits of the ones that aren't due,
//   let ARK sort, then put the bits back. Creatures that wake up or teleport are sorted right away.
//
// Side effects
//   A stasised creature that a mod moves some other way can show up in its new place up to 30 ticks late.
//   If the list doesn't look the way we know it, this turns itself off.
//   A hidden creature that's destroyed can stay in the list for up to 30 ticks. Those are taken out before ARK sorts.
//
// ARK functions hooked
//   UShooterReplicationGraph::ServerReplicateActors                             the start and end of sending
//   UReplicationGraphNode_GridSpatialization2D::PrepareForReplication           the sorting
//   APrimalDinoCharacter::Unstasis, AActor::TeleportTo, APrimalCharacter::TeleportTo   to sort those right away
//
// This is the SleeperSort plugin (github.com/kcopley/ark-sleeper-sort). Only one of the two can be on.

#include "Features.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <intrin.h>
#include <unordered_map>
#include <utility>

DECLARE_HOOK(Sorting_PrepareForReplication, void, void*);

namespace
{
    using u32 = std::uint32_t;
    using u64 = std::uint64_t;

    // Layout of the TMap in DynamicSpatializedActors
    struct ActorMap
    {
        char* Data;
        int Num, Max;
        u32 Inline[4];
        u32* Heap;
        int Bits, MaxBits;
        int FirstFree, NumFree;
    };
    static_assert(sizeof(ActorMap) == 56);
    struct ActorEntry
    {
        const void* Actor;
        char Info[32];
        int StartX, StartY, EndX, EndY;
        int Next, Index;
    };
    static_assert(sizeof(ActorEntry) == 64);
    struct FreeSlot { int Previous, Next; }; // what a free slot holds

    constexpr Limits kEvery = { 2.0, 60.0 }; // ticks
    constexpr int kNormalInterval = 30;
    constexpr const char* kIsAlive = "FWeakObjectPtr.IsValid()";
    constexpr const char* kRemove = "UReplicationGraphNode_GridSpatialization2D.RemoveActorInternal_Dynamic(FNewReplicatedActorInfo&)";
    constexpr int kRemoveSlot = 0x360 / 8; // of kRemove in the grid's virtual functions, in ARK build 27643206
    constexpr int kMinActors = 500; // not worth it below this

    int g_config_interval = kNormalInterval;
    int g_interval = 1;            // 1 = off
    int g_turn = 0;
    bool g_in_replication = false; // inside ServerReplicateActors

    // Field offsets
    int g_index_offset = -1, g_object_offset = -1;
    int g_map_offset = -1, g_rebuild_offset = -1, g_bias_offset = -1;
    GameNames::Flag g_stasised, g_is_dino;

    std::vector<const void*> g_checked_grids; // grids that passed the layout check
    std::vector<const void*> g_hidden_grids;  // grids where entries were hidden, so dead ones may be left. Kept when this is turned off
    long long g_tick_number = 0;              // never set back
    std::unordered_map<const void*, long long> g_last_sort; // per grid: g_tick_number at its last sort
    std::unordered_map<const void*, std::vector<unsigned char>> g_was_stasised; // per grid: was this entry in stasis last time
    std::vector<u32> g_saved_bits, g_shown_bits, g_dead_bits, g_free_bits; // all the same size, see MakeRoom
    bool (*g_is_alive)(const void* weak) = nullptr; // ARK's FWeakObjectPtr::IsValid
    void (*g_remove)(void* grid, const void* info) = nullptr; // ARK's own, takes one actor out of the list and the grid

    // Looked up once, because asking AsaApi takes memory and ~ScopedHiddenEntries can't have that. The layout check calls it first
    const FChunkedFixedUObjectArray& Objects()
    {
        static const FUObjectArray* const all = GetNativeDataPointerField<const FUObjectArray*>("Global.GUObjectArray");
        return all->ObjObjects;
    }
    void Disable(const char* why);
    void DropDead(void* grid);

    // Actors that have to be sorted this tick because they woke up or teleported.
    // This is a small hash set of our own. It's asked about every hidden actor on every tick, tens of thousands of times,
    // and std::unordered_set is slower at that. An actor goes in the first free slot from the one SlotOf gives.
    constexpr int kMarkedBits = 13, kMarkedSlots = 1 << kMarkedBits;
    constexpr int kMaxMarked = 3000; // well under the number of slots, so that free ones stay easy to find
    std::array<const void*, kMarkedSlots> g_marked;
    int g_marked_count = 0;
    bool g_sort_all = false;         // set is full, sort everything
    bool g_sorted_this_tick = false; // new ones have to wait for the next tick
    std::vector<const void*> g_marked_late;
    bool g_sort_all_next = false;    // no memory for that list

    std::size_t SlotOf(const void* actor) { return (reinterpret_cast<std::uintptr_t>(actor) >> 4) * 0x9E3779B97F4A7C15ull >> (64 - kMarkedBits); }

    void MarkForSort(const void* actor)
    {
        if (!actor || g_interval <= 1) return;
        // Another grid may still sort this tick, so it goes in both lists
        if (g_sorted_this_tick)
            try { g_marked_late.push_back(actor); }
            catch (...) { g_sort_all_next = true; } // an exception that leaves a hook ends the server
        if (g_sort_all) return;
        std::size_t slot = SlotOf(actor);
        while (g_marked[slot] && g_marked[slot] != actor) slot = (slot + 1) % kMarkedSlots;
        if (g_marked[slot]) return;
        if (g_marked_count == kMaxMarked) { g_sort_all = true; return; }
        g_marked[slot] = actor;
        ++g_marked_count;
    }

    bool IsMarked(const void* actor)
    {
        for (std::size_t slot = SlotOf(actor); g_marked[slot]; slot = (slot + 1) % kMarkedSlots)
            if (g_marked[slot] == actor) return true;
        return false;
    }

    void ClearMarked()
    {
        if (g_marked_count) g_marked.fill(nullptr);
        g_marked_count = 0;
        g_sort_all = false;
    }

    double g_sort_ms = 0.0, g_pick_ms = 0.0; // the second is our own part of the first
    long long g_ticks = 0, g_sorts = 0, g_total_shown = 0, g_total_actors = 0, g_rebuilds = 0, g_drops = 0;

    // __try is like try/catch in C#, but for bad memory reads, which would otherwise end the server. The compiler doesn't
    // allow it in a function that has objects to clean up. So the functions below only use plain pointers, and get any
    // vector they need from outside (scratch).

    // Valid if its GUObjectArray slot points back at it
    bool IsValidObject(const void* object, const FChunkedFixedUObjectArray& all)
    {
        __try
        {
            if (reinterpret_cast<u64>(object) <= 0x10000 || (reinterpret_cast<u64>(object) & 7)) return false;
            const int index = ReadAt<int>(object, g_index_offset);
            if (index < 0 || index >= all.NumElements) return false;
            const char* chunk = reinterpret_cast<const char*>(all.Objects[index / FChunkedFixedUObjectArray::ElementsPerChunk]);
            const std::size_t item = static_cast<std::size_t>(index % FChunkedFixedUObjectArray::ElementsPerChunk) * sizeof(FUObjectItem);
            return ReadAt<const void*>(chunk + item, g_object_offset) == object;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    }

    bool IsStasisedDino(const void* actor)
    {
        return g_stasised.IsSet(actor) && g_is_dino.IsSet(actor);
    }

    u32* AllocationBits(ActorMap& map) { return map.Heap ? map.Heap : map.Inline; }
    int NumWords(int bits) { return (bits + 31) / 32; }

    // Rebuilds the allocation bits from the free list
    bool BitsFromFreeList(const ActorMap& map, u32* out)
    {
        for (int w = 0; w < NumWords(map.Num); ++w) out[w] = 0xFFFFFFFFu;
        if (map.Num % 32) out[map.Num / 32] = (1u << (map.Num % 32)) - 1u;
        int at = map.FirstFree;
        for (int i = 0; i < map.NumFree; ++i)
        {
            if (at < 0 || at >= map.Num || !(out[at / 32] >> (at % 32) & 1u)) return false;
            out[at / 32] &= ~(1u << (at % 32));
            at = reinterpret_cast<const FreeSlot*>(map.Data + static_cast<std::size_t>(at) * sizeof(ActorEntry))->Next;
        }
        return true;
    }

    // Full layout check, run once per grid. Returns what's wrong, or null.
    const char* ValidateLayout(ActorMap& map, const FChunkedFixedUObjectArray& all, std::vector<u32>& scratch)
    {
        if (map.Num <= 0 || map.Num > 2000000 || map.Num > map.Max) return "bad size";
        if (map.Bits != map.Num || map.Bits > map.MaxBits) return "bad bit count";
        if (map.NumFree < 0 || map.NumFree > map.Num) return "bad free count";
        scratch.assign(static_cast<std::size_t>(NumWords(map.Num)), 0);
        u32* chain = scratch.data();
        __try
        {
            if (!BitsFromFreeList(map, chain)) return "bad free list";
            const u32* bits = AllocationBits(map);
            for (int w = 0; w < NumWords(map.Num); ++w)
                if (bits[w] != chain[w]) return "allocation bits don't match the free list";
            int stale = 0;
            for (int i = 0; i < map.Num; ++i)
            {
                if (!(bits[i / 32] >> (i % 32) & 1u)) continue; // entry i isn't in use. There is one bit per entry
                const ActorEntry& entry = reinterpret_cast<const ActorEntry*>(map.Data)[i];
                if (!IsValidObject(entry.Actor, all)) ++stale;
                if (entry.StartX < -1 || entry.StartX > 100000) return "bad cell info";
                if (entry.StartX < 0) continue; // not in the grid yet
                if (entry.EndX < entry.StartX || entry.EndX > 100000 || entry.EndY < entry.StartY) return "bad cell info";
            }
            // Destroyed actors can stay in the map until ARK drops them. More than 1% means we're misreading it.
            if (stale * 100 > map.Num - map.NumFree) return "bad actor pointers";
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return "access violation"; }
        return nullptr;
    }

    // The weak pointer is right after the actor. It can be asked about without touching the actor's memory, which may be gone
    bool IsAlive(const ActorEntry& entry) { return g_is_alive(entry.Info); }

    // Marks the entries whose actor is gone. Returns how many, or -1 if the memory couldn't be read.
    int FindDead(ActorMap& map, u32* dead_bits)
    {
        int count = 0;
        __try
        {
            const u32* bits = AllocationBits(map);
            const auto* entries = reinterpret_cast<const ActorEntry*>(map.Data);
            for (int w = 0, words = NumWords(map.Num); w < words; ++w)
            {
                dead_bits[w] = 0;
                for (int b = 0, last = (std::min)(32, map.Num - w * 32); b < last; ++b)
                    if ((bits[w] >> b & 1u) && !IsAlive(entries[w * 32 + b])) { dead_bits[w] |= 1u << b; ++count; }
            }
            return count;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // Picks the entries ARK gets to see this tick: awake, due or marked. The ones whose actor is gone are kept apart.
    // Returns how many of those there are, or -1 if the memory couldn't be read.
    int SelectEntries(ActorMap& map, u32* shown_bits, u32* dead_bits, unsigned char* was_stasised)
    {
        __try
        {
            const u32* bits = AllocationBits(map);
            const auto* entries = reinterpret_cast<const ActorEntry*>(map.Data);
            const bool any_marked = g_marked_count > 0;
            const int ahead = 4 * g_interval; // entries. Four turns early is enough for the memory to arrive
            int turn = g_turn, count = 0;
            for (int w = 0, words = NumWords(map.Num); w < words; ++w)
            {
                const u32 used = bits[w];
                u32 shown = 0, dead = 0;
                const int last = (std::min)(32, map.Num - w * 32);
                for (int b = 0; b < last; ++b)
                {
                    const bool its_turn = turn == 0;
                    if (++turn >= g_interval) turn = 0;
                    if (!(used >> b & 1u)) continue;
                    const int i = w * 32 + b;
                    const ActorEntry& entry = entries[i];
                    if (its_turn && i + ahead < map.Num) // the CPU starts fetching a later one, so nothing waits for it. A wrong address does nothing
                    {
                        const char* later = static_cast<const char*>(entries[i + ahead].Actor);
                        _mm_prefetch(later + g_index_offset, _MM_HINT_T0);
                        _mm_prefetch(later + g_stasised.Offset, _MM_HINT_T0);
                    }
                    if (!its_turn && entry.StartX >= 0 && was_stasised[i] && !(any_marked && IsMarked(entry.Actor))) continue;
                    if (!IsAlive(entry)) { dead |= 1u << b; ++count; was_stasised[i] = 0; continue; }
                    shown |= 1u << b;
                    was_stasised[i] = IsStasisedDino(entry.Actor);
                }
                shown_bits[w] = shown;
                dead_bits[w] = dead;
                g_total_shown += __popcnt(shown);
            }
            return count;
        }
        __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    }

    // Hides the entries that aren't in the given bits until the end of the scope. ARK can remove entries during the call,
    // but adding any could rehash the map and lose the hidden ones.
    // The part after ~ runs at the end of the scope, however it ends, like Dispose with "using" in C#. It can't return
    // anything, so it reports trouble in Broken, which is static to still be there afterwards.
    struct ScopedHiddenEntries
    {
        ScopedHiddenEntries(ActorMap& map, const std::vector<u32>& shown) : It(map), Shown(shown), Num(map.Num), NumFree(map.NumFree), FirstFree(map.FirstFree)
        {
            u32* bits = AllocationBits(map);
            const int words = NumWords(Num);
            std::copy(bits, bits + words, g_saved_bits.begin());
            std::copy(Shown.begin(), Shown.begin() + words, bits);
        }
        ~ScopedHiddenEntries()
        {
            u32* bits = AllocationBits(It);
            if (It.Num == Num && It.NumFree == NumFree && It.FirstFree == FirstFree)
            {
                for (int w = 0; w < NumWords(Num); ++w) bits[w] |= g_saved_bits[w] & ~Shown[w];
                return;
            }
            // Entries were removed during the call. Restoring the old bits would bring them back.
            // Nothing here may need memory, because an exception in this part would end the server.
            const int words = NumWords(It.Num);
            if (static_cast<std::size_t>(words) <= g_free_bits.size() && BitsFromFreeList(It, g_free_bits.data())) std::copy_n(g_free_bits.data(), words, bits);
            else
            {
                Broken = true;
                const FChunkedFixedUObjectArray& all = Objects();
                for (int i = 0; i < (std::min)(Num, It.Num); ++i)
                    if ((g_saved_bits[i / 32] & ~Shown[i / 32]) >> (i % 32) & 1u)
                        if (IsValidObject(reinterpret_cast<const ActorEntry*>(It.Data)[i].Actor, all)) bits[i / 32] |= 1u << (i % 32);
            }
        }
        ScopedHiddenEntries(const ScopedHiddenEntries&) = delete;
        ScopedHiddenEntries& operator=(const ScopedHiddenEntries&) = delete;
        ActorMap& It;
        const std::vector<u32>& Shown;
        int Num, NumFree, FirstFree;
        static inline bool Broken = false;
    };

    bool IsIn(const std::vector<const void*>& grids, const void* grid) { return std::find(grids.begin(), grids.end(), grid) != grids.end(); }

    void MakeRoom(const ActorMap& map)
    {
        const std::size_t words = static_cast<std::size_t>(NumWords(map.Num));
        if (g_saved_bits.size() >= words) return;
        // g_saved_bits last, because its size says whether all of them have room
        g_free_bits.resize(words * 2);
        g_shown_bits.resize(words * 2);
        g_dead_bits.resize(words * 2);
        g_saved_bits.resize(words * 2);
    }

    // Before ARK sorts: checks the list once per grid, picks the entries that need it, and hides the rest.
    bool PrepareSort(void* grid)
    {
        g_sorted_this_tick = true;
        if (g_interval <= 1) return false;
        ActorMap& map = *reinterpret_cast<ActorMap*>(static_cast<char*>(grid) + g_map_offset);
        // Another plugin can leave out sorts. Then creatures that woke up in between aren't known here, so ARK sorts everything
        const bool missed_one = std::exchange(g_last_sort[grid], g_tick_number) != g_tick_number - 1;
        if (missed_one || g_sort_all || ReadAt<unsigned char>(grid, g_rebuild_offset) || map.Num < kMinActors)
        {
            g_was_stasised.erase(grid);
            return false;
        }
        if (!IsIn(g_checked_grids, grid))
        {
            std::vector<u32> scratch;
            if (const char* wrong = ValidateLayout(map, Objects(), scratch))
            {
                Disable((std::string("unexpected actor map layout, ") + wrong).c_str());
                return false;
            }
            if (ReadAt<const void* const*>(grid, 0)[kRemoveSlot] != reinterpret_cast<const void*>(g_remove))
            {
                Disable("the grid takes actors out in an unknown way");
                return false;
            }
            g_checked_grids.push_back(grid);
        }
        if (map.Bits != map.Num) { Disable("actor map size doesn't match its bits"); return false; }
        MakeRoom(map);
        std::vector<unsigned char>& was_stasised = g_was_stasised[grid];
        if (was_stasised.size() < static_cast<std::size_t>(map.Num)) was_stasised.resize(static_cast<std::size_t>(map.Num) + 1000, 0);
        const int dead = SelectEntries(map, g_shown_bits.data(), g_dead_bits.data(), was_stasised.data());
        if (dead < 0)
        {
            Disable("access violation reading the actor map");
            return false;
        }
        if (dead > 0) DropDead(grid);
        if (!IsIn(g_hidden_grids, grid)) g_hidden_grids.push_back(grid);
        ++g_sorts;
        g_total_actors += map.Num - map.NumFree;
        return true;
    }
}

namespace
{
    // ARK normally drops an actor that's gone within a tick. Hidden ones can stay for up to g_interval ticks, and when ARK
    // rebuilds the whole grid it looks at the actor's memory before it checks whether the actor is still there.
    // So the ones in g_dead_bits are taken out first, with the function that ARK's own sort ends with. Letting ARK sort only
    // those isn't safe: it can still start a rebuild in the middle, for an actor outside the grid.
    void DropDead(void* grid)
    {
        ActorMap& map = *reinterpret_cast<ActorMap*>(static_cast<char*>(grid) + g_map_offset);
        // Taking one out only frees its own slot, the others stay where they are
        for (int i = 0; i < map.Num; ++i)
        {
            if (!(g_dead_bits[i / 32] >> (i % 32) & 1u)) continue;
            // A copy, like ARK makes, because the entry is gone before the function ends
            alignas(8) char info[sizeof(ActorEntry::Info)];
            std::memcpy(info, reinterpret_cast<const ActorEntry*>(map.Data)[i].Info, sizeof(info));
            g_remove(grid, info);
        }
        ++g_drops;
    }

    // Before ARK gets to see every entry. Also once after this is turned off
    void DropAllDead(void* grid)
    {
        if (!IsIn(g_hidden_grids, grid)) return;
        ActorMap& map = *reinterpret_cast<ActorMap*>(static_cast<char*>(grid) + g_map_offset);
        if (map.Num <= 0 || map.Bits != map.Num) return;
        MakeRoom(map);
        const int dead = FindDead(map, g_dead_bits.data());
        if (dead > 0) DropDead(grid);
        if (g_interval <= 1) std::erase(g_hidden_grids, grid); // nothing is hidden any more
        if (dead < 0) Disable("access violation reading the actor map");
    }

    void SortGrid(void* grid)
    {
        bool ready = false;
        const auto start = Clock::now();
        try { ready = PrepareSort(grid); }
        catch (...) { Disable("exception in PrepareSort"); }
        g_pick_ms += MsSince(start);
        if (!ready)
        {
            try { DropAllDead(grid); }
            catch (...) { Disable("exception in DropAllDead"); }
            Sorting_PrepareForReplication_original(grid);
            return;
        }
        ActorMap& map = *reinterpret_cast<ActorMap*>(static_cast<char*>(grid) + g_map_offset);
        auto& rebuild = *reinterpret_cast<unsigned char*>(static_cast<char*>(grid) + g_rebuild_offset);
        const auto* bias = reinterpret_cast<const double*>(static_cast<char*>(grid) + g_bias_offset);
        const double bias_x = bias[0], bias_y = bias[1];
        {
            const ScopedHiddenEntries hidden(map, g_shown_bits);
            Sorting_PrepareForReplication_original(grid);
        }
        const bool broken = std::exchange(ScopedHiddenEntries::Broken, false);
        if (broken)
        {
            // Dead entries can't be taken out safely now, so this doesn't ask for a rebuild either
            std::erase(g_hidden_grids, grid);
            Disable("free list is corrupt");
            return;
        }
        // An actor outside the grid bounds triggers a full rebuild, which has to see every entry
        if (rebuild || bias[0] != bias_x || bias[1] != bias_y)
        {
            ++g_rebuilds;
            rebuild = 1;
            try { DropAllDead(grid); }
            catch (...) { Disable("exception in DropAllDead"); }
            Sorting_PrepareForReplication_original(grid);
        }
    }

    void EndSort()
    {
        g_sorted_this_tick = false;
        ClearMarked();
        const std::vector<const void*> late = std::exchange(g_marked_late, {});
        for (const void* actor : late) MarkForSort(actor);
        if (std::exchange(g_sort_all_next, false)) g_sort_all = true;
    }
}

DECLARE_HOOK(Sorting_ServerReplicateActors, int, void*, float);
int Hook_Sorting_ServerReplicateActors(void* _this, float delta)
{
    if (g_interval > 1) g_turn = (g_turn + 1) % g_interval;
    ++g_ticks;
    ++g_tick_number;
    g_in_replication = true;
    const int sent = Sorting_ServerReplicateActors_original(_this, delta);
    g_in_replication = false;
    try { EndSort(); } catch (...) { Disable("exception in EndSort"); }
    return sent;
}

void Hook_Sorting_PrepareForReplication(void* _this)
{
    if (!OnGameThread() || !g_in_replication) { Sorting_PrepareForReplication_original(_this); return; }
    const auto start = Clock::now();
    SortGrid(_this);
    g_sort_ms += MsSince(start);
}

DECLARE_HOOK(Sorting_Unstasis, void, APrimalDinoCharacter*);
void Hook_Sorting_Unstasis(APrimalDinoCharacter* _this)
{
    const bool slept = g_interval > 1 && OnGameThread() && IsStasisedDino(_this); // often called on awake dinos too
    Sorting_Unstasis_original(_this);
    if (slept) MarkForSort(_this);
}

DECLARE_HOOK(Sorting_ActorTeleportTo, bool, AActor*, const FVector*, const FRotator*, bool, bool);
bool Hook_Sorting_ActorTeleportTo(AActor* _this, const FVector* to, const FRotator* facing, bool test, bool no_check)
{
    if (!test && OnGameThread()) MarkForSort(_this);
    return Sorting_ActorTeleportTo_original(_this, to, facing, test, no_check);
}

DECLARE_HOOK(Sorting_CharacterTeleportTo, bool, AActor*, const FVector*, const FRotator*, bool, bool);
bool Hook_Sorting_CharacterTeleportTo(AActor* _this, const FVector* to, const FRotator* facing, bool test, bool no_check)
{
    if (!test && OnGameThread()) MarkForSort(_this);
    return Sorting_CharacterTeleportTo_original(_this, to, facing, test, no_check);
}

namespace
{
    Hook g_hooks[] = {
        HOOK("APrimalDinoCharacter.Unstasis()", Sorting_Unstasis),
        HOOK("AActor.TeleportTo(UE::Math::TVector<double>&,UE::Math::TRotator<double>&,bool,bool)", Sorting_ActorTeleportTo),
        HOOK("APrimalCharacter.TeleportTo(UE::Math::TVector<double>&,UE::Math::TRotator<double>&,bool,bool)", Sorting_CharacterTeleportTo),
        HOOK("UReplicationGraphNode_GridSpatialization2D.PrepareForReplication()", Sorting_PrepareForReplication),
        HOOK("UShooterReplicationGraph.ServerReplicateActors(float)", Sorting_ServerReplicateActors),
    };

    void SetInterval(int every)
    {
        g_interval = every;
        g_turn = 0;
        g_checked_grids.clear();
        g_was_stasised.clear();
        g_last_sort.clear();
        ClearMarked();
    }

    class Sorting : public Feature
    {
    public:
        Sorting() : Feature("Sorting", "sorting", "ARK_SLEEPER_SORTING_PLUGIN", true) {}

        void ReadConfig(const ConfigBlock& block) override
        {
            g_config_interval = static_cast<int>(block.Number("SleepingEvery", kNormalInterval, kEvery));
        }
        GameNames::List Needs() const override
        {
            return { { kIsAlive, kRemove, "Global.GUObjectArray", "UObjectBase.InternalIndex", "FUObjectItem.Object",
                     "UReplicationGraphNode_GridSpatialization2D.DynamicSpatializedActors",
                     "UReplicationGraphNode_GridSpatialization2D.bNeedsRebuild",
                     "UReplicationGraphNode_GridSpatialization2D.SpatialBias",
                     "UReplicationGraphNode_GridSpatialization2D::FCachedDynamicActorInfo.CellInfo" },
                     { "UPrimalActor.bStasised", "UPrimalActor.bIsPrimalDino" } };
        }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            using GameNames::FieldOffset;
            g_is_alive = reinterpret_cast<bool (*)(const void*)>(GetAddress(kIsAlive));
            g_remove = reinterpret_cast<void (*)(void*, const void*)>(GetAddress(kRemove));
            g_index_offset = FieldOffset("UObjectBase.InternalIndex");
            g_object_offset = FieldOffset("FUObjectItem.Object");
            g_map_offset = FieldOffset("UReplicationGraphNode_GridSpatialization2D.DynamicSpatializedActors");
            g_rebuild_offset = FieldOffset("UReplicationGraphNode_GridSpatialization2D.bNeedsRebuild");
            g_bias_offset = FieldOffset("UReplicationGraphNode_GridSpatialization2D.SpatialBias");
            g_stasised = GameNames::FindFlag("UPrimalActor.bStasised");
            g_is_dino = GameNames::FindFlag("UPrimalActor.bIsPrimalDino");
            const bool found = g_is_alive && g_remove && g_index_offset > 0 && g_object_offset >= 0 && g_map_offset > 0 && g_rebuild_offset > 0 && g_bias_offset > 0 &&
                               g_stasised.Offset > 0 && g_is_dino.Offset > 0 &&
                               FieldOffset("UReplicationGraphNode_GridSpatialization2D::FCachedDynamicActorInfo.CellInfo") == 32;
            return found ? "" : "unexpected field offsets, probably an ARK update";
        }
        void SetOn(bool on) override
        {
            Feature::SetOn(on);
            SetInterval(on ? g_config_interval : 1);
        }
        std::string SetValue(double ticks) override
        {
            if (!kEvery.Allow(ticks)) return UseANumber(kEvery, "ticks");
            SetOn(true);
            SetInterval(static_cast<int>(ticks));
            return "";
        }
        void ResetCounters() override
        {
            g_sort_ms = g_pick_ms = 0.0;
            g_ticks = g_sorts = g_total_shown = g_total_actors = g_rebuilds = g_drops = 0;
        }
        std::string Details() const override
        {
            char line[300];
            if (!g_ticks) return "Nothing measured yet, it needs a player online";
            std::snprintf(line, sizeof(line), "Every %d ticks, %.2f ms per tick (%.2f of it ours) over %lld ticks, %lld of %lld actors sorted per tick, %lld grid rebuilds, dead ones taken out %lld times",
                          g_interval, g_sort_ms / g_ticks, g_pick_ms / g_ticks, g_ticks, g_sorts ? g_total_shown / g_sorts : 0, g_sorts ? g_total_actors / g_sorts : 0, g_rebuilds, g_drops);
            return line;
        }
    } g_feature;

    // Called in the middle of a sort, so it only stops the next ones and leaves the lists alone
    // Also called after running out of memory. An exception from here would leave a hook and end the server
    void Disable(const char* why)
    {
        g_interval = 1;
        g_feature.On = false;
        try
        {
            g_feature.WhyOff = why;
            Log::GetLog()->error("Sorting turned itself off: {}", why);
        }
        catch (...) {}
    }
}

Feature& SortingFeature() { return g_feature; }
