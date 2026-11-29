/*
 * Copyright (C) 2018 AzerothCore <http://www.azerothcore.org>
 * Copyright (C) 2012 CVMagic <http://www.trinitycore.org/f/topic/6551-vas-autobalance/>
 * Adapted for TortoiseWoW / Turtle WoW (Vanilla 1.12.1 / client 1.18.1.7272)
 */

#ifndef MOD_TWOW_AUTOBALANCE_CONFIG_H
#define MOD_TWOW_AUTOBALANCE_CONFIG_H

#include "AutoBalance.h"
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

class AutoBalanceConfig
{
public:
    static AutoBalanceConfig& Instance();

    void Load();
    void Reload();

    // Enable / General
    bool IsGlobalEnabled() const { return m_enableGlobal; }
    bool Is5MEnabled() const { return m_enable5M; }
    bool Is10MEnabled() const { return m_enable10M; }
    bool Is15MEnabled() const { return m_enable15M; }
    bool Is20MEnabled() const { return m_enable20M; }
    bool Is25MEnabled() const { return m_enable25M; }
    bool Is40MEnabled() const { return m_enable40M; }
    bool Is60MEnabled() const { return m_enable60M; }
    bool IsOtherNormalEnabled() const { return m_enableOtherNormal; }

    bool IsDungeonDisabled(uint32 mapId) const;

    // In-Memory Player Limits (Zero-SQL) & Raid-in-Dungeon Scaling
    uint32 GetDungeonPlayerLimitMin() const { return m_playerLimitDungeonsMin; }
    uint32 GetDungeonPlayerLimitMax() const { return m_playerLimitDungeonsMax; }
    uint32 GetRaidPlayerLimitMin() const { return m_playerLimitRaidsMin; }
    uint32 GetRaidPlayerLimitMax() const { return m_playerLimitRaidsMax; }
    bool IsRaidScalingInDungeonsEnabled() const { return m_raidScalingInDungeons; }

    // Minimum Players
    uint8 GetMinPlayersNormal() const { return m_minPlayersNormal; }
    uint8 GetMinPlayersRaid() const { return m_minPlayersRaid; }
    uint8 GetMinPlayersForMap(uint32 mapId, bool isRaid) const;

    // Inflection Point Settings
    AutoBalanceInflectionPointSettings const& GetDefaultInflectionSettings() const { return m_defaultInflection; }
    AutoBalanceInflectionPointSettings const& GetRaidInflectionSettings(uint32 maxPlayers = 40) const;
    AutoBalanceInflectionPointSettings const* GetMapInflectionOverride(uint32 mapId, bool isBoss) const;

    // Stat Modifiers
    AutoBalanceStatModifiers const& GetNormalStatModifiers() const { return m_normalStatModifiers; }
    AutoBalanceStatModifiers const& GetBossStatModifiers() const { return m_bossStatModifiers; }
    AutoBalanceStatModifiers const& GetRaidStatModifiers(uint32 maxPlayers, bool isBoss) const;
    AutoBalanceStatModifiers const* GetMapStatModifierOverride(uint32 mapId, bool isBoss) const;
    AutoBalanceStatModifiers const* GetCreatureStatModifierOverride(uint32 entry) const;

    // Multiplier Minimums / Maximums
    float GetMinHPModifier() const { return m_minHPModifier; }
    float GetMinManaModifier() const { return m_minManaModifier; }
    float GetMinDamageModifier() const { return m_minDamageModifier; }
    float GetMinCCDurationModifier() const { return m_minCCDurationModifier; }
    float GetMaxCCDurationModifier() const { return m_maxCCDurationModifier; }

    // Difficulty Offset
    int8 GetPlayerCountDifficultyOffset() const { return m_playerCountDifficultyOffset; }
    void SetPlayerCountDifficultyOffset(int8 offset) { m_playerCountDifficultyOffset = offset; }

    // Forced ID & Disabled Creatures
    int GetForcedPlayerCount(uint32 entry) const;
    bool IsCreatureDisabled(uint32 entry) const;

