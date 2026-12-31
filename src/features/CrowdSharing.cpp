// Crowd sharing: move creatures on more CPU cores, split by crowd.
//
// What ARK does
//   When more than 256 creatures move in a tick, it splits the area they're in into 16 to 625 squares and moves the
//   squares on several CPU cores. It does that in four rounds, so that two neighbouring squares never run together.
//   Creatures gather around players, so most of them end up in a few squares, and the game thread waits for those.
//
// What this changes
//   The creatures are grouped into crowds instead: any two closer than 50 m are in the same crowd, directly or through
//   others. Each crowd is one job, unless there are more than MaxCores. All jobs run in the first round. ARK's own code still does the moving.
//   It starts from more than 64 moves instead of 256 (FromMoves). MaxCores puts the crowds into that many jobs, so no more cores than that are used at once.
//
// Side effects
//   Uses more CPU time in total, on the other cores.
//   More creatures move at the same moment than in ARK's way, but never two that are within 50 m of each other.
//   A mod whose creatures use shared data while they move could already go wrong with ARK's sharing. This makes it likelier.
//
// ARK functions hooked
//   UDeferredMovementContext::Process                  one tick's moves
//   FDeferredMovementThreadPool::ParallelFor           one round of them
//   This depends on how those two work inside. It stays off unless they are byte for byte the ones it was made for.

#include "Features.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <map>
#include <tuple>

namespace
{
    constexpr Limits kDistance = { 40.0, 1000.0 }; // m
    constexpr Limits kFrom = { 32.0, 256.0 };      // moves
    constexpr Limits kCores = { 0.0, 64.0 };       // 0 is no limit
    constexpr double kNormalDistance = 50.0;
    constexpr int kArksFrom = 256, kNormalFrom = 64;
    constexpr int kNormalCores = 6;

    // ARK's own data. A move's number is its place in the list of all moves.
    struct EngineArray { void* Data; int Num, Max; };
    struct Square { EngineArray Moves, Moved; bool Used; }; // Moves holds the numbers of the moves in this square
    static_assert(sizeof(Square) == 0x28);
    constexpr int kFewestSquares = 16, kMostSquares = 625; // ARK makes 4 x 4 to 25 x 25
    constexpr int kRounds = 4;
    constexpr int kMoveSize = 16;       // bytes. A move starts with a weak pointer to what moves
    constexpr int kPositionOffset = 32; // in a transform, after the rotation
    constexpr int kMostRefused = 1000;  // after so many, something is wrong and not just rare

    double g_config_distance = kNormalDistance, g_distance = kNormalDistance; // m
    int g_config_from = kNormalFrom, g_from_wanted = kNormalFrom;
    int g_config_cores = kNormalCores, g_cores = kNormalCores;
    int g_from = kArksFrom;            // what is in ARK's code now
    bool g_from_failed = false;
    void* g_from_at = nullptr;         // where in ARK's code it is
    int g_updated_offset = -1, g_transform_offset = -1;

    DWORD g_thread = 0;                // the thread inside Process, 0 when none is
    int g_round = 0;                   // which of the four, in this Process
    bool g_ours = false;               // this Process is shared out by crowd
    std::vector<std::vector<int>> g_jobs; // move numbers, one list per crowd
    std::vector<Square*> g_lent;       // ARK's squares while they hold our jobs
    std::vector<EngineArray> g_lent_moves; // and what was in them

    long long g_ticks = 0, g_shared_ticks = 0, g_refused = 0, g_job_count = 0, g_move_count = 0;
    std::string g_refused_why;

    bool Refuse(const char* why) { ++g_refused; g_refused_why = why; return false; }

