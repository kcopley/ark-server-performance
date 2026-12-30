// Start-up. Reads config.json, starts each feature that is on in it, and tells them when a tick begins and ends.
#include "Commands.h"
#include "Features.h"
#include "GameNames.h"

const std::vector<Feature*>& AllFeatures()
{
    static const std::vector<Feature*> all = {
        &SortingFeature(), &CrowdSharingFeature(), &SpreadDeletingFeature(), &SpreadSearchFeature(), &WakingCreaturesFeature(),
        &MapPieceRemovalFeature(), &BackgroundLoadingFeature(), &SpawnZonesFeature(), &BeeHivesFeature(), &WideSearchesFeature(),
        &PlayersCheckedFeature(), &SkipIdleUpdatesFeature(),
    };
    return all;
}

DECLARE_HOOK(Perf_EngineTick, void, UGameEngine*, float, bool);
void Hook_Perf_EngineTick(UGameEngine* _this, float delta, bool idle)
{
    SetGameThread();
    if (UWorld* world = AsaApi::GetApiUtils().GetWorld())
        for (Feature* feature : AllFeatures())
            if (feature->Ready)
                try { feature->BeginTick(world); } catch (...) {}
    const auto start = Clock::now();
    Perf_EngineTick_original(_this, delta, idle);
    const double ms = MsSince(start);
    for (Feature* feature : AllFeatures())
        if (feature->Ready)
            try { feature->EndTick(ms); } catch (...) {}
}

namespace
{
    Hook g_tick_hook = HOOK("UGameEngine.Tick(float,bool)", Perf_EngineTick);
    bool g_loaded = false;

    void CheckNames()
    {
        std::vector<std::string> names = { g_tick_hook.Function, "RCONClientConnection.SendMessage(int,int,FString&)", "FString.FString(char*)" };
        for (Feature* feature : AllFeatures())
            for (std::string& name : feature->AllNames()) names.push_back(std::move(name));
        GameNames::Check(names);
    }

    // Nothing works without the tick hook. The features only change things once it has run.
    bool InstallTickHook()
    {
        try { return !GameNames::IsMissing(g_tick_hook.Function) && InstallHook(g_tick_hook); }
        catch (const std::exception&) { return false; }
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
    std::vector<std::string> known;
    for (Feature* feature : AllFeatures())
    {
        feature->Configure(config);
        known.push_back(feature->Name);
    }
    config.WarnAboutUnknown(known);
    CheckNames();
    if (!InstallTickHook())
    {
        Log::GetLog()->error("Everything is off: could not hook {}, probably an ARK update", g_tick_hook.Function);
        return;
    }
    for (Feature* feature : AllFeatures()) feature->Start();
    AddCommands();
    g_loaded = true;
    LogFeatures();
}

extern "C" __declspec(dllexport) void Plugin_Unload()
{
    if (!std::exchange(g_loaded, false)) return;
    RemoveCommands();
    for (Feature* feature : AllFeatures()) feature->Stop();
    RemoveHook(g_tick_hook);
}