    // Level Scaling
    bool IsLevelScalingEnabled() const { return m_levelScaling; }
    ScalingMethod GetLevelScalingMethod() const { return m_levelScalingMethod; }
    bool IsHybridIncludeBotsEnabled() const { return m_hybridIncludeBots; }
    uint8 GetLevelScalingSkipHigherLevels() const { return m_levelScalingSkipHigherLevels; }
    uint8 GetLevelScalingSkipLowerLevels() const { return m_levelScalingSkipLowerLevels; }
    uint8 GetDynamicLevelCeiling(bool isRaid) const { return isRaid ? m_dynamicCeilingRaids : m_dynamicCeilingDungeons; }
    uint8 GetDynamicLevelFloor(bool isRaid) const { return isRaid ? m_dynamicFloorRaids : m_dynamicFloorDungeons; }
    AutoBalanceDynamicLevelSettings const* GetDynamicLevelOverride(uint32 mapId) const;

    // Distance Check Overrides (e.g. Scarlet Monastery Map 189)
    bool HasDistanceCheckOverride(uint32 mapId) const;
    uint32 GetDistanceCheckOverride(uint32 mapId) const;

    // Reward Scaling
    ScalingMethod GetRewardScalingMethod() const { return m_rewardScalingMethod; }
    bool IsRewardScalingXPEnabled() const { return m_rewardScalingXP; }
    float GetRewardScalingXPModifier() const { return m_rewardScalingXPModifier; }
    bool IsRewardScalingMoneyEnabled() const { return m_rewardScalingMoney; }
    float GetRewardScalingMoneyModifier() const { return m_rewardScalingMoneyModifier; }

    // Boss Kill Encounter Reward System (experimental)
    bool IsRewardSystemEnabled() const { return m_rewardEnable; }
    uint32 GetRewardRaidToken() const { return m_rewardRaidToken; }
    uint32 GetRewardDungeonToken() const { return m_rewardDungeonToken; }
    uint8 GetMinPlayerReward() const { return m_minPlayerReward; }

    // Notification & Announcements
    bool IsPlayerChangeNotifyEnabled() const { return m_playerChangeNotify; }
    bool IsAnnouncementEnabled() const { return m_announcement; }
    bool IsDebugLoggingEnabled() const { return m_debugLogging; }

    // Game Master Scaling Configuration
    bool IsCountGameMastersEnabled() const { return m_countGameMasters; }

    // PlayerBots (TortoiseBots) Integration
    bool IsCountBotsEnabled() const { return m_countBots; }
    float GetBotWeight() const { return m_botWeight; }

    // Dynamic Difficulty Presets & Addon Protocol
    bool IsPresetsEnabled() const { return m_presetsEnable; }
    uint8 GetPresetsDefaultId() const { return m_presetsDefaultId; }
    bool IsPresetsPopupOnEnter() const { return m_presetsPopupOnEnter; }
    bool IsPresetsAllowChangeInside() const { return m_presetsAllowChangeInside; }
    bool IsPresetsAllowInCombat() const { return m_presetsAllowInCombat; }
    bool IsPresetsLockAfterBossKill() const { return m_presetsLockAfterBossKill; }
    bool IsPresetsLeaderOnlyInGroup() const { return m_presetsLeaderOnlyInGroup; }
    bool IsPresetsAllowCustomOverrides() const { return m_presetsAllowCustomOverrides; }
    bool IsPresetsCustomOverridesGMOnly() const { return m_presetsCustomOverridesGMOnly; }
    bool IsPresetsAllowBoostToggles() const { return m_presetsAllowBoostToggles; }
    bool IsPresetsBoostDefaultGold() const { return m_presetsBoostDefaultGold; }
    bool IsPresetsBoostDefaultXP() const { return m_presetsBoostDefaultXP; }
    bool IsPresetsBoostDefaultDrop() const { return m_presetsBoostDefaultDrop; }
    uint8 GetPresetsMaxCreatureLevel() const { return m_presetsMaxCreatureLevel; }
    bool IsPresetsScaleVisualSize() const { return m_presetsScaleVisualSize; }
    bool IsPresetsScaleAttackSpeed() const { return m_presetsScaleAttackSpeed; }
    bool IsPresetsScaleRespawn() const { return m_presetsScaleRespawn; }
    bool IsPresetsScaleReputation() const { return m_presetsScaleReputation; }
    bool IsPresetsScaleLoot() const { return m_presetsScaleLoot; }
    bool IsPresetsNotifyOnChange() const { return m_presetsNotifyOnChange; }
    float GetPresetsMaxDropRate() const { return m_presetsMaxDropRate; }
    uint32 GetPresetsMaxExtraBossRolls() const { return m_presetsMaxExtraBossRolls; }
    float GetPresetsMaxRewardMultiplier() const { return m_presetsMaxRewardMultiplier; }

