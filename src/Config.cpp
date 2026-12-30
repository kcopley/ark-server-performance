#include "Config.h"

#include "API/ARK/Ark.h"

#include <algorithm>
#include <fstream>

const nlohmann::json* ConfigBlock::Find(const char* setting) const
{
    const auto found = m_json.find(setting);
    return found == m_json.end() ? nullptr : &*found;
}

double ConfigBlock::Number(const char* setting, double normal, double least, double most) const
{
    const nlohmann::json* value = Find(setting);
    if (!value) return normal;
    if (!value->is_number())
    {
        Log::GetLog()->error("config.json: {} in {} must be a number, using {}", setting, m_name, normal);
        return normal;
    }
    const double asked = value->get<double>(), used = std::clamp(asked, least, most);
    if (used != asked) Log::GetLog()->warn("config.json: {} in {} is out of range, using {} ({} to {})", setting, m_name, used, least, most);
    return used;
}

bool ConfigBlock::YesNo(const char* setting, bool normal) const
{
    const nlohmann::json* value = Find(setting);
    if (!value) return normal;
    if (value->is_boolean()) return value->get<bool>();
    Log::GetLog()->error("config.json: {} in {} must be true or false, using false", setting, m_name);
    return false;
}

void Config::Load()
{
    std::ifstream file(AsaApi::Tools::GetCurrentDir() + "/ArkApi/Plugins/" + PROJECT_NAME + "/config.json");
    if (!file.is_open())
    {
        Log::GetLog()->warn("config.json not found, using the defaults");
        return;
    }
    try
    {
        nlohmann::json json;
        file >> json;
        if (!json.is_object()) throw std::runtime_error("it isn't a JSON object");
        m_json = std::move(json);
    }
    catch (const std::exception& error)
    {
        // Someone may have turned a feature off in there because of a problem, so the defaults aren't safe to use
        m_broken = true;
        Log::GetLog()->error("Could not read config.json, everything stays off: {}", error.what());
    }
}

ConfigBlock Config::Block(const std::string& name) const
{
    const auto found = m_json.find(name);
    if (found == m_json.end()) return { name, nlohmann::json::object() };
    if (found->is_object()) return { name, *found };
    Log::GetLog()->error("config.json: {} must be a block in curly brackets, so it stays off", name);
    return { name, nlohmann::json{ { "Enabled", false } } };
}

void Config::WarnAboutUnknown(const std::vector<std::string>& known) const
{
    for (const auto& [name, block] : m_json.items())
        if (name != "ReadMe" && std::find(known.begin(), known.end(), name) == known.end())
            Log::GetLog()->warn("config.json: {} isn't one of the features, check the spelling", name);
}
