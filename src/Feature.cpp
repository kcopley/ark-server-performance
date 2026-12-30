#include "Feature.h"

#include <atomic>

namespace
{
    std::atomic<DWORD> g_game_thread = 0; // other threads ask too

    // The other plugin's name, or empty if the claim is ours now.
    std::string TakeClaim(const char* claim)
    {
        char owner[128] = "";
        if (GetEnvironmentVariableA(claim, owner, sizeof(owner)) != 0 && std::string(owner) != PROJECT_NAME) return owner;
        SetEnvironmentVariableA(claim, PROJECT_NAME);
        return "";
    }
}

bool InstallHook(Hook& hook)
{
    if (!hook.Installed) hook.Installed = AsaApi::GetHooks().SetHook(hook.Function, hook.Detour, hook.Original);
    return hook.Installed;
}

void RemoveHook(Hook& hook)
{
    if (std::exchange(hook.Installed, false)) AsaApi::GetHooks().DisableHook(hook.Function, hook.Detour);
}

double MsSince(Clock::time_point start) { return std::chrono::duration<double, std::milli>(Clock::now() - start).count(); }

bool OnGameThread() { return GetCurrentThreadId() == g_game_thread; }
void SetGameThread() { g_game_thread = GetCurrentThreadId(); }

std::string ClassName(const UObject* object) { return const_cast<UObject*>(object)->ClassPrivateField()->NamePrivateField().ToString().ToString(); }

void ConsoleCommand(const std::string& command)
{
    const FString line(command.c_str());
    UKismetSystemLibrary::ExecuteConsoleCommand(AsaApi::GetApiUtils().GetWorld(), &line, nullptr);
}

std::string UseANumber(const Limits& limits, const char* unit)
{
    char line[80];
    std::snprintf(line, sizeof(line), "Use a number from %g to %g (%s). ", limits.Least, limits.Most, unit);
    return line;
}

void Feature::Configure(const Config& config)
{
    const ConfigBlock block = config.Block(Name);
    Wanted = !config.Broken() && block.YesNo("Enabled", OnByDefault);
    ReadConfig(block);
    block.WarnAboutUnknown();
    if (!Wanted) WhyOff = config.Broken() ? "config.json couldn't be read" : "not enabled in config.json";
}

GameNames::List Feature::AllNames()
{
    GameNames::List list = Needs();
    for (const Hook& hook : Hooks()) list.Names.push_back(hook.Function);
    return list;
}

void Feature::Start()
{
    if (!Wanted) return;
    WhyOff.clear();
    bool claimed = false;
    std::vector<Hook*> installed; // another feature may have put in some of the same ones already
    try
    {
        const GameNames::List names = AllNames();
        if (const std::string missing = GameNames::FirstMissing(names); !missing.empty()) WhyOff = missing + " not found, probably an ARK update";
        else if (const std::string other = TakeClaim(Claim); !other.empty()) WhyOff = other + " is already doing this";
        else
        {
            claimed = true;
            GameNames::LookUp(names);
            WhyOff = Prepare();
            for (Hook& hook : Hooks())
            {
                if (!WhyOff.empty()) break;
                if (hook.Installed) continue;
                if (InstallHook(hook)) installed.push_back(&hook);
                else WhyOff = std::string("could not hook ") + hook.Function;
            }
        }
    }
    catch (const std::exception& error) { WhyOff = error.what(); }
    if (!WhyOff.empty())
    {
        for (Hook* hook : installed) RemoveHook(*hook);
        if (claimed) SetEnvironmentVariableA(Claim, nullptr);
        Log::GetLog()->error("{} is off: {}", Name, WhyOff);
        return;
    }
    Ready = true;
    SetOn(true);
}

void Feature::Stop()
{
    if (!Ready) return;
    SetOn(false);
    // Some features only put ARK's settings back at the start of a tick, and there won't be another one
    if (OnGameThread())
        try { if (UWorld* world = AsaApi::GetApiUtils().GetWorld()) BeginTick(world); } catch (...) {}
    Ready = false;
    for (Hook& hook : Hooks()) RemoveHook(hook);
    SetEnvironmentVariableA(Claim, nullptr);
}

void Feature::Fail(const std::string& why)
{
    SetOn(false);
    WhyOff = why;
    Log::GetLog()->error("{} turned itself off: {}", Name, why);
}

std::string Feature::State() const { return On ? "on" : WhyOff.empty() ? "off" : "off (" + WhyOff + ")"; }
