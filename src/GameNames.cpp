#include "GameNames.h"

#include "API/ARK/Ark.h"
#include "json.hpp"

#include <cstring>
#include <fstream>
#include <unordered_set>

namespace
{
    std::unordered_set<std::string> g_missing;

    // Removes the names found in one of AsaApi's cache files. Each record is a length, the name and a value.
    // False if the file can't be read.
    bool RemoveKnown(const std::string& path, std::size_t value_size, std::unordered_set<std::string>& names)
    {
        std::ifstream file(path, std::ios::binary | std::ios::ate);
        if (!file.is_open()) return false;
        std::string data(static_cast<std::size_t>(file.tellg()), '\0');
        file.seekg(0);
        if (data.empty() || !file.read(data.data(), static_cast<std::streamsize>(data.size()))) return false;
        std::size_t at = 0;
        while (at < data.size())
        {
            std::size_t length = 0;
            if (data.size() - at < sizeof(length)) return false;
            std::memcpy(&length, data.data() + at, sizeof(length));
            at += sizeof(length);
            if (length > data.size() - at || data.size() - at - length < value_size) return false;
            if (length < 400) names.erase(data.substr(at, length));
            at += length + value_size;
        }
        return true;
    }
}

namespace GameNames
{
    void Check(const std::vector<std::string>& names)
    {
        g_missing.clear();
        try
        {
            const std::string cache = AsaApi::Tools::GetCurrentDir() + "/ArkApi/Cache/";
            std::ifstream file(cache + "cached_key.cache");
            if (!file.is_open()) return;
            // Older versions kept only a hash here, with the cache files next to it
            const nlohmann::json key = nlohmann::json::parse(file, nullptr, false);
            const std::string folder = cache + (key.is_object() ? key.value("cache_directory", std::string()) : "") + "/";

            // Functions, fields and one-bit flags are in two files, and a name is in only one of them
            std::unordered_set<std::string> left(names.begin(), names.end());
            if (!RemoveKnown(folder + "cached_offsets.cache", sizeof(intptr_t), left)) return;
            if (!RemoveKnown(folder + "cached_bitfields.cache", sizeof(BitField), left)) return;
            g_missing = std::move(left);
        }
        catch (const std::exception&) {}
    }

    bool IsMissing(const std::string& name) { return g_missing.contains(name); }

    std::string FirstMissing(const std::vector<std::string>& names)
    {
        for (const std::string& name : names)
            if (IsMissing(name)) return name;
        return "";
    }

    int FieldOffset(const char* field)
    {
        alignas(16) static char here[4096];
        return static_cast<int>(reinterpret_cast<char*>(GetAddress(here, field)) - here);
    }

    Flag FindFlag(const char* name)
    {
        const BitField field = GetBitField(static_cast<const void*>(nullptr), name);
        return { static_cast<int>(field.offset + field.bit_position / 8), static_cast<unsigned char>(1u << field.bit_position % 8) };
    }
}
