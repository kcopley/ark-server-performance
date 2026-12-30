// What every feature has in common: a block in config.json, names it needs from ARK, hooks, and an on/off state.
//
// A hook replaces one of ARK's functions with ours (Hook_X), which can call the original (X_original).
#pragma once

#include "API/ARK/Ark.h"
#include "Config.h"

#include <chrono>
#include <span>
#include <string>
#include <vector>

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

// ARK's game thread, the one that runs the ticks. Nothing is changed on any other.
bool OnGameThread();
void SetGameThread();

// Reads a value inside one of ARK's objects.
template <typename T> T ReadAt(const void* base, int offset) { return *reinterpret_cast<const T*>(static_cast<const char*>(base) + offset); }
std::string ClassName(const UObject* object);
void ConsoleCommand(const std::string& command); // needs kConsoleNames
inline const std::vector<std::string> kConsoleNames = { "UKismetSystemLibrary.ExecuteConsoleCommand(UObject*,FString&,APlayerController*)", "FString.FString(char*)" };
inline const std::vector<std::string> kClassNameNames = { "UObjectBase.ClassPrivate", "UObjectBase.NamePrivate", "FName.ToString(FString&)" };

class Feature
{
public:
    // name: its block in config.json. command: its word in the RCON command.
    // claim: an environment variable that holds the name of the plugin doing this, so two plugins never do it at once.
    Feature(const char* name, const char* command, const char* claim, bool on_by_default)
        : Name(name), Command(command), Claim(claim), OnByDefault(on_by_default) {}
    virtual ~Feature() = default;
    Feature(const Feature&) = delete;
    Feature& operator=(const Feature&) = delete;

    void Configure(const Config& config);
    void Start();                          // names, claim, Prepare, hooks, then on. Logs why if it stays off
    void Stop();
    void Fail(const std::string& why);     // turns itself off while running
    std::vector<std::string> AllNames();   // Names and what the hooks replace
    std::string State() const;             // "on", or "off" with the reason

    virtual std::string SetValue(double) { return "This one only has on and off. "; } // returns what's wrong, or empty
    virtual std::string Details() const { return ""; }
    virtual void SetOn(bool on) { On = on; }
    virtual void BeginTick(UWorld*) {}
    virtual void EndTick(double /*ms*/) {}

    const char* const Name;
    const char* const Command;
    const char* const Claim;
    const bool OnByDefault;
    bool Wanted = false; // in config.json
    bool Ready = false;  // everything it needs is there and hooked
    bool On = false;
    std::string WhyOff;

protected:
    virtual void ReadConfig(const ConfigBlock&) {}
    virtual std::vector<std::string> Names() const { return {}; }
    virtual std::span<Hook> Hooks() { return {}; }
    virtual std::string Prepare() { return ""; } // finds offsets and values. Returns why it can't run, or empty
};
