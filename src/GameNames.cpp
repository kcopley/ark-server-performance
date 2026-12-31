#include "GameNames.h"

#include "API/ARK/Ark.h"
#include "json.hpp"

#include <cstring>
#include <fstream>
#include <unordered_set>

namespace
{
    constexpr const char* kTestedBuild = "27643206";
    constexpr const char* kTestedHash = "76b352b36c6e2fded46e951daeab4ba3f0b3b15cce615e2c897e00060ddc6372"; // of that build's exe, as AsaApi writes it down
    constexpr std::size_t kLongestName = 400;

    std::unordered_set<std::string> g_missing;
    std::string g_hash; // of the server's exe, or empty if AsaApi's cache doesn't say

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
            if (length < kLongestName) names.erase(data.substr(at, length));
            at += length + value_size;
        }
        return true;
    }

    void WarnIfOtherBuild(const nlohmann::json& key)
    {
        g_hash = key.is_object() ? key.value("executable_hash", std::string()) : "";
        if (!g_hash.empty() && g_hash != kTestedHash)
            Log::GetLog()->warn("This was tested with ARK build {}, and the server runs another one. "
                                "The plugin can't notice every change inside ARK, so test before you rely on it", kTestedBuild);
    }

    bool ReadCache(const GameNames::List& list)
    {
        const std::string cache = AsaApi::Tools::GetCurrentDir() + "/ArkApi/Cache/";
        std::ifstream file(cache + "cached_key.cache");
        if (!file.is_open()) return false;
        // Older versions of AsaApi kept only a hash here, with the cache files next to it
        const nlohmann::json key = nlohmann::json::parse(file, nullptr, false);
        WarnIfOtherBuild(key);
        const std::string folder = cache + (key.is_object() ? key.value("cache_directory", std::string()) : "") + "/";

        std::unordered_set<std::string> names(list.Names.begin(), list.Names.end()), flags(list.Flags.begin(), list.Flags.end());
        if (!RemoveKnown(folder + "cached_offsets.cache", sizeof(intptr_t), names)) return false;
        if (!RemoveKnown(folder + "cached_bitfields.cache", sizeof(BitField), flags)) return false;
        g_missing = std::move(names);
        g_missing.merge(flags);
        return true;
    }
}

namespace GameNames
{
    void List::Add(const List& more)
    {
        Names.insert(Names.end(), more.Names.begin(), more.Names.end());
        Flags.insert(Flags.end(), more.Flags.begin(), more.Flags.end());
    }

    void Check(const List& list)
    {
        g_missing.clear();
        g_hash.clear();
        bool read = false;
        try { read = ReadCache(list); }
        catch (const std::exception&) {}
        if (!read) Log::GetLog()->warn("Could not read AsaApi's cache, so names that are missing after an ARK update can't be found beforehand. If one is, AsaApi skips this plugin");
    }

    std::string WhyNotTested()
    {
        if (g_hash == kTestedHash) return "";
        const std::string build = kTestedBuild;
        return g_hash.empty() ? "it only works on ARK build " + build + ", and which one this is couldn't be read from AsaApi's cache"
                              : "it only works on ARK build " + build + ", so it needs a plugin update";
    }

    bool IsMissing(const std::string& name) { return g_missing.contains(name); }

    std::string FirstMissing(const List& list)
    {
        for (const auto* names : { &list.Names, &list.Flags })
            for (const std::string& name : *names)
                if (IsMissing(name)) return name;
        return "";
    }

    void LookUp(const List& list)
    {
        // Only whether it works matters here, not the answer
        for (const std::string& name : list.Names) (void)GetAddress(name);
        for (const std::string& flag : list.Flags) (void)GetBitField(static_cast<const void*>(nullptr), flag);
    }

    int FieldOffset(const char* field)
    {
        // AsaApi only gives the address of a field in an object. This stands in for the object and is never read
        alignas(16) static char object[4096];
        return static_cast<int>(reinterpret_cast<char*>(GetAddress(object, field)) - object);
    }

    Flag FindFlag(const char* name)
    {
        const BitField field = GetBitField(static_cast<const void*>(nullptr), name); // with no object, the address is the offset
        return { static_cast<int>(field.offset + field.bit_position / 8), static_cast<unsigned char>(1u << field.bit_position % 8) };
    }
}
