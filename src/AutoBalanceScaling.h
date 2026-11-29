/*
 * Copyright (C) 2018 AzerothCore <http://www.azerothcore.org>
 * Copyright (C) 2012 CVMagic <http://www.trinitycore.org/f/topic/6551-vas-autobalance/>
 * Adapted for TortoiseWoW / Turtle WoW (Vanilla 1.12.1 / client 1.18.1.7272)
 */

#ifndef MOD_TWOW_AUTOBALANCE_SCALING_H
#define MOD_TWOW_AUTOBALANCE_SCALING_H

#include "AutoBalance.h"
#include "AutoBalanceConfig.h"

class Map;
class Creature;
class Player;

namespace AutoBalanceScaling
{
    struct MapScalingContext
    {
        uint32 maxPlayers = 5;
        bool isRaid = false;
    };

    bool ShouldMapBeEnabled(Map* map);
    uint32 GetMapBaseCapacity(Map* map);
    uint32 GetMapMaxPlayers(Map* map);
    MapScalingContext GetMapScalingContext(Map* map);

    bool IsBoss(Creature* creature);
    bool IsCreatureRelevant(Creature* creature);
    bool IsCreatureFriendlyToAnyPlayer(Creature* creature, Map* map);
    bool IsCreatureWithinPlayerDistance(Creature* creature, Map* map, uint32 distance);

    AutoBalanceInflectionPointSettings GetInflectionPointSettings(Map* map, bool isBoss, MapScalingContext const& context);
    AutoBalanceStatModifiers GetStatModifiers(Map* map, Creature* creature, bool isBoss, MapScalingContext const& context);

    float GetDefaultMultiplier(uint32 maxPlayers, float adjustedPlayerCount, AutoBalanceInflectionPointSettings const& settings);

    float GetClassLevelHealth(uint8 unitClass, uint8 level);
    float GetClassLevelDamage(uint8 unitClass, uint8 level);
    float GetClassLevelArmor(uint8 unitClass, uint8 level);
    float GetClassLevelMana(uint8 unitClass, uint8 level);

    uint8 CalculateScaledLevel(Creature* creature, AutoBalanceMapInfo const& mapInfo, uint8 unmodifiedLevel);
    uint8 CalculateScaledLevel(Creature* creature, AutoBalanceMapInfo const& mapInfo, uint8 unmodifiedLevel, bool isBoss);

    float GetEffectiveDropRate(AutoBalanceMapInfo const& mapInfo);
    uint32 GetEffectiveExtraBossRolls(AutoBalanceMapInfo const& mapInfo);
    uint32 GetEffectiveMinBonusQuality(AutoBalanceMapInfo const& mapInfo);
    float GetEffectiveXPMultiplier(AutoBalanceMapInfo const& mapInfo);
    float GetEffectiveGoldMultiplier(AutoBalanceMapInfo const& mapInfo);
    float GetEffectiveRepMultiplier(AutoBalanceMapInfo const& mapInfo);

    void InitializeCreatureBaseData(Creature* creature, AutoBalanceCreatureInfo& cInfo);
    void CalculateMultipliers(Map* map, Creature* creature, AutoBalanceMapInfo const& mapInfo,
                              AutoBalanceCreatureInfo& cInfo, MapScalingContext const& context);
    void ApplyCreatureStats(Creature* creature, AutoBalanceCreatureInfo const& cInfo);
    void RestoreCreatureStats(Creature* creature, AutoBalanceCreatureInfo& cInfo);
}

#endif // MOD_TWOW_AUTOBALANCE_SCALING_H
