// Looks up ARK's functions and fields by name.
//
// AsaApi stops the server when a running plugin asks for a name it doesn't have, which can happen after an ARK update.
// So the names are first looked for in AsaApi's own cache files, and a feature that misses one stays off. Feature::Start
// then looks each one up for real. If the cache can't be read, the whole plugin stays off.
#pragma once

#include <string>
#include <vector>

namespace GameNames
{
    // AsaApi keeps one-bit flags (GetBitField) apart from everything else: functions, fields and global values.
    // A name in the wrong list counts as missing.
    struct List
    {
        std::vector<std::string> Names, Flags;
        void Add(const List& more);
    };

    // Reads AsaApi's cache once and remembers which of these aren't in it. Logs it if it can't be read,
    // and if this isn't the ARK build the plugin was tested with.
    void Check(const List& list);

    // Why a feature that depends on numbers from the tested ARK build can't run on this one, or empty if it's that build.
    std::string WhyNotTested();

    bool Unreadable();                          // the cache, at the last Check
    bool IsMissing(const std::string& name);
    std::string FirstMissing(const List& list); // empty if they are all there
    void LookUp(const List& list);              // asks AsaApi for every one of them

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
