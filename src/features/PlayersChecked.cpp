// Players checked: check only part of the players each tick for creatures to wake. ARK's own number, changed.
//
// What ARK does
//   Every tick, it checks around up to a fixed number of players for creatures and structures to wake.
//
// What this changes
//   Only a percentage of the players online is checked each tick, in turn. Never more than ARK's own number.
//
// Side effects
//   Creatures and structures near a player can wake up a few ticks later.
//
// ARK functions hooked
//   None. It sets one number at the start of every tick.

#include "Features.h"

#include <algorithm>

namespace
{
    constexpr Limits kPercent = { 1.0, 100.0 };
    constexpr double kNormalPercent = 25.0;
    constexpr int kMostBelievable = 1000; // players per tick. A higher number means we're reading something else

    constexpr const char* kMaxChecks = "Global.ServerPerformanceTunables::MaxUnstasisChecksPerFrame";
    constexpr const char* kBodyCounts = "AShooterCharacter.IsValidUnStasisCaster()";
    constexpr const char* kPlayerCounts = "AShooterPlayerController.IsValidUnStasisCaster()";

    class PlayersChecked : public Feature
    {
    public:
        PlayersChecked() : Feature("PlayersChecked", "players", "ARK_PLAYERS_CHECKED_PLUGIN", false) {}

        void ReadConfig(const ConfigBlock& block) override { m_config_percent = static_cast<int>(block.Number("Percent", kNormalPercent, kPercent)); }
        GameNames::List Needs() const override
        {
            return { { kMaxChecks, kBodyCounts, kPlayerCounts, "AShooterPlayerController.BaseGetPlayerCharacter()", "UWorld.PlayerControllerList", "FWeakObjectPtr.Get(bool)",
                       "UObjectBase.ClassPrivate", "UStruct.IsChildOf(UStruct*)" } };
        }
        std::string Prepare() override
        {
            m_checks = reinterpret_cast<int*>(GetDataAddress(kMaxChecks));
            return m_checks ? "" : "ARK's own number wasn't found";
        }
        void SetOn(bool on) override
        {
            if (!on && m_arks_checks) *m_checks = m_arks_checks;
            if (!on) m_arks_checks = 0; // read again when it's turned on
            Feature::SetOn(on);
            m_percent = m_config_percent;
        }
        std::string SetValue(double percent) override
        {
            if (!kPercent.Allow(percent)) return UseANumber(kPercent, "percent");
            SetOn(true);
            m_percent = static_cast<int>(percent);
            return "";
        }
        void BeginTick(UWorld* world) override
        {
            if (!On || !FindArksOwn()) return;
            m_players = 0;
            for (TWeakObjectPtr<APlayerController>& weak : world->PlayerControllerListField())
            {
                APlayerController* player = weak.Get();
                if (!player || !player->IsA(m_player_class)) continue;
                // ARK asks the player's character, or the player if there is none (spectating)
                AActor* body = static_cast<AShooterPlayerController*>(player)->GetPlayerCharacter();
                m_players += body ? NativeCall<bool>(body, kBodyCounts) : NativeCall<bool>(player, kPlayerCounts);
            }
            const int share = (m_players * m_percent + 99) / 100; // rounded up
            *m_checks = (std::max)(1, (std::min)(m_arks_checks, share));
        }
        std::string Details() const override
        {
            if (!On || !m_arks_checks) return "";
            char line[120];
            std::snprintf(line, sizeof(line), "%d%%, now %d per tick with %d players. ARK's own number is %d", m_percent, *m_checks, m_players, m_arks_checks);
            return line;
        }

    private:
        // Done at the first tick, because ARK can still change its number while it starts
        bool FindArksOwn()
        {
            if (!m_player_class)
            {
                std::string error = "ARK's class for players wasn't found";
                try { m_player_class = AShooterPlayerController::StaticClass(); }
                catch (const std::exception& caught) { error = caught.what(); }
                if (!m_player_class) { Fail(error); return false; }
            }
            if (m_arks_checks) return true;
            if (*m_checks < 1 || *m_checks > kMostBelievable) { Fail("ARK's own number is " + std::to_string(*m_checks) + ", which can't be right. Probably an ARK update"); return false; }
            m_arks_checks = *m_checks;
            return true;
        }

        int m_config_percent = 25, m_percent = 25;
        UClass* m_player_class = nullptr;
        int* m_checks = nullptr;
        int m_arks_checks = 0; // 0 while it isn't known
        int m_players = 0;
    } g_feature;
}

Feature& PlayersCheckedFeature() { return g_feature; }
