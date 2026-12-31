// arkperf                    every feature and whether it's on
// arkperf <feature>          more about one
// arkperf <feature> on|off   until the next restart
// arkperf <feature> <number> its main number, until the next restart
#include "Commands.h"
#include "Features.h"

#include <algorithm>
#include <cctype>
#include <sstream>

namespace
{
    constexpr const char* kCommand = "arkperf";
    bool g_added = false;

    std::string Describe(const Feature& feature)
    {
        const std::string details = feature.Ready ? feature.Details() : "";
        return std::string(feature.Name) + ": " + feature.State() + (details.empty() ? "" : ". " + details) + "\n";
    }

    // Returns what's wrong, or empty
    std::string Change(Feature& feature, const std::string& value)
    {
        if (!feature.Ready) return ""; // the state says why
        std::string wrong;
        std::istringstream text(value);
        double number = 0.0;
        if (value == "on" || value == "off") feature.SetOn(value == "on");
        else if (text >> number && text.eof()) wrong = feature.SetValue(number);
        else wrong = feature.SetText(value);
        if (wrong.empty()) feature.WhyOff.clear();
        return wrong;
    }

    std::string Reply(const std::string& command, const std::string& value)
    {
        std::string list;
        for (Feature* feature : AllFeatures())
        {
            if (command == feature->Command)
            {
                const std::string wrong = value.empty() ? "" : Change(*feature, value);
                if (!value.empty()) Log::GetLog()->info("{} {} {}: {}", kCommand, command, value, wrong.empty() ? "now " + feature->State() : wrong); // to see afterwards what was on
                return wrong + Describe(*feature);
            }
            list += std::string(feature->Name) + " (" + feature->Command + "): " + feature->State() + "\n";
        }
        return command.empty() ? list : "No such feature. Usage: arkperf [feature] [on | off | number], and arkperf for the list.\n";
    }

    void OnRcon(RCONClientConnection* connection, RCONPacket* packet, UWorld*)
    {
        std::string text = packet->Body.ToString();
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::istringstream words(text);
        std::string command, feature, value;
        words >> command >> feature >> value;
        FString answer(Reply(feature, value).c_str());
        connection->SendMessageW(packet->Id, 0, &answer); // it's called SendMessage, but a Windows header renames it
    }
}

GameNames::List NamesForCommands()
{
    GameNames::List list{ { "RCONClientConnection.SendMessage(int,int,FString&)" } };
    list.Add({ kNamesForText });
    return list;
}

void AddCommands()
{
    if (const std::string missing = GameNames::FirstMissing(NamesForCommands()); !missing.empty())
    {
        Log::GetLog()->warn("The {} command is off, {} wasn't found", kCommand, missing);
        return;
    }
    GameNames::LookUp(NamesForCommands());
    AsaApi::GetCommands().AddRconCommand(kCommand, &OnRcon);
    g_added = true;
}

void RemoveCommands()
{
    if (std::exchange(g_added, false)) AsaApi::GetCommands().RemoveRconCommand(kCommand);
}
