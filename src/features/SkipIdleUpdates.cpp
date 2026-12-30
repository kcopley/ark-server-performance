// Skip idle updates: creatures with nothing to do update less. ARK's own setting, turned on.
//
// What ARK does
//   It has a setting that lets idle creatures skip some of their updates (ark.EnableDinoTickOptimizations). ARK turns it
//   on by itself on some maps.
//
// What this changes
//   Turns that setting on. Turns its distance tiers off (ark.DeferredTick.FrequencyTiers), because many more creatures
//   were falling with both on.
//
// Side effects
//   With many players, creatures move in bigger jumps and more of them are falling.
//
// ARK functions hooked
//   None. It uses ARK's two console variables.

#include "Features.h"

namespace
{
    constexpr const char* kSetting = "Global.GEnableDinoTickOptimizations";
    constexpr const char* kTiers = "Global.GDeferredTickFrequencyTiers";

    class SkipIdleUpdates : public Feature
    {
    public:
        SkipIdleUpdates() : Feature("SkipIdleUpdates", "idle", "ARK_SKIP_IDLE_UPDATES_PLUGIN", false) {}

        GameNames::List Needs() const override
        {
            GameNames::List list{ { kSetting, kTiers } };
            list.Add({ kNamesForText });
            list.Add({ kNamesForConsoleCommand });
            return list;
        }
        std::string Prepare() override
        {
            m_setting = static_cast<const bool*>(GetDataAddress(kSetting));
            m_tiers = static_cast<const bool*>(GetDataAddress(kTiers));
            return m_setting && m_tiers ? "" : "ARK's settings for this weren't found";
        }
        void BeginTick(UWorld*) override
        {
            if (m_check_due)
            {
                m_check_due = false;
                if (On && (!*m_setting || *m_tiers)) return Fail("ARK didn't take the console command");
            }
            if (On == m_applied) return;
            m_applied = On;
            if (On)
            {
                m_setting_before = *m_setting;
                m_tiers_before = *m_tiers;
                ConsoleCommand("ark.DeferredTick.FrequencyTiers 0"); // first, so the two are never on together
            }
            ConsoleCommand(std::string("ark.EnableDinoTickOptimizations ") + (On || m_setting_before ? "1" : "0"));
            if (!On) ConsoleCommand(std::string("ark.DeferredTick.FrequencyTiers ") + (m_tiers_before ? "1" : "0"));
            m_check_due = true;
        }
        std::string Details() const override
        {
            return std::string("ARK's setting is ") + (*m_setting ? "on" : "off") + ", its distance tiers are " + (*m_tiers ? "on" : "off");
        }

    private:
        const bool *m_setting = nullptr, *m_tiers = nullptr;
        bool m_applied = false;   // what the console commands were last sent for
        bool m_check_due = false; // see at the next tick whether they worked
        bool m_setting_before = false, m_tiers_before = false;
    } g_feature;
}

Feature& SkipIdleUpdatesFeature() { return g_feature; }
