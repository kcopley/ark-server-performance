// Looks up ARK's functions and fields by name.
//
// AsaApi stops the server when a plugin asks for a name it doesn't have, which can happen after an ARK update.
// So every name is first looked for in AsaApi's own cache, and a feature that misses one stays off.
#pragma once

#include <string>
#include <vector>

namespace GameNames
{
    // Reads AsaApi's cache once and remembers which of these names aren't in it.
    void Check(const std::vector<std::string>& names);

    // The first of these names that is missing, or empty if they are all there.
    std::string FirstMissing(const std::vector<std::string>& names);
    bool IsMissing(const std::string& name);

    // Where a field is, counted from the start of its object.
    int FieldOffset(const char* field);

    // One of ARK's one-bit flags: the byte it's in and the bit in that byte.
    struct Flag
    {
        int Offset = -1;
        unsigned char Bit = 0;
        bool IsSet(const void* object) const { return (static_cast<const unsigned char*>(object)[Offset] & Bit) != 0; }
    };
    Flag FindFlag(const char* name);
}
