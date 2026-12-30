// arkperf                    every feature and whether it's on
// arkperf <feature>          more about one
// arkperf <feature> on|off   until the next restart
// arkperf <feature> <number> its main number, until the next restart
#include "Commands.h"
#include "Features.h"
#include "GameNames.h"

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

    std::string Change(Feature& feature, const std::string& value)
    {
        if (!feature.Ready) return "";
        std::string wrong;
        if (value == "on" || value == "off")
        {
            feature.WhyOff.clear();
            feature.SetOn(value == "on");
        }
        else
        {
            std::istringstream text(value);
            double number = 0.0;
            wrong = text >> number && text.eof() ? feature.SetValue(number) : "Say on, off or a number. ";
        }
        return wrong;
    }

    std::string Reply(const std::string& feature_name, const std::string& value)
    {
        std::string out;
        for (Feature* feature : AllFeatures())
        {
            if (feature_name.empty()) out += std::string(feature->Name) + " (" + feature->Command + "): " + feature->State() + "\n";
            else if (feature_name == feature->Command) return (value.empty() ? "" : Change(*feature, value)) + Describe(*feature);
        }
        if (!feature_name.empty()) out = "No such feature. Usage: arkperf [feature] [on | off | number], and arkperf for the list.\n";
        return out;
    }

    void OnRcon(RCONClientConnection* connection, RCONPacket* packet, UWorld*)
    {
        std::string text = packet->Body.ToString();
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        std::istringstream words(text);
        std::string command, feature, value;
        words >> command >> feature >> value;
        FString answer(Reply(feature, value).c_str());
        connection->SendMessageW(packet->Id, 0, &answer);
    }
}

void AddCommands()
{
    // SendMessageW uses this one
    if (!GameNames::FirstMissing({ "RCONClientConnection.SendMessage(int,int,FString&)", "FString.FString(char*)" }).empty())
    {
        Log::GetLog()->warn("The {} command is off, ARK's function for the answer wasn't found", kCommand);
        return;
    }
    AsaApi::GetCommands().AddRconCommand(kCommand, &OnRcon);
    g_added = true;
}

void RemoveCommands()
{
    if (std::exchange(g_added, false)) AsaApi::GetCommands().RemoveRconCommand(kCommand);
}
