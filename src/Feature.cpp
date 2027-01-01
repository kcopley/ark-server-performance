#include "Feature.h"

#include <atomic>
#include <string_view>

namespace
{
    std::atomic<DWORD> g_game_thread = 0; // other threads ask too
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

bool Feature::TakeClaim(std::string& other)
{
    // A server started from the last one's process (a restart script, for example) inherits its environment variables. So the
    // process is in there too. Without one it's from an older version, and then it counts
    constexpr std::string_view between = " in process ";
    const std::string process = std::to_string(GetCurrentProcessId());
    char text[128] = "";
    if (GetEnvironmentVariableA(Claim, text, sizeof(text)) != 0)
    {
        const std::string owner = text;
        const std::size_t at = owner.find(between);
        const bool inherited = at != std::string::npos && owner.substr(at + between.size()) != process;
        if (!inherited && owner.substr(0, at) != PROJECT_NAME)
        {
            other = owner.substr(0, at);
            return false;
        }
    }
    m_claimed = SetEnvironmentVariableA(Claim, (PROJECT_NAME + std::string(between) + process).c_str()) != 0;
    return true;
}

void Feature::DropClaim()
{
    if (std::exchange(m_claimed, false)) SetEnvironmentVariableA(Claim, nullptr);
}

void Feature::Start()
{
    if (!Wanted) return;
    WhyOff.clear();
    std::vector<Hook*> installed; // another feature may have put in some of the same ones already
    try
    {
        const GameNames::List names = AllNames();
        if (const std::string missing = GameNames::FirstMissing(names); !missing.empty()) WhyOff = missing + " isn't in the names AsaApi downloaded. An ARK update may have removed it, or the names come from another source than AsaApi's own";
        else if (std::string other; !TakeClaim(other)) WhyOff = other + " is already doing this";
        else
        {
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
        DropClaim();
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
    DropClaim();
}

void Feature::Fail(const std::string& why)
{
    SetOn(false);
    try
    {
        WhyOff = why;
        Log::GetLog()->error("{} turned itself off: {}", Name, why);
    }
    catch (...) {} // out of memory. It's off, and that's what counts
}

std::string Feature::State() const { return On ? "on" : WhyOff.empty() ? "off" : "off (" + WhyOff + ")"; }
