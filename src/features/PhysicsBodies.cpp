// Physics bodies: delete removed ones 500 at a time.
//
// What ARK does
//   When something with collision is removed, its physics body goes on a list. Once more than 60 seconds have passed
//   since the last time, the next removal deletes the whole list at once. After a lot of map has unloaded that can be
//   500,000 bodies and 300 ms.
//
// What this changes
//   Once 500 bodies are on the list, the next removal empties it. ARK's own code still does the deleting. It keeps the
//   time of the last one in a static value, and setting that to 0 makes it empty the list at this removal.
//   With 40 or more active bodies, ARK also starts a task on another core when it empties the list, and there's no sign
//   that it waits for it. Doing that often could crash, so then the list is left to ARK's own 60 seconds. There were none
//   in any test. While physics simulation is allowed (-ForceAllowPhysicsSimulation, or an admin switching it on), ARK
//   doesn't empty the list inside the removal but later, so then it's left to ARK too.
//
// Side effects
//   Bodies are deleted sooner after they are removed. If something still uses one by then, a crash is more likely.
//
// ARK functions hooked
//   FChaosEngineInterface::ReleaseActor    removes one body

#include "Features.h"

#include <algorithm>
#include <initializer_list>
#include <utility>

namespace
{
    // In ARK build 27643206
    constexpr int kSolver = 0x38;             // in FChaosScene
    constexpr int kWaiting = 0x1750;          // in the solver: how many bodies are on the list
    constexpr int kEmptyList = 0x68 / 8;      // in the solver's virtual functions: empties the list if it's time
    constexpr int kEvolution = 0xb68, kParticles = 0x2c8, kActive = 0x698; // from the solver to how many bodies are active
    constexpr int kTaskFrom = 40;             // ARK's own number, p.Chaos.GlobalSmallBatchSize
    constexpr int kTask = 0x470, kTaskDone = 0xb8; // in the evolution: ARK's last task for the list. In the task: whether it's done
    constexpr double kArksSeconds = 60.0;
    constexpr const char* kSimulation = "Global.GPrimal_IsPhysicsSimulationAllowed";

    constexpr Limits kFromLimits{ 100, 100000 };
    double g_from_config = 500;
    int g_from = 500;

    double* g_last_time = nullptr;       // ARK's own
    const bool* g_simulation = nullptr;  // ARK's own, and it can change while the server runs
    bool g_inside = false;         // a removal can lead to another one
    long long g_times = 0, g_left = 0;
    int g_most = 0;
    double g_longest_ms = 0.0;

    // Finds ARK's value in the machine code that uses it. Null if the code isn't what it should be
    double* FindLastTime(const void* solver)
    {
        const unsigned char* code = ReadAt<const unsigned char* const*>(solver, 0)[kEmptyList];
        const auto has = [code](int at, std::initializer_list<unsigned char> bytes) { return std::equal(bytes.begin(), bytes.end(), code + at); };
        if (!has(0x17, { 0xf2, 0x0f, 0x5c, 0x05 }) || !has(0x1f, { 0x66, 0x0f, 0x2f, 0x05 }) || !has(0x37, { 0x48, 0x89, 0x15 })) return nullptr;
        // An instruction's last 4 bytes say how far what it uses is from its end
        const auto target = [code](int end) { return code + end + ReadAt<int>(code, end - 4); };
        const unsigned char* last_time = target(0x1f); // subtracted from the time now
        if (last_time != target(0x3e) || ReadAt<double>(target(0x27), 0) != kArksSeconds) return nullptr;
        return reinterpret_cast<double*>(const_cast<unsigned char*>(last_time));
    }

    int ActiveBodies(const void* solver) { return ReadAt<int>(ReadAt<const void*>(ReadAt<const void*>(solver, kEvolution), kParticles), kActive); }

    // With many active bodies ARK gives part of this work to another thread and doesn't wait for it. Bodies can have become
    // fewer since then, so the task has to be looked at too. ARK keeps it until the next one, so it can be read safely
    bool TaskIsRunning(const void* solver)
    {
        const void* task = ReadAt<const void*>(ReadAt<const void*>(solver, kEvolution), kTask);
        return task && !ReadAt<volatile unsigned char>(task, kTaskDone);
    }

    // Whether to empty the list at this removal
    bool IsTime(const void* solver)
    {
        if (ReadAt<int>(solver, kWaiting) < g_from) return false;
        if (*g_simulation || ActiveBodies(solver) >= kTaskFrom || TaskIsRunning(solver)) { ++g_left; return false; }
        if (!g_last_time) g_last_time = FindLastTime(solver);
        if (g_last_time) return true;
        try { PhysicsBodiesFeature().Fail("ARK's code for deleting bodies looks different"); }
        catch (...) {} // an exception that leaves a hook ends the server
        return false;
    }
}

DECLARE_HOOK(Bodies_Release, void, void*, void*, bool);
void Hook_Bodies_Release(void* body, void* scene, bool defer)
{
    const void* solver = PhysicsBodiesFeature().On && !g_inside && scene && OnGameThread() ? ReadAt<const void*>(scene, kSolver) : nullptr;
    if (!solver || !IsTime(solver)) { Bodies_Release_original(body, scene, defer); return; }

    const int waiting = ReadAt<int>(solver, kWaiting);
    const auto start = Clock::now();
    const double last_time = std::exchange(*g_last_time, 0.0);
    g_inside = true;
    Bodies_Release_original(body, scene, defer);
    g_inside = false;
    if (*g_last_time == 0.0) *g_last_time = last_time; // ARK didn't get to its list this time
    if (ReadAt<int>(solver, kWaiting) >= waiting) return;
    g_longest_ms = (std::max)(g_longest_ms, MsSince(start));
    g_most = (std::max)(g_most, waiting);
    ++g_times;
}

namespace
{
    Hook g_hooks[] = { HOOK("FChaosEngineInterface.ReleaseActor(Chaos::FSingleParticlePhysicsProxy*&,FChaosScene*,bool)", Bodies_Release) };

    class PhysicsBodies : public Feature
    {
    public:
        PhysicsBodies() : Feature("PhysicsBodies", "bodies", "ARK_PHYSICS_BODIES_PLUGIN", true) {}

        std::span<Hook> Hooks() override { return g_hooks; }
        void ReadConfig(const ConfigBlock& block) override { g_from_config = block.Number("FromBodies", 500, kFromLimits); }
        GameNames::List Needs() const override { return { { kSimulation } }; }
        std::string Prepare() override
        {
            g_simulation = static_cast<const bool*>(GetDataAddress(kSimulation));
            return g_simulation ? GameNames::WhyNotTested() : "ARK's setting for physics simulation wasn't found";
        }
        void SetOn(bool on) override
        {
            g_from = static_cast<int>(g_from_config);
            Feature::SetOn(on);
        }
        std::string SetValue(double value) override
        {
            if (!kFromLimits.Allow(value)) return UseANumber(kFromLimits, "bodies");
            SetOn(true);
            g_from = static_cast<int>(value);
            return "";
        }
        void ResetCounters() override { g_times = g_left = 0; g_most = 0; g_longest_ms = 0.0; }
        std::string Details() const override
        {
            char line[300];
            std::snprintf(line, sizeof(line), "Emptied the list %lld times from %d bodies on. The most on it was %d, and the longest took %.1f ms. Left it to ARK at %lld removals",
                          g_times, g_from, g_most, g_longest_ms, g_left);
            return line;
        }
    } g_feature;
}

Feature& PhysicsBodiesFeature() { return g_feature; }
