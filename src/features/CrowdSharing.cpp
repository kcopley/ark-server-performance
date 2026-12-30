// Crowd sharing: move creatures on every CPU core, one crowd per core.
//
// What ARK does
//   When more than 256 creatures move in a tick, it lays a grid of 16 to 625 squares over all of them and moves the
//   squares on other cores, in four rounds so that two neighbouring squares never run together. Creatures gather
//   around players, so most of them end up in a few squares, and the game thread waits for those.
//
// What this changes
//   The creatures are grouped into crowds instead: any two closer than 50 m are in the same crowd, directly or through
//   others. Each crowd is one job, and all jobs run in one round. ARK's own code still does the moving.
//
// Side effects
//   More creatures move at the same moment than in ARK's way, but never two that are within 50 m of each other.
//   A mod whose creatures touch shared data while they move could already go wrong with ARK's sharing. This makes it likelier.
//
// ARK functions hooked
//   UDeferredMovementContext::Process                  one tick's moves
//   FDeferredMovementThreadPool::ParallelFor           one round of them
//   This depends on how those two work inside. It stays off unless they are byte for byte the ones it was made for.

#include "Features.h"
#include "GameNames.h"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>
#include <tuple>

namespace
{
    struct EngineArray { void* Data; int Num, Max; };
    struct Square { EngineArray Moves, Moved; bool Used; };
    static_assert(sizeof(Square) == 0x28);

    double g_distance = 5000.0;                    // cm
    int g_round = 0;                               // which of the four, in this Process
    bool g_ours = false;                           // this Process is shared out by crowd
    std::vector<std::vector<int>> g_jobs[4];       // per round. Only the first is used
    int g_updated_offset = -1, g_transform_offset = -1;
    DWORD g_thread = 0;                            // the thread inside Process
    long long g_shared_ticks = 0, g_refused = 0, g_job_count = 0;
    std::string g_refused_why;

    bool Refuse(const char* why) { ++g_refused; g_refused_why = why; return false; }

    // For each creature, the number of one creature that stands for its whole crowd. Seen from above.
    // Only creatures in the same or a touching square of that size are compared, so many players don't make it slow.
    std::vector<int> FindCrowds(const std::vector<FVector>& at, double distance)
    {
        const int count = static_cast<int>(at.size());
        std::vector<int> head(count);
        for (int i = 0; i < count; ++i) head[i] = i;
        const auto find = [&](int i) { while (head[i] != i) i = head[i] = head[head[i]]; return i; };
        struct Place { long long X, Y; int Who; };
        std::vector<Place> places(count);
        for (int i = 0; i < count; ++i) places[i] = { static_cast<long long>(std::floor(at[i].X / distance)), static_cast<long long>(std::floor(at[i].Y / distance)), i };
        const auto before = [](const Place& a, const Place& b) { return std::tie(a.X, a.Y) < std::tie(b.X, b.Y); };
        std::sort(places.begin(), places.end(), before);
        for (int i = 0; i < count; ++i)
        {
            const auto compare = [&](std::size_t j, long long x, long long last_y)
            {
                for (; j < places.size() && places[j].X == x && places[j].Y <= last_y; ++j)
                {
                    const double dx = at[places[i].Who].X - at[places[j].Who].X, dy = at[places[i].Who].Y - at[places[j].Who].Y;
                    if (dx * dx + dy * dy >= distance * distance) continue;
                    const int a = find(places[i].Who), b = find(places[j].Who);
                    if (a != b) head[a] = b;
                }
            };
            compare(i + 1, places[i].X, places[i].Y + 1); // the rest of its own column
            const Place next{ places[i].X + 1, places[i].Y - 1, 0 };
            compare(std::lower_bound(places.begin(), places.end(), next, before) - places.begin(), places[i].X + 1, places[i].Y + 1); // the next column
        }
        for (int i = 0; i < count; ++i) head[i] = find(i);
        return head;
    }

