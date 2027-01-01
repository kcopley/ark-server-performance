#include "Config.h"

#include "API/ARK/Ark.h"

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <fstream>

namespace
{
    bool SameName(const std::string& a, const std::string& b)
    {
        return std::equal(a.begin(), a.end(), b.begin(), b.end(), [](unsigned char x, unsigned char y) { return std::tolower(x) == std::tolower(y); });
    }

    std::string SmallLetters(std::string text)
    {
        std::transform(text.begin(), text.end(), text.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
        return text;
    }

    // Capitals don't matter, because a feature that stays on over one is worse. One that is spelled right comes first
    nlohmann::json::const_iterator FindName(const nlohmann::json& in, const std::string& name)
    {
        const auto exact = in.find(name);
        if (exact != in.end()) return exact;
        for (auto at = in.begin(); at != in.end(); ++at)
            if (SameName(at.key(), name)) return at;
        return in.end();
    }
}

const nlohmann::json* ConfigBlock::Find(const char* setting) const
{
    m_known.push_back(setting);
    const auto found = FindName(m_json, setting);
    return found == m_json.end() ? nullptr : &*found;
}

double ConfigBlock::Number(const char* setting, double normal, const Limits& limits) const
{
    const nlohmann::json* value = Find(setting);
    if (!value) return normal;
    if (!value->is_number())
    {
        Log::GetLog()->error("config.json: {} in {} must be a number, using {}", setting, m_name, normal);
        return normal;
    }
    const double asked = value->get<double>(), used = std::clamp(asked, limits.Least, limits.Most);
    if (used != asked) Log::GetLog()->warn("config.json: {} in {} must be from {} to {}, using {}", setting, m_name, limits.Least, limits.Most, used);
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

void ConfigBlock::WarnAboutUnknown() const
{
    for (const auto& [key, value] : m_json.items())
        if (std::none_of(m_known.begin(), m_known.end(), [&](const std::string& known) { return SameName(known, key); }))
            Log::GetLog()->warn("config.json: {} in {} isn't a setting, so it does nothing. Check the spelling", key, m_name);
}

void Config::Load()
{
    const std::string path = AsaApi::Tools::GetCurrentDir() + "/ArkApi/Plugins/" + PROJECT_NAME + "/config.json";
    std::ifstream file(path);
    if (!file.is_open())
    {
        std::error_code error;
        if (std::filesystem::exists(path, error) || error)
        {
            m_broken = true; // see below
            Log::GetLog()->error("Could not open config.json, everything stays off. Another program may be using it, or the server isn't allowed to read it");
            return;
        }
        Log::GetLog()->warn("config.json not found, using the defaults");
        return;
    }
    try
    {
        // The parser keeps the last one of two with the same name and says nothing. So this looks at each name as it comes by
        using Json = nlohmann::json;
        std::vector<std::set<std::string>> names; // seen so far, in each block we're in now
        std::string block;
        const auto look = [&](int, Json::parse_event_t event, Json& value)
        {
            if (event == Json::parse_event_t::object_start) names.emplace_back();
            else if (event == Json::parse_event_t::object_end) names.pop_back();
            else if (event == Json::parse_event_t::key)
            {
                const std::string name = SmallLetters(value.get<std::string>());
                if (names.size() == 1) block = name;
                if (names.back().insert(name).second) return true;
                if (names.size() == 1 || (names.size() == 2 && name == "enabled")) m_twice.insert(block);
                else if (names.size() == 2) Log::GetLog()->warn("config.json: {} is in {} twice, and only one of them counts. Remove the other", name, block);
            }
            return true; // keep it
        };
        Json json = Json::parse(file, look, true, true); // comments are fine. Unlike >>, this also fails on text after the end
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
    const auto found = FindName(m_json, name);
    if (found == m_json.end()) return { name, nlohmann::json::object() };
    if (m_twice.contains(SmallLetters(name)))
    {
        // One of them may be there to turn it off
        Log::GetLog()->error("config.json: {} or its Enabled is there twice, so the feature stays off. Remove one of the two", name);
        return { name, nlohmann::json{ { "Enabled", false } } };
    }
    if (found->is_object()) return { name, *found };
    Log::GetLog()->error("config.json: {} must be a block in {{ }}, so the feature stays off", name);
    return { name, nlohmann::json{ { "Enabled", false } } };
}

void Config::WarnAboutUnknown(const std::vector<std::string>& features) const
{
    for (const auto& [name, block] : m_json.items())
        if (!SameName(name, "ReadMe") && std::none_of(features.begin(), features.end(), [&](const std::string& feature) { return SameName(feature, name); }))
            Log::GetLog()->warn("config.json: {} isn't one of the features, so it does nothing. Check the spelling. A feature without a block uses its defaults", name);
}
