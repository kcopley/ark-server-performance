// ARK's own toggles: two settings that are already in ARK. Both are off by default here.
//
// What ARK does
//   PlayersChecked    Every tick it looks around up to a fixed number of players for creatures and structures to wake up.
//   SkipIdleUpdates   It can let creatures with nothing to do skip some of their updates. ARK turns this on by itself on some maps.
//
// What this changes
//   PlayersChecked    Only a percentage of the players online is looked at each tick, in turn. Never more than ARK's own number.
//   SkipIdleUpdates   Turns that setting on, and its distance tiers off, because with those creatures fell through the ground.
//
// Side effects
//   PlayersChecked    Creatures and structures near a player wake up a few ticks later.
//   SkipIdleUpdates   Creatures move less smoothly when many players are on.
//
// ARK functions hooked
//   None. PlayersChecked changes one number, SkipIdleUpdates uses two console variables.

#include "Features.h"
#include "GameNames.h"

#include <algorithm>
#include <utility>

namespace
{
    constexpr const char* kMaxChecks = "Global.ServerPerformanceTunables::MaxUnstasisChecksPerFrame";
    constexpr const char* kBodyCounts = "AShooterCharacter.IsValidUnStasisCaster()";
    constexpr const char* kPlayerCounts = "AShooterPlayerController.IsValidUnStasisCaster()";

    class PlayersChecked : public Feature
    {
    public:
        PlayersChecked() : Feature("PlayersChecked", "players", "ARK_PLAYERS_CHECKED_PLUGIN", false) {}

        void ReadConfig(const ConfigBlock& block) override { m_config_percent = static_cast<int>(block.Number("Percent", 25.0, 1.0, 100.0)); }
        std::vector<std::string> Names() const override
        {
            return { kMaxChecks, kBodyCounts, kPlayerCounts, "AShooterPlayerController.BaseGetPlayerCharacter()", "UWorld.PlayerControllerList", "FWeakObjectPtr.Get(bool)",
                     "UObjectBase.ClassPrivate", "UStruct.IsChildOf(UStruct*)" };
        }
        std::string Prepare() override
        {
            m_checks = reinterpret_cast<int*>(GetDataAddress(kMaxChecks));
            m_arks = m_checks ? *m_checks : 0;
            return m_arks >= 1 && m_arks <= 1000 ? "" : "ARK's own number wasn't found";
        }
        void SetOn(bool on) override
        {
            if (!on && On) *m_checks = m_arks;
            On = on;
            m_percent = m_config_percent;
        }
        std::string SetValue(double percent) override
        {
            if (percent < 1.0 || percent > 100.0) return "Say 1 to 100 percent. ";
            SetOn(true);
            m_percent = static_cast<int>(percent);
            return "";
        }
        void BeginTick(UWorld* world) override
        {
            if (!On) return;
            m_players = 0;
            for (TWeakObjectPtr<APlayerController>& weak : world->PlayerControllerListField())
            {
                APlayerController* player = weak.Get();
                if (!player || !player->IsA(AShooterPlayerController::StaticClass())) continue;
                // ARK asks the player's character, or the player if there is none (spectating)
                AActor* body = static_cast<AShooterPlayerController*>(player)->GetPlayerCharacter();
                m_players += body ? NativeCall<bool>(body, kBodyCounts) : NativeCall<bool>(player, kPlayerCounts);
            }
            *m_checks = (std::max)(1, (std::min)(m_arks, (m_players * m_percent + 99) / 100));
        }
        std::string Details() const override
        {
            char line[120];
            std::snprintf(line, sizeof(line), "%d%%, now %d per tick with %d players. ARK's own is %d", m_percent, *m_checks, m_players, m_arks);
            return line;
        }

    private:
        int m_config_percent = 25, m_percent = 25;
        int* m_checks = nullptr;
        int m_arks = 0, m_players = 0;
    } g_players;

    class SkipIdleUpdates : public Feature
    {
    public:
        SkipIdleUpdates() : Feature("SkipIdleUpdates", "idle", "ARK_SKIP_IDLE_UPDATES_PLUGIN", false) {}

        std::vector<std::string> Names() const override
        {
            std::vector<std::string> names = { "Global.GEnableDinoTickOptimizations", "Global.GDeferredTickFrequencyTiers" };
            names.insert(names.end(), kConsoleNames.begin(), kConsoleNames.end());
            return names;
        }
        std::string Prepare() override
        {
            m_setting = static_cast<const bool*>(GetDataAddress("Global.GEnableDinoTickOptimizations"));
            m_tiers = static_cast<const bool*>(GetDataAddress("Global.GDeferredTickFrequencyTiers"));
            return m_setting && m_tiers ? "" : "ARK's settings for this weren't found";
        }
        void SetOn(bool on) override { On = on; }
        void BeginTick(UWorld*) override
        {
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
        }
        std::string Details() const override
        {
            return std::string("ARK's setting is ") + (*m_setting ? "on" : "off") + ", its distance tiers are " + (*m_tiers ? "on" : "off");
        }

    private:
        const bool *m_setting = nullptr, *m_tiers = nullptr;
        bool m_applied = false, m_setting_before = false, m_tiers_before = false;
    } g_idle;
}

Feature& PlayersCheckedFeature() { return g_players; }
Feature& SkipIdleUpdatesFeature() { return g_idle; }