    // Works out the jobs from ARK's own squares. False if something isn't as expected, then this tick goes ARK's way.
    bool PlanJobs(const EngineArray* round, const EngineArray* moves)
    {
        for (auto& jobs : g_jobs) jobs.clear();
        const EngineArray& squares = round[1]; // right after the first round's list
        if (squares.Num < 16 || squares.Num > 625 || !squares.Data) return Refuse("squares");
        const auto* all = static_cast<const Square*>(squares.Data);
        std::vector<int> index;
        for (int i = 0; i < squares.Num; ++i)
        {
            const EngineArray& list = all[i].Moves;
            if (list.Num < 0 || list.Num > moves->Num || (list.Num && !list.Data)) return Refuse("a square's list");
            if (all[i].Moved.Num) return Refuse("a square already moved");
            for (int k = 0; k < list.Num; ++k)
            {
                const int at = static_cast<const int*>(list.Data)[k];
                if (at < 0 || at >= moves->Num) return Refuse("a move's number");
                index.push_back(at);
            }
        }
        int listed = 0;
        for (int r = 0; r < 4; ++r) // the four rounds' lists lie one below the other
        {
            const EngineArray& list = round[-r];
            for (int i = 0; i < list.Num; ++i)
            {
                const auto* square = static_cast<const Square* const*>(list.Data)[i];
                if (square < all || square >= all + squares.Num) return Refuse("a round's list");
                listed += square->Moves.Num;
            }
        }
        if (listed != static_cast<int>(index.size()) || index.empty()) return Refuse("the rounds don't add up");

        const int count = static_cast<int>(index.size());
        std::vector<FVector> at(count);
        for (int i = 0; i < count; ++i)
        {
            const auto* move = reinterpret_cast<const TWeakObjectPtr<UObject>*>(static_cast<const char*>(moves->Data) + index[i] * 16);
            const UObject* mover = const_cast<TWeakObjectPtr<UObject>*>(move)->Get();
            if (!mover) return Refuse("a creature is gone");
            const void* root = ReadAt<const void*>(mover, g_updated_offset);
            if (!root) return Refuse("a creature without a body");
            at[i] = ReadAt<FVector>(root, g_transform_offset + 32);
        }
        const std::vector<int> head = FindCrowds(at, g_distance);
        std::map<int, std::vector<int>> crowds;
        for (int i = 0; i < count; ++i) crowds[head[i]].push_back(index[i]);
        std::vector<std::vector<int>>& jobs = g_jobs[0];
        for (auto& [i, crowd] : crowds) jobs.push_back(std::move(crowd));
        std::sort(jobs.begin(), jobs.end(), [](const std::vector<int>& a, const std::vector<int>& b) { return a.size() > b.size(); });
        // There can't be more jobs than ARK has squares, so the smallest are put together. Each is still run by one thread.
        while (static_cast<int>(jobs.size()) > squares.Num)
        {
            const auto last = std::move(jobs.back());
            jobs.pop_back();
            auto& onto = jobs[squares.Num / 2 + jobs.size() % (squares.Num / 2)];
            onto.insert(onto.end(), last.begin(), last.end());
        }
        g_job_count += static_cast<long long>(jobs.size());
        return true;
    }

    std::uint64_t Fingerprint(const void* function, std::size_t size)
    {
        const auto* bytes = static_cast<const unsigned char*>(function);
        std::uint64_t hash = 0xcbf29ce484222325ull;
        for (std::size_t i = 16; i < size; ++i) hash = (hash ^ bytes[i]) * 0x100000001b3ull; // the first 16 may hold another plugin's hook
        return hash;
    }
}

