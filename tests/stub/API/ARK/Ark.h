// Stands in for AsaApi in the tests: a log that keeps its lines, and the folder the server would be in.
#pragma once

#include <format>
#include <string>
#include <vector>

inline std::string g_folder;
inline std::vector<std::string> g_log;

struct Log
{
    template <typename... Args> void Add(std::format_string<const Args&...> line, const Args&... args) { g_log.push_back(std::format(line, args...)); }
    template <typename... Args> void info(std::format_string<const Args&...> line, const Args&... args) { Add(line, args...); }
    template <typename... Args> void warn(std::format_string<const Args&...> line, const Args&... args) { Add(line, args...); }
    template <typename... Args> void error(std::format_string<const Args&...> line, const Args&... args) { Add(line, args...); }
    static Log* GetLog() { static Log log; return &log; }
};

namespace AsaApi::Tools { inline std::string GetCurrentDir() { return g_folder; } }
