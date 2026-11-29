/*
 * Copyright (C) 2018 AzerothCore <http://www.azerothcore.org>
 * Copyright (C) 2012 CVMagic <http://www.trinitycore.org/f/topic/6551-vas-autobalance/>
 * Adapted for TortoiseWoW / Turtle WoW (Vanilla 1.12.1 / client 1.18.1.7272)
 */

#ifndef MOD_TWOW_AUTOBALANCE_PRESETS_H
#define MOD_TWOW_AUTOBALANCE_PRESETS_H

#include "AutoBalance.h"
#include <shared_mutex>
#include <string>
#include <unordered_map>
#include <vector>

struct AutoBalancePresetDefinition
{
    uint8       id                 = 1;
    std::string key                = "normal";
    std::string name               = "Normal";
    std::string colorHex           = "4cff00";

    float       mobHealth          = 1.0f;
    float       mobDamage          = 1.0f;
    float       mobMana            = 1.0f;
    float       mobArmor           = 1.0f;
    float       mobCCDuration      = 1.0f;
    float       mobAttackSpeed     = 1.0f;
    float       mobScale           = 1.0f;
    uint8       mobLevelMode       = AB_LEVEL_MODE_INHERIT;
    int16       mobLevelValue      = 0;

    float       bossHealth         = 1.0f;
    float       bossDamage         = 1.0f;
    float       bossMana           = 1.0f;
    float       bossArmor          = 1.0f;
    float       bossCCDuration     = 1.0f;
    float       bossAttackSpeed    = 1.0f;
    float       bossScale          = 1.0f;
    uint8       bossLevelMode      = AB_LEVEL_MODE_INHERIT;
    int16       bossLevelValue     = 0;

    float       xpMultiplier       = 1.0f;
    float       goldMultiplier     = 1.0f;
    float       repMultiplier      = 1.0f;
    float       dropRateMultiplier = 1.0f;
    uint32      extraBossRolls     = 0;
    uint32      minBonusQuality    = 2;
    uint32      bonusTokenId       = 0;
    uint32      bonusTokenCount    = 0;
    float       respawnMultiplier  = 1.0f;
};

class AutoBalancePresetRegistry
{
public:
    static AutoBalancePresetRegistry& Instance();

    void LoadFromConfig();

    std::vector<AutoBalancePresetDefinition> GetAllPresets() const;
    bool GetPreset(uint8 id, AutoBalancePresetDefinition& out) const;
    AutoBalancePresetDefinition GetPresetOrDefault(uint8 id) const;
    bool FindPresetByIdOrKey(std::string const& token, AutoBalancePresetDefinition& out) const;
    bool IsValidPresetId(uint8 id) const;

    static std::string SanitizeWireText(std::string const& input, size_t maxLen = 48);
    static char const* LevelModeToString(int8 mode);
    static bool ParseLevelMode(std::string const& token, int8& outMode, bool allowUnset);

private:
    AutoBalancePresetRegistry() = default;

    static AutoBalancePresetDefinition MakeDefaultPreset(uint8 id);
    static AutoBalancePresetDefinition LoadPresetSlot(uint8 id, AutoBalancePresetDefinition const& defaults);

    std::vector<AutoBalancePresetDefinition> m_presets;
    std::unordered_map<uint8, size_t> m_indexById;
    mutable std::shared_mutex m_lock;
};

#define sABPresets (AutoBalancePresetRegistry::Instance())

#endif // MOD_TWOW_AUTOBALANCE_PRESETS_H