DECLARE_HOOK(Crowd_Process, void, void*, float);
void Hook_Crowd_Process(void* _this, float delta)
{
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
    // The job is a function, and from 0x10 what it holds: its own table, what all rounds share (the moves), and this round's list of squares
    void* const* held = static_cast<void* const*>(job) + 2;
    if (round_no == 0 && !held[3] && held[1] && held[2])
    {
        try { g_ours = PlanJobs(static_cast<const EngineArray*>(held[2]), *static_cast<EngineArray* const*>(held[1])); }
        catch (...) { g_ours = Refuse("an error"); }
        if (g_ours) ++g_shared_ticks;
        else if (g_refused >= 1000 && g_refused > g_shared_ticks) feature.Fail("ARK's lists didn't look right " + std::to_string(g_refused) + " times, last because of " + g_refused_why);
    }
    if (!g_ours || round_no >= 4) return Crowd_ParallelFor_original(_this, count, job);

    auto& jobs = g_jobs[round_no];
    auto* round = static_cast<EngineArray*>(held[2]);
    const int n = static_cast<int>(jobs.size());
    if (!n) return; // all jobs run in the first round
    // ARK's squares are lent to our jobs for the length of this call
    auto* all = static_cast<Square*>(round[1 + round_no].Data);
    std::vector<Square*> squares;
    std::vector<EngineArray> old;
    try { squares.resize(n); old.resize(n); }
    catch (...) { g_ours = Refuse("too little memory"); return Crowd_ParallelFor_original(_this, count, job); } // only the first round gets here
    for (int i = 0; i < n; ++i)
    {
        squares[i] = all + i;
        old[i] = squares[i]->Moves;
        squares[i]->Moves = { jobs[i].data(), static_cast<int>(jobs[i].size()), static_cast<int>(jobs[i].size()) };
    }
    const EngineArray was = *round;
    *round = { squares.data(), n, n };
    Crowd_ParallelFor_original(_this, n, job);
    *round = was;
    for (int i = 0; i < n; ++i) squares[i]->Moves = old[i];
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
            g_distance = block.Number("DistanceMeters", 50.0, 40.0, 1000.0) * 100.0;
        }
        std::vector<std::string> Names() const override { return { "UMovementComponent.UpdatedComponent", "USceneComponent.ComponentToWorld", "FWeakObjectPtr.Get(bool)" }; }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override
        {
            g_updated_offset = GameNames::FieldOffset("UMovementComponent.UpdatedComponent");
            g_transform_offset = GameNames::FieldOffset("USceneComponent.ComponentToWorld");
            const auto* process = static_cast<const char*>(GetAddress(g_hooks[0].Function));
            const auto* parallel_for = static_cast<const char*>(GetAddress(g_hooks[1].Function));
            if (!process || !parallel_for || g_updated_offset <= 0 || g_transform_offset <= 0) return "something it needs wasn't found";
            // Made for ARK build 27643206. After an update that changes these, someone has to look at them again.
            // The third is what each job runs. It has no name, but in this build it is this far before Process, which the first check makes sure of.
            if (Fingerprint(process, 0xc47) != 0xaa75acc4ceed1dfbull || Fingerprint(parallel_for, 0x330) != 0xe04e3b7212aca6cbull ||
                Fingerprint(process - 0xe30, 0x277) != 0xbf2a5db17f317c33ull)
                return "ARK's own code for this has changed, so this needs an update too";
            return "";
        }
        void SetOn(bool on) override
        {
            On = on;
            g_shared_ticks = g_refused = g_job_count = 0;
        }
        std::string SetValue(double metres) override
        {
            if (metres < 40.0 || metres > 1000.0) return "Say 40 to 1000 meters. ";
            g_distance = metres * 100.0;
            WhyOff.clear();
            SetOn(true);
            return "";
        }
        std::string Details() const override
        {
            char line[300];
            std::snprintf(line, sizeof(line), "Crowds %.0f m apart, %lld ticks, %.1f jobs per tick%s", g_distance / 100.0, g_shared_ticks,
                          g_shared_ticks ? 1.0 * g_job_count / g_shared_ticks : 0.0, g_refused ? (", ARK's way " + std::to_string(g_refused) + " times because of " + g_refused_why).c_str() : "");
            return line;
        }
    } g_feature;
}

Feature& CrowdSharingFeature() { return g_feature; }