    // Changes the 256 in ARK's code. Only while Process isn't running
    void SetFrom(int from)
    {
        if (!g_from_at || from == g_from || g_from_failed) return;
        DWORD old = 0;
        if (!VirtualProtect(g_from_at, sizeof(from), PAGE_EXECUTE_READWRITE, &old))
        {
            g_from_failed = true;
            Log::GetLog()->error("CrowdSharing: FromMoves stays at {}, Windows didn't allow the change", g_from);
            return;
        }
        std::memcpy(g_from_at, &from, sizeof(from));
        VirtualProtect(g_from_at, sizeof(from), old, &old);
        FlushInstructionCache(GetCurrentProcess(), g_from_at, sizeof(from));
        g_from = from;
    }

    // Follows the links in a crowd to the one creature that stands for all of it, and shortens them on the way.
    int FindHead(std::vector<int>& head, int i)
    {
        while (head[i] != i) i = head[i] = head[head[i]];
        return i;
    }

    // For each creature, the number of the one that stands for its whole crowd. Seen from above, distance in cm.
    // Only creatures in the same or a touching square of that size are compared, so many players don't make it slow.
    std::vector<int> FindCrowds(const std::vector<FVector>& positions, double distance)
    {
        const int count = static_cast<int>(positions.size());
        std::vector<int> head(count); // everyone starts as a crowd of one
        for (int i = 0; i < count; ++i) head[i] = i;

        struct Place { long long X, Y; int Who; };
        std::vector<Place> places(count);
        for (int i = 0; i < count; ++i)
            places[i] = { static_cast<long long>(std::floor(positions[i].X / distance)), static_cast<long long>(std::floor(positions[i].Y / distance)), i };
        const auto before = [](const Place& a, const Place& b) { return std::tie(a.X, a.Y) < std::tie(b.X, b.Y); };
        std::sort(places.begin(), places.end(), before);

        for (int i = 0; i < count; ++i)
        {
            const Place& place = places[i];
            // Joins it with the creatures close to it, from place j on, in column x up to row last_y
            const auto join = [&](std::size_t j, long long x, long long last_y)
            {
                for (; j < places.size() && places[j].X == x && places[j].Y <= last_y; ++j)
                {
                    const FVector &a = positions[place.Who], &b = positions[places[j].Who];
                    const double dx = a.X - b.X, dy = a.Y - b.Y;
                    if (dx * dx + dy * dy < distance * distance) head[FindHead(head, place.Who)] = FindHead(head, places[j].Who);
                }
            };
            // Only the squares after its own, because the ones before it have already looked at this one
            join(i + 1, place.X, place.Y + 1);
            const Place next_column{ place.X + 1, place.Y - 1, 0 };
            join(std::lower_bound(places.begin(), places.end(), next_column, before) - places.begin(), place.X + 1, place.Y + 1);
        }
        for (int i = 0; i < count; ++i) head[i] = FindHead(head, i);
        return head;
    }

    // Step 1: collects the numbers of all moves from ARK's squares, and checks that everything looks as expected.
    bool ReadMoves(const EngineArray* round, const EngineArray& moves, std::vector<int>& move_numbers)
    {
        const EngineArray& squares = round[1]; // right after the first round's list
        if (squares.Num < kFewestSquares || squares.Num > kMostSquares || !squares.Data) return Refuse("the number of squares");
        const auto* first = static_cast<const Square*>(squares.Data);
        std::vector<bool> listed(moves.Num > 0 ? moves.Num : 0);
        for (int i = 0; i < squares.Num; ++i)
        {
            const EngineArray& list = first[i].Moves;
            if (list.Num < 0 || list.Num > moves.Num || (list.Num && !list.Data)) return Refuse("a square's list");
            if (first[i].Moved.Num) return Refuse("a square that has already moved");
            for (int k = 0; k < list.Num; ++k)
            {
                const int number = static_cast<const int*>(list.Data)[k];
                if (number < 0 || number >= moves.Num) return Refuse("a move's number");
                if (listed[number]) return Refuse("a move that is listed twice"); // it would run on two cores at once
                listed[number] = true;
                move_numbers.push_back(number);
            }
        }
        // The four rounds together have to hold the same moves
        std::size_t in_rounds = 0;
        for (int r = 0; r < kRounds; ++r) // their lists lie one below the other
        {
            const EngineArray& list = round[-r];
            for (int i = 0; i < list.Num; ++i)
            {
                const auto* square = static_cast<const Square* const*>(list.Data)[i];
                if (square < first || square >= first + squares.Num) return Refuse("a round's list");
                in_rounds += square->Moves.Num;
            }
        }
        return in_rounds == move_numbers.size() && !move_numbers.empty() ? true : Refuse("rounds that don't add up");
    }