    // Exceptions & Special Entity Tracking
    bool IsSpellToNeverModify(uint32 spellId) const;
    bool IsSpellThatSpendsPlayerHealth(uint32 spellId) const;

    uint64_t GetConfigTimestamp() const { return m_configTimestamp; }

private:
    AutoBalanceConfig() = default;

    static std::vector<std::string> Tokenize(std::string const& str, char delimiter);
    static std::vector<std::string> SplitWhitespace(std::string const& str);
    static void ParseIdList(std::string const& str, std::unordered_set<uint32>& outSet);
    static void ParseForcedIdList(std::string const& str, int count, std::unordered_map<uint32, int>& outMap);
    static void ParseMinPlayersList(std::string const& str, std::unordered_map<uint32, uint8>& outMap);
    static void ParseInflectionOverrides(std::string const& str, std::unordered_map<uint32, AutoBalanceInflectionPointSettings>& outMap);
    static void ParseStatModifierOverrides(std::string const& str, std::unordered_map<uint32, AutoBalanceStatModifiers>& outMap);
    static void ParseDynamicLevelOverrides(std::string const& str, std::unordered_map<uint32, AutoBalanceDynamicLevelSettings>& outMap);
    static void ParseDistanceCheckOverrides(std::string const& str, std::unordered_map<uint32, uint32>& outMap);

    bool m_enableGlobal = true;
    bool m_enable5M = true;
    bool m_enable10M = true;
    bool m_enable15M = true;
    bool m_enable20M = true;
    bool m_enable25M = true;
    bool m_enable40M = true;
    bool m_enable60M = true;
    bool m_enableOtherNormal = true;

    uint32 m_playerLimitDungeonsMin = 1;
    uint32 m_playerLimitDungeonsMax = 60;
    uint32 m_playerLimitRaidsMin = 1;
    uint32 m_playerLimitRaidsMax = 60;
    bool m_raidScalingInDungeons = true;

    std::unordered_set<uint32> m_disabledDungeonIds;

    uint8 m_minPlayersNormal = 1;
    uint8 m_minPlayersRaid = 1;
    std::unordered_map<uint32, uint8> m_minPlayersPerDungeon;

    AutoBalanceInflectionPointSettings m_defaultInflection;
    AutoBalanceInflectionPointSettings m_raidInflection;
    AutoBalanceInflectionPointSettings m_raid10MInflection;
    AutoBalanceInflectionPointSettings m_raid15MInflection;
    AutoBalanceInflectionPointSettings m_raid20MInflection;
    AutoBalanceInflectionPointSettings m_raid25MInflection;
    AutoBalanceInflectionPointSettings m_raid40MInflection;
    AutoBalanceInflectionPointSettings m_raid60MInflection;
    std::unordered_map<uint32, AutoBalanceInflectionPointSettings> m_mapInflectionOverrides;
    std::unordered_map<uint32, AutoBalanceInflectionPointSettings> m_bossMapInflectionOverrides;

    AutoBalanceStatModifiers m_normalStatModifiers;
    AutoBalanceStatModifiers m_bossStatModifiers;
    AutoBalanceStatModifiers m_raidStatModifiers;
    AutoBalanceStatModifiers m_raid10MStatModifiers;
    AutoBalanceStatModifiers m_raid20MStatModifiers;
    AutoBalanceStatModifiers m_raid40MStatModifiers;
    AutoBalanceStatModifiers m_raid60MStatModifiers;
    AutoBalanceStatModifiers m_raidBossStatModifiers;
    AutoBalanceStatModifiers m_raid10MBossStatModifiers;
    AutoBalanceStatModifiers m_raid20MBossStatModifiers;
    AutoBalanceStatModifiers m_raid40MBossStatModifiers;
    AutoBalanceStatModifiers m_raid60MBossStatModifiers;
    std::unordered_map<uint32, AutoBalanceStatModifiers> m_mapStatModifierOverrides;
    std::unordered_map<uint32, AutoBalanceStatModifiers> m_mapBossStatModifierOverrides;
    std::unordered_map<uint32, AutoBalanceStatModifiers> m_creatureStatModifierOverrides;

