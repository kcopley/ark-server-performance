#include "GameNames.h"

#include "API/ARK/Ark.h"
#include "json.hpp"

#include <cstring>
#include <fstream>
#include <unordered_set>

namespace
{
    constexpr const char* kTestedBuild = "27643206";
    constexpr DWORD kTestedStamp = 0x3ddb8fdf, kTestedSize = 0xd52e000; // in the header of that build's exe
    constexpr std::size_t kLongestName = 400;

    std::unordered_set<std::string> g_missing;
    bool g_unreadable = false; // AsaApi's cache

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

    // Asks the running server itself. AsaApi's files can be from another build if something went wrong after an update
    bool IsTestedBuild()
    {
        const char* const exe = reinterpret_cast<const char*>(GetModuleHandleA(nullptr));
        const auto* header = reinterpret_cast<const IMAGE_NT_HEADERS64*>(exe + reinterpret_cast<const IMAGE_DOS_HEADER*>(exe)->e_lfanew);
        return header->FileHeader.TimeDateStamp == kTestedStamp && header->OptionalHeader.SizeOfImage == kTestedSize;
    }

    void WarnIfOtherBuild()
    {
        if (!IsTestedBuild())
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
        WarnIfOtherBuild();
        g_unreadable = true;
        try { g_unreadable = !ReadCache(list); }
        catch (const std::exception&) {}
        if (g_unreadable) Log::GetLog()->error("Everything stays off: could not read AsaApi's cache, so there's no telling whether an ARK update removed something this needs. "
                                               "Asking for something that isn't there stops the server");
    }

    std::string WhyNotTested()
    {
        return IsTestedBuild() ? "" : std::string("it only works on ARK build ") + kTestedBuild + ", so it needs a plugin update";
    }

    bool Unreadable() { return g_unreadable; }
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