    // Step 2: where each of them is.
    bool ReadPositions(const EngineArray& moves, const std::vector<int>& move_numbers, std::vector<FVector>& positions)
    {
        for (const int number : move_numbers)
        {
            const auto* weak = reinterpret_cast<const TWeakObjectPtr<UObject>*>(static_cast<const char*>(moves.Data) + number * kMoveSize);
            const UObject* movement = const_cast<TWeakObjectPtr<UObject>*>(weak)->Get();
            if (!movement) return Refuse("a creature that is gone");
            const void* body = ReadAt<const void*>(movement, g_updated_offset);
            if (!body) return Refuse("a creature without a body");
            positions.push_back(ReadAt<FVector>(body, g_transform_offset + kPositionOffset));
        }
        return true;
    }

    // Step 3: one job per crowd, the biggest first so that no core is left with a big one at the end.
    void MakeJobs(const std::vector<int>& move_numbers, const std::vector<FVector>& positions, int most)
    {
        const std::vector<int> head = FindCrowds(positions, g_distance * 100.0);
        std::map<int, std::vector<int>> crowds;
        for (std::size_t i = 0; i < move_numbers.size(); ++i) crowds[head[i]].push_back(move_numbers[i]);
        g_jobs.clear();
        for (auto& [i, crowd] : crowds) g_jobs.push_back(std::move(crowd));
        const auto bigger = [](const std::vector<int>& a, const std::vector<int>& b) { return a.size() > b.size(); };
        std::sort(g_jobs.begin(), g_jobs.end(), bigger);
        if (g_jobs.size() <= static_cast<std::size_t>(most)) return;
        // Too many: each crowd left over joins the job that has the least to do. That's safe, because one job is always
        // run by one thread. It costs little time, because the others have to wait for the biggest crowd anyway.
        for (std::size_t i = most; i < g_jobs.size(); ++i)
        {
            const auto smaller = [](const std::vector<int>& a, const std::vector<int>& b) { return a.size() < b.size(); };
            std::vector<int>& least = *std::min_element(g_jobs.begin(), g_jobs.begin() + most, smaller);
            least.insert(least.end(), g_jobs[i].begin(), g_jobs[i].end());
        }
        g_jobs.resize(most);
        std::sort(g_jobs.begin(), g_jobs.end(), bigger);
    }

    // Works out the jobs. False if something isn't as expected, and then this tick goes ARK's way.
    bool PlanJobs(const EngineArray* round, const EngineArray& moves)
    {
        std::vector<int> move_numbers;
        std::vector<FVector> positions; // in the same order
        if (!ReadMoves(round, moves, move_numbers) || !ReadPositions(moves, move_numbers, positions)) return false;
        // Each job borrows one of ARK's squares, so there can't be more jobs than squares
        MakeJobs(move_numbers, positions, g_cores > 0 ? (std::min)(g_cores, round[1].Num) : round[1].Num);
        g_lent.resize(g_jobs.size());
        g_lent_moves.resize(g_jobs.size());
        g_job_count += static_cast<long long>(g_jobs.size());
        g_move_count += static_cast<long long>(move_numbers.size());
        return true;
    }

    // Tells ARK's code from what it was when this was made (FNV-1a)
    std::uint64_t Fingerprint(const char* function, std::size_t size)
    {
        constexpr std::size_t kSkipped = 16; // another plugin's hook may have changed these
        std::uint64_t hash = 0xcbf29ce484222325ull;
        for (std::size_t i = kSkipped; i < size; ++i) hash = (hash ^ static_cast<unsigned char>(function[i])) * 0x100000001b3ull;
        return hash;
    }
}