    float m_minHPModifier = 0.01f;
    float m_minManaModifier = 0.01f;
    float m_minDamageModifier = 0.01f;
    float m_minCCDurationModifier = 0.25f;
    float m_maxCCDurationModifier = 1.0f;

    int8 m_playerCountDifficultyOffset = 0;

    std::unordered_map<uint32, int> m_forcedCreatureCounts;
    std::unordered_set<uint32> m_disabledCreatureIds;

    bool m_levelScaling = true;
    ScalingMethod m_levelScalingMethod = AUTOBALANCE_SCALING_DYNAMIC;
    bool m_hybridIncludeBots = false;
    uint8 m_levelScalingSkipHigherLevels = 3;
    uint8 m_levelScalingSkipLowerLevels = 5;
    uint8 m_dynamicCeilingDungeons = 1;
    uint8 m_dynamicFloorDungeons = 5;
    uint8 m_dynamicCeilingRaids = 3;
    uint8 m_dynamicFloorRaids = 5;
    std::unordered_map<uint32, AutoBalanceDynamicLevelSettings> m_dynamicLevelOverrides;
    std::unordered_map<uint32, uint32> m_distanceCheckOverrides;

    ScalingMethod m_rewardScalingMethod = AUTOBALANCE_SCALING_DYNAMIC;
    bool m_rewardScalingXP = true;
    float m_rewardScalingXPModifier = 1.0f;
    bool m_rewardScalingMoney = true;
    float m_rewardScalingMoneyModifier = 1.0f;

    // Boss Kill Encounter Reward System (experimental)
    bool m_rewardEnable = false;
    uint32 m_rewardRaidToken = 0;
    uint32 m_rewardDungeonToken = 0;
    uint8 m_minPlayerReward = 1;

    bool m_playerChangeNotify = true;
    bool m_announcement = true;
    bool m_debugLogging = false;
    bool m_countGameMasters = false;

    // PlayerBots (TortoiseBots)
    bool m_countBots = true;
    float m_botWeight = 1.0f;

    // Dynamic Difficulty Presets & Safety Caps
    bool m_presetsEnable = true;
    uint8 m_presetsDefaultId = 1;
    bool m_presetsPopupOnEnter = true;
    bool m_presetsAllowChangeInside = true;
    bool m_presetsAllowInCombat = false;
    bool m_presetsLockAfterBossKill = true;
    bool m_presetsLeaderOnlyInGroup = true;
    bool m_presetsAllowCustomOverrides = true;
    bool m_presetsCustomOverridesGMOnly = false;
    bool m_presetsAllowBoostToggles = true;
    bool m_presetsBoostDefaultGold = false;
    bool m_presetsBoostDefaultXP = false;
    bool m_presetsBoostDefaultDrop = false;
    uint8 m_presetsMaxCreatureLevel = 65;
    bool m_presetsScaleVisualSize = true;
    bool m_presetsScaleAttackSpeed = true;
    bool m_presetsScaleRespawn = true;
    bool m_presetsScaleReputation = true;
    bool m_presetsScaleLoot = true;
    bool m_presetsNotifyOnChange = true;
    float m_presetsMaxDropRate = 5.0f;
    uint32 m_presetsMaxExtraBossRolls = 5;
    float m_presetsMaxRewardMultiplier = 10.0f;

    // Special entity rules
    std::unordered_set<uint32> m_spellIdsToNeverModify;
    std::unordered_set<uint32> m_spellIdsThatSpendPlayerHealth;

    uint64_t m_configTimestamp = 1;
};

#define sABConfig (AutoBalanceConfig::Instance())

#endif // MOD_TWOW_AUTOBALANCE_CONFIG_H
