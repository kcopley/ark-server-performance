// Start-up. Reads config.json, starts each feature that is on in it, and tells them when a tick begins and ends.
#include "Commands.h"
#include "Features.h"

const std::vector<Feature*>& AllFeatures()
{
    static const std::vector<Feature*> all = {
        &SortingFeature(), &CrowdSharingFeature(), &SpreadDeletingFeature(), &SpreadSearchFeature(), &WakingCreaturesFeature(),
        &MapPieceRemovalFeature(), &BackgroundLoadingFeature(), &PhysicsBodiesFeature(), &SpawnZonesFeature(), &BeeHivesFeature(), &WideSearchesFeature(),
        &PlayersCheckedFeature(), &SkipIdleUpdatesFeature(),
    };
    return all;
}

namespace
{
    // One feature going wrong doesn't stop the others or the tick. Only its first error is logged, or there'd be one every tick.
    template <typename Work> void Guard(Feature& feature, Work work)
    {
        const auto tell = [&feature](const char* error)
        {
            if (std::exchange(feature.Threw, true)) return;
            try { Log::GetLog()->error("{} had an error at a tick: {}. Later ones aren't logged", feature.Name, error); }
            catch (...) {}
        };
        try { work(); }
        catch (const std::exception& caught) { tell(caught.what()); }
        catch (...) { tell("unknown error"); }
    }
}

DECLARE_HOOK(Perf_EngineTick, void, UGameEngine*, float, bool);
void Hook_Perf_EngineTick(UGameEngine* _this, float delta, bool idle)
{
    SetGameThread(); // OnGameThread() is false for every hook until the first tick gets here
    if (UWorld* world = AsaApi::GetApiUtils().GetWorld())
        for (Feature* feature : AllFeatures())
            if (feature->Ready) Guard(*feature, [&] { feature->BeginTick(world); });
    const auto start = Clock::now();
    Perf_EngineTick_original(_this, delta, idle);
    const double ms = MsSince(start);
    for (Feature* feature : AllFeatures())
        if (feature->Ready) Guard(*feature, [&] { feature->EndTick(ms); });
}

namespace
{
    Hook g_tick_hook = HOOK("UGameEngine.Tick(float,bool)", Perf_EngineTick);
    bool g_loaded = false;

    void CheckNames()
    {
        GameNames::List list = NamesForCommands();
        list.Names.push_back(g_tick_hook.Function);
        for (Feature* feature : AllFeatures()) list.Add(feature->AllNames());
        GameNames::Check(list);
    }

    // Nothing works without the tick hook. The features only change things once it has run.
    bool InstallTickHook()
    {
        try { return !GameNames::IsMissing(g_tick_hook.Function) && InstallHook(g_tick_hook); }
        catch (const std::exception&) { return false; }
    }

    void StopAll()
    {
        RemoveCommands();
        for (Feature* feature : AllFeatures()) feature->Stop();
        RemoveHook(g_tick_hook);
    }

    // So the ones that are off by default are easy to find
    void LogFeatures()
    {
        for (const Feature* feature : AllFeatures())
        {
            if (feature->Wanted || feature->OnByDefault) Log::GetLog()->info("{}: {}", feature->Name, feature->State());
            else Log::GetLog()->info("{}: {}. To turn it on, set \"Enabled\" to true under \"{}\" in config.json and restart", feature->Name, feature->State(), feature->Name);
        }
    }
}

extern "C" __declspec(dllexport) void Plugin_Init()
{
    Log::Get().Init(PROJECT_NAME);
    Config config;
    config.Load();
    std::vector<std::string> names;
    for (Feature* feature : AllFeatures())
    {
        feature->Configure(config);
        names.push_back(feature->Name);
    }
    config.WarnAboutUnknown(names);
    CheckNames();
    if (GameNames::Unreadable()) return;
    if (!InstallTickHook())
    {
        Log::GetLog()->error("Everything is off: could not hook {}, probably an ARK update", g_tick_hook.Function);
        return;
    }
    std::string error;
    try
    {
        for (Feature* feature : AllFeatures()) feature->Start();
        AddCommands();
        g_loaded = true;
        LogFeatures();
        return;
    }
    catch (const std::exception& caught) { error = caught.what(); }
    catch (...) { error = "unknown error"; }
    // Nothing stays half started. This function can't throw, because AsaApi calls it as a C function
    g_loaded = false;
    StopAll();
    Log::GetLog()->error("Everything is off, starting failed: {}", error);
}

extern "C" __declspec(dllexport) void Plugin_Unload()
{
    if (std::exchange(g_loaded, false)) StopAll();
}