DECLARE_HOOK(Crowd_Process, void, void*, float);
void Hook_Crowd_Process(void* _this, float delta)
{
    const bool on = CrowdSharingFeature().On;
    if (OnGameThread()) SetFrom(on ? g_from_wanted : kArksFrom);
    g_round = 0;
    g_ours = false;
    g_thread = GetCurrentThreadId();
    Crowd_Process_original(_this, delta);
    g_thread = 0; // rounds from anywhere else are left alone
}

DECLARE_HOOK(Crowd_ParallelFor, void, void*, int, void*);
void Hook_Crowd_ParallelFor(void* _this, int count, void* job)
{
    Feature& feature = CrowdSharingFeature();
    if ((!feature.On && !g_ours) || GetCurrentThreadId() != g_thread) return Crowd_ParallelFor_original(_this, count, job);
    const int round_no = g_round++;
    // The job is a function, and from 0x10 on what it holds: its own table, what all rounds share (the moves),
    // and this round's list of squares. The next value is 0 in the build this was made for
    void* const* held = static_cast<void* const*>(job) + 2;
    auto* const round = static_cast<EngineArray*>(held[2]);
    if (round_no == 0 && held[1] && round && !held[3])
    {
        try { g_ours = PlanJobs(round, **static_cast<EngineArray* const*>(held[1])); }
        catch (...) { g_ours = Refuse("an error in this plugin"); }
        if (g_ours) ++g_shared_ticks;
        else if (g_refused >= kMostRefused && g_refused > g_shared_ticks)
            feature.Fail("ARK's lists didn't look right " + std::to_string(g_refused) + " times, last reason: " + g_refused_why);
    }
    if (!g_ours || round_no >= kRounds) return Crowd_ParallelFor_original(_this, count, job);
    if (round_no > 0) return; // everything has moved in the first round

    // ARK's squares and its list of them are lent to our jobs for the length of this call
    const int jobs = static_cast<int>(g_jobs.size());
    auto* const first = static_cast<Square*>(round[1].Data);
    for (int i = 0; i < jobs; ++i)
    {
        g_lent[i] = first + i;
        const int size = static_cast<int>(g_jobs[i].size());
        g_lent_moves[i] = std::exchange(first[i].Moves, EngineArray{ g_jobs[i].data(), size, size });
    }
    const EngineArray arks_round = std::exchange(*round, EngineArray{ g_lent.data(), jobs, jobs });
    Crowd_ParallelFor_original(_this, jobs, job);
    *round = arks_round;
    for (int i = 0; i < jobs; ++i) first[i].Moves = g_lent_moves[i];
}

namespace
{
    Hook g_hooks[] = {
        HOOK("UDeferredMovementContext.Process(float)", Crowd_Process),
        HOOK("FDeferredMovementThreadPool.ParallelFor(int,TFunction<void__cdecl(int)>&)", Crowd_ParallelFor),
    };

    class CrowdSharing : public Feature
    {
    public:
        CrowdSharing() : Feature("CrowdSharing", "crowds", "ARK_CROWD_SHARING_PLUGIN", true) {}

