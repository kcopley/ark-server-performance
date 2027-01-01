// Reads config.json. Each feature has its own block in it.
#pragma once

#include "json.hpp"

#include <set>
#include <string>
#include <vector>

// The lowest and highest value a setting can have, in the file and over RCON.
struct Limits
{
    double Least, Most;
    bool Allow(double value) const { return value >= Least && value <= Most; }
};

// One feature's block. A setting that isn't there gets its normal value.
class ConfigBlock
{
public:
    ConfigBlock(std::string name, nlohmann::json json) : m_name(std::move(name)), m_json(std::move(json)) {}

    double Number(const char* setting, double normal, const Limits& limits) const;
    bool YesNo(const char* setting, bool normal) const; // anything but true or false counts as false
    const nlohmann::json* Find(const char* setting) const;
    void WarnAboutUnknown() const; // call it after everything has been read

private:
    std::string m_name;
    nlohmann::json m_json;
    mutable std::vector<std::string> m_known = { "What", "Settings", "SideEffects" }; // and every setting that was asked for
};

class Config
{
public:
    void Load();
    ConfigBlock Block(const std::string& name) const;
    bool Broken() const { return m_broken; } // it couldn't be read, so every feature stays off
    void WarnAboutUnknown(const std::vector<std::string>& features) const;

private:
    nlohmann::json m_json = nlohmann::json::object();
    bool m_broken = false;
    std::set<std::string> m_twice; // blocks that are in the file twice, or have Enabled twice. In small letters
};
