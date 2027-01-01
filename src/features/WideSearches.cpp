// Wide searches: leave the wild creatures out of a map script's search when the script skips them anyway.
//
// What ARK does
//   A map or mod can search for every creature within some distance. Dragontopia's island shield does it once a second
//   over 6 km and then goes through all of them in a Blueprint to skip the wild ones. That takes 15 to 35 ms.
//
// What this changes
//   config.json has a list of scripts, each with its class and how wide its search must be. For those, the search only
//   returns players and tames. Dragontopia's shield is in the list. On other maps this does nothing until you add one.
//   It only works for scripts that use ARK's ServerOctreeOverlapActorsClass and ask for all pawns.
//
// Side effects
//   None for Dragontopia, whose script never uses the wild ones. If you add a script that does, it stops working right.
//
// ARK functions hooked
//   UVictoryCore::ServerOctreeOverlapActorsClass    the search

#include "Features.h"

#include <algorithm>

namespace
{
    constexpr int kAllPawns = 3, kPlayersAndTames = EServerOctreeGroup::PLAYERS_AND_TAMED_DINOS; // ARK's groups, as numbered in build 27643206
    struct Search { std::string Class; float MinRadius; }; // cm
    const std::vector<Search> kNormalList = { { "DT_DayCycle_C", 300000.f } };

    constexpr float kLeastMeters = 100.f; // a narrow search isn't slow
    constexpr float kNothing = 1e30f;     // wider than any search

    std::vector<Search> g_list;
    float g_smallest = kNothing; // so that the class is only looked up for wide searches
    long long g_count = 0;

    bool IsListed(const UObject* asker, float radius)
    {
        if (!asker || radius < g_smallest) return false;
        try
        {
            const std::string name = ClassName(asker);
            return std::any_of(g_list.begin(), g_list.end(), [&](const Search& search) { return radius >= search.MinRadius && name == search.Class; });
        }
        catch (...) { return false; } // an exception that leaves a hook ends the server
    }
}

DECLARE_HOOK(Wide_Search, void*, void*, UObject*, void*, float, int, void*, bool);
void* Hook_Wide_Search(void* result, UObject* asker, void* at, float radius, int group, void* type, bool exact)
{
    if (WideSearchesFeature().On && group == kAllPawns && OnGameThread() && IsListed(asker, radius))
    {
        group = kPlayersAndTames;
        ++g_count;
    }
    return Wide_Search_original(result, asker, at, radius, group, type, exact);
}

namespace
{
    Hook g_hooks[] = { HOOK("UVictoryCore.ServerOctreeOverlapActorsClass(UObject*,UE::Math::TVector<double>,float,EServerOctreeGroup::Type,TSubclassOf<AActor>,bool)", Wide_Search) };

    class WideSearches : public Feature
    {
    public:
        WideSearches() : Feature("WideSearches", "searches", "ARK_WIDE_SEARCHES_PLUGIN", true) {}

        void ReadConfig(const ConfigBlock& block) override
        {
            g_list.clear();
            const nlohmann::json* list = block.Find("Scripts");
            if (!list) g_list = kNormalList;
            else if (!list->is_array()) Log::GetLog()->error("config.json: Scripts in WideSearches must be a list, so it's empty");
            else
                for (const nlohmann::json& entry : *list)
                {
                    const bool good = entry.is_object() && entry.contains("Class") && entry["Class"].is_string() && entry.contains("MinRadiusMeters") && entry["MinRadiusMeters"].is_number();
                    if (good && entry["MinRadiusMeters"].get<float>() < kLeastMeters) Log::GetLog()->warn("config.json: MinRadiusMeters in WideSearches is at least {}", kLeastMeters);
                    if (good) g_list.push_back({ entry["Class"].get<std::string>(), (std::max)(kLeastMeters, entry["MinRadiusMeters"].get<float>()) * 100.f });
                    else Log::GetLog()->error("config.json: a script in WideSearches needs a Class in quotes and a number for MinRadiusMeters, skipped");
                }
            g_smallest = kNothing;
            for (const Search& search : g_list) g_smallest = (std::min)(g_smallest, search.MinRadius);
        }
        GameNames::List Needs() const override
        {
            GameNames::List list{ kNamesForClassName };
            list.Add({ kNamesForText });
            return list;
        }
        std::span<Hook> Hooks() override { return g_hooks; }
        std::string Prepare() override { return GameNames::WhyNotTested(); } // ARK's group numbers have no names to look up
        void ResetCounters() override { g_count = 0; }
        std::string Details() const override { return std::to_string(g_list.size()) + " scripts in the list, " + std::to_string(g_count) + " searches changed"; }
    } g_feature;
}

Feature& WideSearchesFeature() { return g_feature; }