        void ReadConfig(const ConfigBlock& block) override
        {
            g_config_distance = block.Number("DistanceMeters", kNormalDistance, kDistance);
            g_config_from = static_cast<int>(block.Number("FromMoves", kNormalFrom, kFrom));
            g_config_cores = static_cast<int>(std::ceil(block.Number("MaxCores", kNormalCores, kCores)));
        }
        GameNames::List Needs() const override { return { { "UMovementComponent.UpdatedComponent", "USceneComponent.ComponentToWorld", "FWeakObjectPtr.Get(bool)" } }; }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            g_updated_offset = GameNames::FieldOffset("UMovementComponent.UpdatedComponent");
            g_transform_offset = GameNames::FieldOffset("USceneComponent.ComponentToWorld");
            auto* process = static_cast<char*>(GetAddress(g_hooks[0].Function));
            const auto* parallel_for = static_cast<const char*>(GetAddress(g_hooks[1].Function));
            if (!process || !parallel_for || g_updated_offset <= 0 || g_transform_offset <= 0) return "something it needs wasn't found";
            // Made for ARK build 27643206. After an update that changes these, someone has to look at them again.
            // The third is what each job runs. It has no name, but in this build it is this far before Process, which the first check makes sure of.
            if (Fingerprint(process, 0xc47) != 0xaa75acc4ceed1dfbull || Fingerprint(parallel_for, 0x330) != 0xe04e3b7212aca6cbull ||
                Fingerprint(process - 0xe30, 0x277) != 0xbf2a5db17f317c33ull)
                return "ARK's own code for this has changed, so this feature needs a plugin update";
            // "cmp edx, 256": two bytes for the instruction (81 fa), then the number
            const auto* compare = reinterpret_cast<const unsigned char*>(process) + 0xc4;
            if (compare[0] != 0x81 || compare[1] != 0xfa || ReadAt<int>(compare, 2) != kArksFrom) return "ARK's number of moves wasn't found";
            g_from_at = process + 0xc6;
            return "";
        }
        void SetOn(bool on) override
        {
            Feature::SetOn(on);
            g_distance = g_config_distance;
            g_from_wanted = g_config_from;
            g_cores = g_config_cores;
            if (!on && !g_thread) SetFrom(kArksFrom); // in the middle of Process, the next one does it
        }
        std::string SetValue(double meters) override
        {
            if (!kDistance.Allow(meters)) return UseANumber(kDistance, "meters");
            Use(meters, g_from_wanted, g_cores);
            return "";
        }
        // "from64" is FromMoves, "cores4" is MaxCores
        std::string SetText(const std::string& text) override
        {
            int number = 0;
            char rest = 0;
            if (std::sscanf(text.c_str(), "from%d%c", &number, &rest) == 1)
            {
                if (!kFrom.Allow(number)) return "Use from32 to from256. ";
                Use(g_distance, number, g_cores);
                return "";
            }
            if (std::sscanf(text.c_str(), "cores%d%c", &number, &rest) == 1)
            {
                if (!kCores.Allow(number)) return "Use cores1 to cores64, or cores0 for no limit. ";
                Use(g_distance, g_from_wanted, number);
                return "";
            }
            return "Use on, off, a number of meters, from64 for FromMoves, or cores4 for MaxCores. ";
        }
        // On with these, until the next restart
        void Use(double distance, int from, int cores)
        {
            SetOn(true);
            g_distance = distance;
            g_from_wanted = from;
            g_cores = cores;
        }
        void BeginTick(UWorld*) override { if (On) ++g_ticks; } // ARK runs Process many times per tick, mostly with nothing to move
        void ResetCounters() override { g_ticks = g_shared_ticks = g_refused = g_job_count = g_move_count = 0; }
        std::string Details() const override
        {
            char line[400];
            std::snprintf(line, sizeof(line), "Crowd distance %.0f m, for ticks with more than %d moves, cores: %s. Shared out %lld times in %lld ticks, %.0f moves in %.1f jobs each",
                          g_distance, On && !g_from_failed ? g_from_wanted : g_from, g_cores ? std::to_string(g_cores).c_str() : "no limit", g_shared_ticks, g_ticks,
                          g_shared_ticks ? 1.0 * g_move_count / g_shared_ticks : 0.0, g_shared_ticks ? 1.0 * g_job_count / g_shared_ticks : 0.0);
            return line + (g_refused ? ", and used ARK's own way " + std::to_string(g_refused) + " times, last reason: " + g_refused_why : "");
        }
    } g_feature;
}

Feature& CrowdSharingFeature() { return g_feature; }
