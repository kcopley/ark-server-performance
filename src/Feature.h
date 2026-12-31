// What every feature has in common: a block in config.json, names it needs from ARK, hooks, and an on/off state.
//
// Every file in src/features is built the same way, from top to bottom:
//   1. A comment: what ARK does, what this changes, side effects, and the ARK functions it hooks.
//   2. Its values and helper functions, in "namespace { }", which means only this file can see them. Values start with g_,
//      constants with k.
//   3. Its hooks. A hook makes ARK call our function instead of its own.
//          DECLARE_HOOK(Zones_Count, int, void*);    the name, what it returns, and what it's given ("this" comes first)
//          int Hook_Zones_Count(void* zone) { ... }  our function
//          Zones_Count_original(zone)                calls ARK's own. DECLARE_HOOK makes this one
//   4. A class with Feature as its base class: which settings it reads, which names it needs, and what on and off do.
//      There is one of each, g_feature.
//   5. A function that gives it to the other files, for example SortingFeature().
#pragma once

#include "API/ARK/Ark.h"
#include "Config.h"
#include "GameNames.h"

#include <chrono>
#include <span>
#include <string>
#include <vector>

// One line of a feature's list of hooks: ARK's function, ours, and where the address of the original goes.
struct Hook
{
    const char* Function;
    LPVOID Detour;
    LPVOID* Original;
    bool Installed = false;
};
#define HOOK(function, name) { function, reinterpret_cast<LPVOID>(&Hook_##name), reinterpret_cast<LPVOID*>(&name##_original) }

bool InstallHook(Hook& hook);
void RemoveHook(Hook& hook);

using Clock = std::chrono::steady_clock;
double MsSince(Clock::time_point start);

// Whether this is ARK's game thread, the one that runs the ticks. Nothing is changed on any other.
// Always false until the first tick, so the hooks do nothing while the server is still loading.
bool OnGameThread();
void SetGameThread();

// Reads a value inside one of ARK's objects.
template <typename T> T ReadAt(const void* base, int offset) { return *reinterpret_cast<const T*>(static_cast<const char*>(base) + offset); }
std::string ClassName(const UObject* object);
void ConsoleCommand(const std::string& command);

// Names that AsaApi's own helpers look up. A feature that uses one of these has to list them too.
inline const std::vector<std::string> kNamesForText = {
    "FString.FString(char*)", "FMemory.Malloc(unsigned__int64,unsignedint)", "FMemory.Realloc(void*,unsigned__int64,unsignedint)", "FMemory.Free(void*)",
};
inline const std::vector<std::string> kNamesForConsoleCommand = { "UKismetSystemLibrary.ExecuteConsoleCommand(UObject*,FString&,APlayerController*)" };
inline const std::vector<std::string> kNamesForClassName = { "UObjectBase.ClassPrivate", "UObjectBase.NamePrivate", "FName.ToString(FString&)" };

class Feature
{
public:
    // name: its block in config.json. command: its word in the RCON command.
    // claim: an environment variable that holds the name of the plugin doing this, so two plugins never do it at once.
    Feature(const char* name, const char* command, const char* claim, bool on_by_default)
        : Name(name), Command(command), Claim(claim), OnByDefault(on_by_default) {}
    virtual ~Feature() { DropClaim(); } // also runs when the dll goes without Plugin_Unload, after a failed start
    Feature(const Feature&) = delete;
    Feature& operator=(const Feature&) = delete;

    void Configure(const Config& config);
    void Start();                      // names, claim, Prepare, hooks, then on. Logs why if it stays off
    void Stop();
    void Fail(const std::string& why); // turns itself off while running
    GameNames::List AllNames();        // everything it needs, with what the hooks replace
    std::string State() const;         // "on", or "off" with the reason

    // For the RCON command. SetValue sets the main number and SetText is for anything else. Both turn the feature on
    // and return what's wrong, or empty.
    virtual std::string SetValue(double) { return "This feature can only be turned on or off. "; }
    virtual std::string SetText(const std::string&) { return "Use on, off or a number. "; }
    virtual std::string Details() const { return ""; }

    // Turning a feature on also goes back to the numbers in config.json and starts counting again.
    virtual void SetOn(bool on) { On = on; ResetCounters(); }

    // Around every tick, also while the feature is off, so it can finish or put something back.
    virtual void BeginTick(UWorld*) {}
    virtual void EndTick(double /*ms*/) {}

    const char* const Name;
    const char* const Command;
    const char* const Claim;
    const bool OnByDefault;
    bool Wanted = false; // in config.json
    bool Ready = false;  // everything it needs is there and hooked
    bool On = false;
    bool Threw = false;  // an exception in BeginTick or EndTick has been logged
    std::string WhyOff;

private:
    bool TakeClaim(std::string& other); // false if another plugin has it, and which
    void DropClaim();
    bool m_claimed = false;

protected:
    virtual void ReadConfig(const ConfigBlock&) {}
    virtual GameNames::List Needs() const { return {}; } // apart from the hooked functions
    virtual std::span<Hook> Hooks() { return {}; }
    virtual std::string Prepare() { return ""; } // finds offsets and values. Returns why it can't run, or empty
    virtual void ResetCounters() {}              // for Details
};

// "Use a number from 5 to 100 (ms). "
std::string UseANumber(const Limits& limits, const char* unit);
