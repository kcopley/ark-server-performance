// Reads config.json. Each feature has its own block in it.
#pragma once

#include "json.hpp"

#include <string>

// One feature's block. A setting that isn't there gets its normal value.
class ConfigBlock
{
public:
    ConfigBlock(std::string name, nlohmann::json json) : m_name(std::move(name)), m_json(std::move(json)) {}

    double Number(const char* setting, double normal, double least, double most) const;
    bool YesNo(const char* setting, bool normal) const; // anything but true or false counts as false
    const nlohmann::json* Find(const char* setting) const;
    const std::string& Name() const { return m_name; }

private:
    std::string m_name;
    nlohmann::json m_json;
};

class Config
{
public:
    void Load();
    ConfigBlock Block(const std::string& name) const;
    bool Broken() const { return m_broken; } // it couldn't be read, so every feature stays off
    void WarnAboutUnknown(const std::vector<std::string>& known) const;

private:
    nlohmann::json m_json = nlohmann::json::object();
    bool m_broken = false;
};
