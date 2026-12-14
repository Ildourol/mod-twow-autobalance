/*
 * Copyright (C) 2018 AzerothCore <http://www.azerothcore.org>
 * Copyright (C) 2012 CVMagic <http://www.trinitycore.org/f/topic/6551-vas-autobalance/>
 * Adapted for TortoiseWoW / Turtle WoW (Vanilla 1.12.1 / client 1.18.1.7272)
 */

#include "AutoBalanceScaling.h"
#include "AutoBalanceClassStatsData.h"
#include "AutoBalanceManager.h"
#include "AutoBalancePresets.h"
#include "Maps/Map.h"
#include "Objects/Creature.h"
#include "Objects/Player.h"
#include "Objects/TemporarySummon.h"
#include "Group/Group.h"
#include "Log.h"
#include <algorithm>
#include <cmath>
#include <limits>
#include <string>
#include <unordered_set>

namespace AutoBalanceScaling
{

static inline CanonicalClassLevelStats GetCanonicalClassStats(uint8 unitClass, uint8 level)
{
    CanonicalClassLevelStats const* table = g_CanonicalClassWarriorStats;
    if (unitClass == 8)
        table = g_CanonicalClassMageStats;
    else if (unitClass == 2)
        table = g_CanonicalClassPaladinStats;

    if (level <= 63)
    {
        uint8 const lvl = static_cast<uint8>(std::max<uint8>(1, level));
        return table[lvl];
    }

    uint32 const extra = static_cast<uint32>(level) - 63u;
    CanonicalClassLevelStats const& s62 = table[62];
    CanonicalClassLevelStats const& s63 = table[63];
    CanonicalClassLevelStats out = s63;

    if (s62.health > 0 && s63.health > 0)
        out.health = static_cast<uint32>(std::round(static_cast<double>(s63.health) *
            std::pow(static_cast<double>(s63.health) / static_cast<double>(s62.health), extra)));
    if (s62.meleeDamage > 0.0f && s63.meleeDamage > 0.0f)
        out.meleeDamage = static_cast<float>(static_cast<double>(s63.meleeDamage) *
            std::pow(static_cast<double>(s63.meleeDamage) / static_cast<double>(s62.meleeDamage), extra));
    if (s62.armor > 0 && s63.armor > 0)
        out.armor = static_cast<uint32>(std::round(static_cast<double>(s63.armor) *
            std::pow(static_cast<double>(s63.armor) / static_cast<double>(s62.armor), extra)));
    if (s62.mana > 0 && s63.mana > 0)
        out.mana = static_cast<uint32>(std::round(static_cast<double>(s63.mana) *
            std::pow(static_cast<double>(s63.mana) / static_cast<double>(s62.mana), extra)));

    return out;
}

float GetClassLevelHealth(uint8 unitClass, uint8 level)
{
    return static_cast<float>(GetCanonicalClassStats(unitClass, level).health);
}

float GetClassLevelDamage(uint8 unitClass, uint8 level)
{
    return GetCanonicalClassStats(unitClass, level).meleeDamage;
}

float GetClassLevelArmor(uint8 unitClass, uint8 level)
{
    return static_cast<float>(GetCanonicalClassStats(unitClass, level).armor);
}

float GetClassLevelMana(uint8 unitClass, uint8 level)
{
    return static_cast<float>(GetCanonicalClassStats(unitClass, level).mana);
}

uint32 GetMapBaseCapacity(Map* map)
{
    if (!map)
        return 5;

    uint32 const mapId = map->GetId();
    uint32 const nativeCap = sAutoBalanceMgr.GetNativeMapCapacity(mapId);

    if (map->IsRaid())
        return nativeCap > 0 ? nativeCap : 40;

    // In Vanilla/vMaNGOS map_template, most 5-player MAP_INSTANCE dungeons (e.g. RFC 389,
    // Deadmines 36) have max_players = 10 to allow 10-player raid-group entry, not as their
    // intended group capacity. Only Blackrock Spire (Map 229, UBRS) is natively 10-player.
    if (mapId == 229)
        return nativeCap > 0 ? nativeCap : 10;

    if (nativeCap > 0 && nativeCap < 5)
        return nativeCap;

    return 5;
}

static uint32 ResolveMapMaxPlayers(Map* map, uint32 activePlayers, bool isRaidGroup)
{
    uint32 const baseCapacity = GetMapBaseCapacity(map);

    // Dynamic Raid Scaling for Dungeons
    if (!map->IsRaid())
    {
        if (sABConfig.IsRaidScalingInDungeonsEnabled() && (isRaidGroup || activePlayers > baseCapacity))
        {
            if (activePlayers > 40 && sABConfig.Is60MEnabled())
                return 60;
            if (activePlayers > 25 && sABConfig.Is40MEnabled())
                return 40;
            if (activePlayers > 20 && sABConfig.Is25MEnabled())
                return 25;
            if (activePlayers > 15 && sABConfig.Is20MEnabled())
                return 20;
            if (activePlayers > 10 && sABConfig.Is15MEnabled())
                return 15;
            if (sABConfig.Is10MEnabled())
                return 10;
            return 5;
        }
        return baseCapacity;
    }

    // Actual Raid Instance: scale to 60 if active players exceed 40
    if (activePlayers > baseCapacity && activePlayers > 40 && sABConfig.Is60MEnabled())
        return 60;

    return baseCapacity;
}

MapScalingContext GetMapScalingContext(Map* map)
{
    if (!map)
        return {};

    uint32 activePlayers = 0;
    bool isRaidGroup = false;
    for (const auto& ref : map->GetPlayers())
    {
        if (Player* p = ref.getSource())
        {
            if (p->IsGameMaster() && !sABConfig.IsCountGameMastersEnabled())
                continue;
            ++activePlayers;
            Group* g = p->GetGroup();
            if (g && g->isRaidGroup())
                isRaidGroup = true;
        }
    }

    uint32 const maxPlayers = ResolveMapMaxPlayers(map, activePlayers, isRaidGroup);
    return {maxPlayers, map->IsRaid() || maxPlayers > 5};
}

uint32 GetMapMaxPlayers(Map* map)
{
    return GetMapScalingContext(map).maxPlayers;
}

bool ShouldMapBeEnabled(Map* map)
{
    if (!map || !map->IsDungeon())
        return false;

    if (!sABConfig.IsGlobalEnabled())
        return false;

    if (sABConfig.IsDungeonDisabled(map->GetId()))
        return false;

    uint32 const maxPlayers = GetMapMaxPlayers(map);
    switch (maxPlayers)
    {
        case 5:
            return sABConfig.Is5MEnabled();
        case 10:
            return sABConfig.Is10MEnabled();
        case 15:
            return sABConfig.Is15MEnabled();
        case 20:
            return sABConfig.Is20MEnabled();
        case 25:
            return sABConfig.Is25MEnabled();
        case 40:
            return sABConfig.Is40MEnabled();
        case 60:
            return sABConfig.Is60MEnabled();
        default:
            return sABConfig.IsOtherNormalEnabled();
    }
}

static bool IsKnownDungeonBossEntry(uint32 entry)
{
    // Verified against local TortoiseWoW/vMaNGOS creature_template: Vanilla 5-player/BRS
    // dungeon bosses use rank=1 (CREATURE_ELITE_ELITE) without CREATURE_FLAG_EXTRA_INSTANCE_BIND
    // and often have empty or EventAI script_name.
    static std::unordered_set<uint32> const kDungeonBossEntries = {
        // Ragefire Chasm (Map 389)
        11517, 11518, 11519, 11520,
        // Deadmines (Map 36)
        639, 642, 643, 644, 645, 646, 647, 1763,
        // Wailing Caverns (Map 43)
        3653, 3654, 3669, 3670, 3671, 3673, 3674, 5775,
        // Shadowfang Keep (Map 33)
        3872, 3886, 3887, 3914, 3927, 4274, 4275, 4278, 4279,
        // Stormwind Stockade (Map 34)
        1663, 1666, 1696, 1716, 1717,
        // Blackfathom Deeps (Map 48)
        4829, 4830, 4831, 4832, 4887, 6243, 12876, 12902,
        // Razorfen Kraul (Map 47)
        4420, 4421, 4422, 4424, 4428, 6168,
        // Gnomeregan (Map 90)
        6228, 6229, 6231, 6235, 7079, 7361, 7800,
        // Scarlet Monastery (Map 189)
        3974, 3975, 3976, 3977, 3983, 4542, 4543, 6487,
        // Razorfen Downs (Map 129)
        7355, 7356, 7357, 7358, 8567,
        // Uldaman (Map 70)
        2748, 4854, 6906, 6910, 7023, 7206, 7228, 7291,
        // Zul'Farrak (Map 209)
        7267, 7271, 7272, 7273, 7274, 7275, 7795, 7796, 7797, 8127,
        // Maraudon (Map 349)
        12201, 12203, 12225, 12236, 12258, 13282, 13596, 13601,
        // Sunken Temple (Map 109)
        5709, 5710, 5712, 5713, 5714, 5715, 5716, 5717, 5719, 5720, 5721, 5722, 8443, 8580,
        // Blackrock Depths (Map 230)
        8923, 8929, 8983, 9016, 9017, 9018, 9019, 9024, 9025, 9027, 9028, 9029, 9030, 9031, 9032, 9033,
        9034, 9035, 9036, 9037, 9038, 9039, 9040, 9041, 9042, 9056, 9156, 9319, 9499, 9502, 9537, 9543, 9938,
        // Blackrock Spire (Map 229)
        9196, 9236, 9237, 9568, 9736, 9816, 10220, 10268, 10339, 10363, 10429, 10430, 10509, 10584, 10596, 10899,
        // Scholomance (Map 289)
        1853, 10433, 10502, 10503, 10504, 10505, 10506, 10507, 10508, 10901, 11261, 11622,
        // Stratholme (Map 329)
        10435, 10436, 10437, 10438, 10439, 10440, 10516, 10558, 10808, 10811, 10812, 10813, 10997, 11032, 11120, 11121,
        // Dire Maul (Map 429)
        11447, 11467, 11486, 11487, 11488, 11489, 11490, 11492, 11496, 11497, 11498, 11501, 14321, 14322,
        14323, 14324, 14325, 14326, 14327, 14354
    };
    return kDungeonBossEntries.find(entry) != kDungeonBossEntries.end();
}

bool IsBoss(Creature* creature)
{
    if (!creature)
        return false;

    CreatureInfo const* cinfo = creature->GetCreatureInfo();
    if (!cinfo)
        return false;

    if (cinfo->rank == CREATURE_ELITE_WORLDBOSS)
        return true;

    if (cinfo->static_flags1 & CREATURE_STATIC_FLAG_RAID_BOSS_MOB)
        return true;

    std::string const scriptName = creature->GetScriptName();
    if (scriptName.rfind("boss_", 0) == 0)
        return true;

    if (IsKnownDungeonBossEntry(creature->GetEntry()))
        return true;

    return false;
}

bool IsCreatureFriendlyToAnyPlayer(Creature* creature, Map* map)
{
    if (!creature || !map)
        return false;

    for (const auto& ref : map->GetPlayers())
    {
        if (Player* player = ref.getSource())
        {
            if (player->IsGameMaster())
                continue;
            if (creature->IsFriendlyTo(player))
                return true;
        }
    }
    return false;
}

bool IsCreatureWithinPlayerDistance(Creature* creature, Map* map, uint32 distance)
{
    if (!creature || !map)
        return false;

    for (const auto& ref : map->GetPlayers())
    {
        if (Player* player = ref.getSource())
        {
            if (player->IsGameMaster())
                continue;
            if (creature->IsWithinDist(player, static_cast<float>(distance)))
                return true;
        }
    }
    return false;
}

bool IsCreatureRelevant(Creature* creature)
{
    if (!creature)
        return false;

    Map* map = creature->GetMap();
    if (!map || !map->IsDungeon())
        return false;

    // Disabled explicitly by creature entry ID
    if (sABConfig.IsCreatureDisabled(creature->GetEntry()))
        return false;

    // Player pets, orphaned pets, friendly-NPC pets, and totems
    if (creature->IsTotem())
        return false;

    if (Unit* owner = creature->GetOwner())
    {
        if (owner->IsPlayer())
            return false;

        if (owner->IsCreature())
        {
            Creature* ownerCreature = static_cast<Creature*>(owner);
            if (IsCreatureFriendlyToAnyPlayer(ownerCreature, map) && !IsBoss(ownerCreature))
                return false;
        }
    }
    else if (creature->IsPet())
    {
        return false;
    }

    CreatureInfo const* cinfo = creature->GetCreatureInfo();
    if (!cinfo)
        return false;

    // Flavor critter check
    if (cinfo->type == CREATURE_TYPE_CRITTER && creature->GetLevel() <= 5 && creature->GetMaxHealth() < 100)
        return false;

    // Temporary summon unwrapping & ownership checks
    if (creature->IsTemporarySummon())
    {
        TemporarySummon* tempSummon = static_cast<TemporarySummon*>(creature);
        Unit* summoner = tempSummon->GetSummoner();
        if (summoner)
        {
            if (summoner->IsPlayer())
            {
                // Player summoned: only scale if hostile to valid party members
                bool hostileToPlayers = false;
                for (const auto& ref : map->GetPlayers())
                {
                    if (Player* player = ref.getSource())
                    {
                        if (!player->IsGameMaster() && player->IsAlive() && creature->IsHostileTo(player))
                        {
                            hostileToPlayers = true;
                            break;
                        }
                    }
                }
                if (!hostileToPlayers)
                    return false;
            }
            else if (summoner->IsCreature())
            {
                Creature* summonerCreature = static_cast<Creature*>(summoner);
                if (IsCreatureFriendlyToAnyPlayer(summonerCreature, map) && !IsBoss(summonerCreature))
                    return false;
            }
        }
    }

    // Multi-wing instance distance check (e.g. Scarlet Monastery Map 189)
    if (sABConfig.HasDistanceCheckOverride(map->GetId()))
    {
        uint32 maxDist = sABConfig.GetDistanceCheckOverride(map->GetId());
        if (!IsCreatureWithinPlayerDistance(creature, map, maxDist))
            return false;
    }

    // Friendly non-boss NPCs (vendors, trainers, questgivers)
    if (!IsBoss(creature))
    {
        if (cinfo->npc_flags & (UNIT_NPC_FLAG_VENDOR | UNIT_NPC_FLAG_TRAINER | UNIT_NPC_FLAG_QUESTGIVER | UNIT_NPC_FLAG_REPAIR))
            return false;

        if (IsCreatureFriendlyToAnyPlayer(creature, map))
            return false;
    }

    return true;
}

AutoBalanceInflectionPointSettings GetInflectionPointSettings(Map* map, bool isBoss, MapScalingContext const& context)
{
    uint32 const mapId = map ? map->GetId() : 0;
    AutoBalanceInflectionPointSettings const* overrideSettings = sABConfig.GetMapInflectionOverride(mapId, isBoss);
    if (overrideSettings)
        return *overrideSettings;

    AutoBalanceInflectionPointSettings settings = context.isRaid
        ? sABConfig.GetRaidInflectionSettings(context.maxPlayers)
        : sABConfig.GetDefaultInflectionSettings();

    if (isBoss)
        settings.value *= settings.bossModifier;

    return settings;
}

AutoBalanceStatModifiers GetStatModifiers(Map* map, Creature* creature, bool isBoss, MapScalingContext const& context)
{
    if (creature)
    {
        AutoBalanceStatModifiers const* cOverride = sABConfig.GetCreatureStatModifierOverride(creature->GetEntry());
        if (cOverride)
            return *cOverride;
    }

    uint32 const mapId = map ? map->GetId() : 0;
    AutoBalanceStatModifiers const* mOverride = sABConfig.GetMapStatModifierOverride(mapId, isBoss);
    if (mOverride)
        return *mOverride;

    if (context.isRaid)
        return sABConfig.GetRaidStatModifiers(context.maxPlayers, isBoss);

    return isBoss ? sABConfig.GetBossStatModifiers() : sABConfig.GetNormalStatModifiers();
}

float GetDefaultMultiplier(uint32 maxPlayers, float adjustedPlayerCount, AutoBalanceInflectionPointSettings const& settings)
{
    if (maxPlayers == 0)
        maxPlayers = 5;

    float const maxP = static_cast<float>(maxPlayers);
    float const inflectionValue = maxP * settings.value;
    float diff = (maxP / 5.0f) * 1.5f;
    if (diff <= 0.0f)
        diff = 1.0f;

    float denom = ((std::tanh((maxP - inflectionValue) / diff) + 1.0f) / 2.0f) *
                  (settings.curveCeiling - settings.curveFloor) + settings.curveFloor;
    if (denom <= 0.0001f)
        denom = 0.0001f;

    float const curveCeilingAdjustment = settings.curveCeiling / denom;

    float defaultMultiplier =
        ((std::tanh((adjustedPlayerCount - inflectionValue) / diff) + 1.0f) / 2.0f) *
        (settings.curveCeiling * curveCeilingAdjustment - settings.curveFloor) + settings.curveFloor;

    if (defaultMultiplier < 0.0001f)
        defaultMultiplier = 0.0001f;

    return defaultMultiplier;
}

static uint8 CalculateBaseScaledLevel(AutoBalanceMapInfo const& mapInfo, uint8 unmodifiedLevel, int levelShift = 0)
{
    bool const presetsOn = sABConfig.IsPresetsEnabled();
    bool const hasFloorCeilOverride = presetsOn && (mapInfo.overrides.dynamicFloorOverride >= 0 || mapInfo.overrides.dynamicCeilingOverride >= 0);
    int const baseLevel = static_cast<int>(unmodifiedLevel);
    int const maxLvl = std::max(60, static_cast<int>(sABConfig.GetPresetsMaxCreatureLevel()));
    if ((!mapInfo.isLevelScalingEnabled && !hasFloorCeilOverride) || mapInfo.levelScalingPlayerLevel == 0)
        return levelShift == 0 ? unmodifiedLevel : static_cast<uint8>(std::max(1, std::min(maxLvl, baseLevel + levelShift)));

    // Translating the reference moves both windows without changing their widths.
    int const playerLevel = static_cast<int>(mapInfo.levelScalingPlayerLevel) + levelShift;

    int const effFloor = (presetsOn && mapInfo.overrides.dynamicFloorOverride >= 0)
        ? static_cast<int>(mapInfo.overrides.dynamicFloorOverride)
        : static_cast<int>(mapInfo.levelScalingDynamicFloor);
    int const effCeiling = (presetsOn && mapInfo.overrides.dynamicCeilingOverride >= 0)
        ? static_cast<int>(mapInfo.overrides.dynamicCeilingOverride)
        : static_cast<int>(mapInfo.levelScalingDynamicCeiling);

    if (!hasFloorCeilOverride)
    {
        float const dungeonLevel = (mapInfo.avgCreatureLevel > 0.0f) ? mapInfo.avgCreatureLevel :
            ((mapInfo.highestCreatureLevel > 0 && mapInfo.lowestCreatureLevel > 0)
                ? static_cast<float>(mapInfo.highestCreatureLevel + mapInfo.lowestCreatureLevel) / 2.0f
                : static_cast<float>(unmodifiedLevel));

        int const skipHigher = static_cast<int>(mapInfo.levelScalingSkipHigherLevels);
        int const skipLower  = static_cast<int>(mapInfo.levelScalingSkipLowerLevels);

        if (skipHigher > 0 && dungeonLevel <= static_cast<float>(playerLevel + skipHigher) &&
            skipLower > 0 && dungeonLevel >= static_cast<float>(playerLevel - skipLower))
        {
            return unmodifiedLevel;
        }
    }

    if (sABConfig.GetLevelScalingMethod() == AUTOBALANCE_SCALING_FIXED && !hasFloorCeilOverride)
        return static_cast<uint8>(std::max(1, std::min(maxLvl, playerLevel)));

    // Dynamic level scaling
    int targetLevel = baseLevel;
    if (mapInfo.highestCreatureLevel > 0)
    {
        int const levelOffset = baseLevel - static_cast<int>(mapInfo.highestCreatureLevel);
        targetLevel = playerLevel + effCeiling + levelOffset;

        int const minLevel = playerLevel - effFloor;
        int const maxLevel = playerLevel + effCeiling;
        targetLevel = std::max(minLevel, std::min(maxLevel, targetLevel));
    }
    else if (hasFloorCeilOverride)
    {
        int const minLevel = playerLevel - effFloor;
        int const maxLevel = playerLevel + effCeiling;
        targetLevel = std::max(minLevel, std::min(maxLevel, baseLevel));
    }
    else
    {
        return unmodifiedLevel;
    }

    int const baseCap = (unmodifiedLevel > 60) ? 63 : 60;
    bool const useNativeCap = sABConfig.GetLevelScalingMethod() == AUTOBALANCE_SCALING_HYBRID &&
        levelShift == 0 && !hasFloorCeilOverride;
    int const effCap = !useNativeCap && (effCeiling > 0 || levelShift > 0)
        ? std::max(baseCap, std::min(maxLvl, playerLevel + effCeiling)) : baseCap;
    return static_cast<uint8>(std::max(1, std::min(effCap, targetLevel)));
}

static void ResolveEffectiveLevelRule(AutoBalanceMapInfo const& mapInfo, bool isBoss, int8& outMode, int16& outVal)
{
    if (!sABConfig.IsPresetsEnabled())
    {
        outMode = AB_LEVEL_MODE_INHERIT;
        outVal = 0;
        return;
    }

    AutoBalancePresetDefinition const preset = sABPresets.GetPresetOrDefault(mapInfo.activePresetId);
    outMode = isBoss ? static_cast<int8>(preset.bossLevelMode) : static_cast<int8>(preset.mobLevelMode);
    outVal  = isBoss ? preset.bossLevelValue : preset.mobLevelValue;

    if (isBoss && mapInfo.overrides.bossLevelMode >= 0)
    {
        outMode = mapInfo.overrides.bossLevelMode;
        outVal  = mapInfo.overrides.bossLevelValue;
    }
    else if (!isBoss && mapInfo.overrides.mobLevelMode >= 0)
    {
        outMode = mapInfo.overrides.mobLevelMode;
        outVal  = mapInfo.overrides.mobLevelValue;
    }
}

uint8 CalculateScaledLevel(Creature* creature, AutoBalanceMapInfo const& mapInfo, uint8 unmodifiedLevel)
{
    return CalculateScaledLevel(creature, mapInfo, unmodifiedLevel, IsBoss(creature));
}

uint8 CalculateScaledLevel(Creature* creature, AutoBalanceMapInfo const& mapInfo, uint8 unmodifiedLevel, bool isBoss)
{
    if (!creature)
        return unmodifiedLevel;

    uint8 const baseScaledLevel = CalculateBaseScaledLevel(mapInfo, unmodifiedLevel);
    if (!sABConfig.IsPresetsEnabled())
        return baseScaledLevel;

    int const maxLvl = std::max(60, static_cast<int>(sABConfig.GetPresetsMaxCreatureLevel()));

    auto const applyRule = [&](int8 mode, int16 val) -> uint8
    {
        if (mode == AB_LEVEL_MODE_INHERIT)
            return baseScaledLevel;

        int target = static_cast<int>(baseScaledLevel);
        if (mode == AB_LEVEL_MODE_OFFSET)
            target = static_cast<int>(baseScaledLevel) + static_cast<int>(val);
        else if (mode == AB_LEVEL_MODE_FIXED)
            target = static_cast<int>(val);
        else if (mode == AB_LEVEL_MODE_PLAYER)
        {
            if (mapInfo.highestPlayerLevel > 0)
                target = std::min(60, static_cast<int>(mapInfo.highestPlayerLevel)) + static_cast<int>(val);
            else
                return baseScaledLevel;
        }

        return static_cast<uint8>(std::max(1, std::min(maxLvl, target)));
    };

    // (1) Explicit per-target mode override takes top priority
    if (isBoss && mapInfo.overrides.bossLevelMode >= 0)
        return applyRule(mapInfo.overrides.bossLevelMode, mapInfo.overrides.bossLevelValue);
    if (!isBoss && mapInfo.overrides.mobLevelMode >= 0)
        return applyRule(mapInfo.overrides.mobLevelMode, mapInfo.overrides.mobLevelValue);

    // (2) Live -3..+3 translation of the automatic level windows.
    if (mapInfo.overrides.levelShift >= -3 && mapInfo.overrides.levelShift <= 3)
        return mapInfo.overrides.levelShift == 0 ? baseScaledLevel :
            CalculateBaseScaledLevel(mapInfo, unmodifiedLevel, mapInfo.overrides.levelShift);

    // (3) Active preset's mob/boss level rule
    AutoBalancePresetDefinition const preset = sABPresets.GetPresetOrDefault(mapInfo.activePresetId);
    int8 const presetMode = isBoss ? static_cast<int8>(preset.bossLevelMode) : static_cast<int8>(preset.mobLevelMode);
    int16 const presetVal = isBoss ? preset.bossLevelValue : preset.mobLevelValue;
    return applyRule(presetMode, presetVal);
}

float GetEffectiveDropRate(AutoBalanceMapInfo const& mapInfo)
{
    if (!sABConfig.IsPresetsEnabled())
        return 1.0f;

    if (mapInfo.overrides.dropRateOverride >= 0.0f)
        return mapInfo.overrides.dropRateOverride;

    return sABPresets.GetPresetOrDefault(mapInfo.activePresetId).dropRateMultiplier;
}

uint32 GetEffectiveExtraBossRolls(AutoBalanceMapInfo const& mapInfo)
{
    if (!sABConfig.IsPresetsEnabled())
        return 0;

    if (mapInfo.overrides.extraBossRollsOverride >= 0)
        return static_cast<uint32>(mapInfo.overrides.extraBossRollsOverride);

    return sABPresets.GetPresetOrDefault(mapInfo.activePresetId).extraBossRolls;
}

uint32 GetEffectiveMinBonusQuality(AutoBalanceMapInfo const& mapInfo)
{
    if (!sABConfig.IsPresetsEnabled())
        return 2;

    return sABPresets.GetPresetOrDefault(mapInfo.activePresetId).minBonusQuality;
}

float GetEffectiveXPMultiplier(AutoBalanceMapInfo const& mapInfo)
{
    if (!sABConfig.IsPresetsEnabled())
        return 1.0f;

    if (mapInfo.overrides.xpOverride >= 0.0f)
        return mapInfo.overrides.xpOverride;

    return sABPresets.GetPresetOrDefault(mapInfo.activePresetId).xpMultiplier;
}

float GetEffectiveGoldMultiplier(AutoBalanceMapInfo const& mapInfo)
{
    if (!sABConfig.IsPresetsEnabled())
        return 1.0f;

    if (mapInfo.overrides.goldOverride >= 0.0f)
        return mapInfo.overrides.goldOverride;

    return sABPresets.GetPresetOrDefault(mapInfo.activePresetId).goldMultiplier;
}

float GetEffectiveRepMultiplier(AutoBalanceMapInfo const& mapInfo)
{
    if (!sABConfig.IsPresetsEnabled())
        return 1.0f;

    if (mapInfo.overrides.repOverride >= 0.0f)
        return mapInfo.overrides.repOverride;

    return sABPresets.GetPresetOrDefault(mapInfo.activePresetId).repMultiplier;
}

void InitializeCreatureBaseData(Creature* creature, AutoBalanceCreatureInfo& cInfo)
{
    if (cInfo.baseData.initialized || !creature)
        return;

    CreatureInfo const* cinfo = creature->GetCreatureInfo();
    if (!cinfo)
        return;

    cInfo.baseData.baseHealth = creature->GetCreateHealth();
    if (cInfo.baseData.baseHealth == 0)
        cInfo.baseData.baseHealth = creature->GetMaxHealth();

    cInfo.baseData.baseMana = creature->GetCreateMana();
    if (cInfo.baseData.baseMana == 0)
        cInfo.baseData.baseMana = creature->GetMaxPower(POWER_MANA);

    CreatureClassLevelStats const* pCLS = creature->GetClassLevelStats();

    cInfo.baseData.baseArmor = creature->GetCreateResistance(SPELL_SCHOOL_NORMAL);
    cInfo.baseData.baseArmorModifier = creature->GetModifierValue(UNIT_MOD_ARMOR, BASE_VALUE);
    cInfo.baseData.baseMinDamage = creature->GetWeaponDamageRange(BASE_ATTACK, MINDAMAGE);
    cInfo.baseData.baseMaxDamage = creature->GetWeaponDamageRange(BASE_ATTACK, MAXDAMAGE);
    if (cInfo.baseData.baseMinDamage <= 0.0f)
        cInfo.baseData.baseMinDamage = creature->GetTemplateMeleeDamage(MINDAMAGE);
    if (cInfo.baseData.baseMaxDamage <= 0.0f)
        cInfo.baseData.baseMaxDamage = creature->GetTemplateMeleeDamage(MAXDAMAGE);

    cInfo.baseData.baseRangedMinDamage = creature->GetWeaponDamageRange(RANGED_ATTACK, MINDAMAGE);
    cInfo.baseData.baseRangedMaxDamage = creature->GetWeaponDamageRange(RANGED_ATTACK, MAXDAMAGE);
    if (pCLS)
    {
        float const rangedAverage = pCLS->ranged_damage * cinfo->damage_multiplier;
        float const rangedVariance = rangedAverage * cinfo->damage_variance;
        if (cInfo.baseData.baseRangedMinDamage <= 0.0f && rangedAverage > 0.0f)
            cInfo.baseData.baseRangedMinDamage = rangedAverage - rangedVariance;
        if (cInfo.baseData.baseRangedMaxDamage <= 0.0f && rangedAverage > 0.0f)
            cInfo.baseData.baseRangedMaxDamage = rangedAverage + rangedVariance;
    }

    cInfo.baseData.baseAttackPower = pCLS ? pCLS->attack_power : static_cast<int32>(creature->GetTotalAttackPowerValue(BASE_ATTACK));

    // Capture each spawn's native rolled level and base stats.
    // Do not reconstruct an assumed historical level from template bounds.
    cInfo.baseData.baseLevel = creature->GetLevel();
    cInfo.baseData.baseGoldMin = cinfo->gold_min;
    cInfo.baseData.baseGoldMax = cinfo->gold_max;
    for (uint8 att = 0; att < MAX_ATTACK; ++att)
        cInfo.baseData.baseAttackTime[att] = creature->GetAttackTime(static_cast<WeaponAttackType>(att));
    cInfo.baseData.baseScale = (creature->GetObjectScale() > 0.0f) ? creature->GetObjectScale() : 1.0f;
    cInfo.baseData.baseRespawnDelay = creature->GetRespawnDelay();
    cInfo.baseData.initialized = true;

    cInfo.unmodifiedLevel = cInfo.baseData.baseLevel;
    cInfo.selectedLevel = cInfo.baseData.baseLevel;
    cInfo.isBoss = IsBoss(creature);
}

void CalculateMultipliers(Map* map, Creature* creature, AutoBalanceMapInfo const& mapInfo,
                          AutoBalanceCreatureInfo& cInfo, MapScalingContext const& context)
{
    if (!creature)
        return;

    InitializeCreatureBaseData(creature, cInfo);

    uint32 const maxPlayers = context.maxPlayers;
    int const forcedCount = sABConfig.GetForcedPlayerCount(creature->GetEntry());
    float effectivePlayers = (forcedCount > 0) ? static_cast<float>(forcedCount) : static_cast<float>(mapInfo.adjustedPlayerCount);
    if (effectivePlayers < 1.0f)
        effectivePlayers = 1.0f;

    AutoBalanceInflectionPointSettings const inflection = GetInflectionPointSettings(map, cInfo.isBoss, context);
    AutoBalanceStatModifiers const statMod = GetStatModifiers(map, creature, cInfo.isBoss, context);

    float const defaultMultiplier = GetDefaultMultiplier(maxPlayers, effectivePlayers, inflection);

    float basePresetHp = 1.0f;
    float basePresetDmg = 1.0f;
    float presetHp = 1.0f;
    float presetDmg = 1.0f;
    float presetMana = 1.0f;
    float presetArmor = 1.0f;
    float presetCC = 1.0f;
    float presetAtkSpd = 1.0f;
    float presetScale = 1.0f;
    float presetRespawn = 1.0f;
    if (sABConfig.IsPresetsEnabled())
    {
        AutoBalancePresetDefinition const preset = sABPresets.GetRankedPresetOrDefault(mapInfo.activePresetId, mapInfo.mythicPlusRank);
        AutoBalanceInstanceOverrides const& ovr = mapInfo.overrides;
        if (cInfo.isBoss)
        {
            basePresetHp  = preset.bossHealth;
            basePresetDmg = preset.bossDamage;
            presetHp      = (ovr.bossHealthOverride >= 0.0f)      ? ovr.bossHealthOverride      : preset.bossHealth;
            presetDmg     = (ovr.bossDamageOverride >= 0.0f)      ? ovr.bossDamageOverride      : preset.bossDamage;
            presetMana    = (ovr.bossManaOverride >= 0.0f)        ? ovr.bossManaOverride        : preset.bossMana;
            presetArmor   = (ovr.bossArmorOverride >= 0.0f)       ? ovr.bossArmorOverride       : preset.bossArmor;
            presetCC      = (ovr.bossCCDurationOverride >= 0.0f)  ? ovr.bossCCDurationOverride  : preset.bossCCDuration;
            presetAtkSpd  = (ovr.bossAttackSpeedOverride >= 0.0f) ? ovr.bossAttackSpeedOverride : preset.bossAttackSpeed;
            presetScale   = (ovr.bossScaleOverride >= 0.0f)       ? ovr.bossScaleOverride       : preset.bossScale;
        }
        else
        {
            basePresetHp  = preset.mobHealth;
            basePresetDmg = preset.mobDamage;
            presetHp      = (ovr.mobHealthOverride >= 0.0f)       ? ovr.mobHealthOverride       : preset.mobHealth;
            presetDmg     = (ovr.mobDamageOverride >= 0.0f)       ? ovr.mobDamageOverride       : preset.mobDamage;
            presetMana    = (ovr.mobManaOverride >= 0.0f)         ? ovr.mobManaOverride         : preset.mobMana;
            presetArmor   = (ovr.mobArmorOverride >= 0.0f)        ? ovr.mobArmorOverride        : preset.mobArmor;
            presetCC      = (ovr.mobCCDurationOverride >= 0.0f)   ? ovr.mobCCDurationOverride   : preset.mobCCDuration;
            presetAtkSpd  = (ovr.mobAttackSpeedOverride >= 0.0f)  ? ovr.mobAttackSpeedOverride  : preset.mobAttackSpeed;
            presetScale   = (ovr.mobScaleOverride >= 0.0f)        ? ovr.mobScaleOverride        : preset.mobScale;
        }
        presetRespawn = (ovr.respawnOverride >= 0.0f) ? ovr.respawnOverride : preset.respawnMultiplier;
    }

    float const baselineDamageMult = std::max(sABConfig.GetMinDamageModifier(), defaultMultiplier * statMod.global * statMod.damage * basePresetDmg);
    float const baselineHealthMult = std::max(sABConfig.GetMinHPModifier(), defaultMultiplier * statMod.global * statMod.health * basePresetHp);

    cInfo.damageMultiplier = std::max(sABConfig.GetMinDamageModifier(), defaultMultiplier * statMod.global * statMod.damage * presetDmg);
    cInfo.healthMultiplier = std::max(sABConfig.GetMinHPModifier(), defaultMultiplier * statMod.global * statMod.health * presetHp);
    cInfo.manaMultiplier   = std::max(sABConfig.GetMinManaModifier(), defaultMultiplier * statMod.global * statMod.mana * presetMana);
    cInfo.armorMultiplier  = statMod.armor == 0.0f
        ? 1.0f : std::max(0.0f, defaultMultiplier * statMod.global * statMod.armor * presetArmor);

    float const baseCC = std::min(sABConfig.GetMaxCCDurationModifier(),
                         std::max(sABConfig.GetMinCCDurationModifier(), defaultMultiplier * statMod.ccduration));
    cInfo.ccDurationMultiplier  = std::max(sABConfig.GetMinCCDurationModifier(), baseCC * presetCC);
    cInfo.attackSpeedMultiplier = sABConfig.IsPresetsScaleAttackSpeed() ? std::max(0.25f, presetAtkSpd) : 1.0f;
    cInfo.visualScaleMultiplier = sABConfig.IsPresetsScaleVisualSize() ? std::max(0.25f, presetScale) : 1.0f;
    cInfo.respawnMultiplier     = sABConfig.IsPresetsScaleRespawn() ? std::max(0.10f, presetRespawn) : 1.0f;

    int8 levelMode = AB_LEVEL_MODE_INHERIT;
    int16 levelVal = 0;
    ResolveEffectiveLevelRule(mapInfo, cInfo.isBoss, levelMode, levelVal);

    bool const hasLevelShift = sABConfig.IsPresetsEnabled() &&
        (mapInfo.overrides.levelShift >= -3 && mapInfo.overrides.levelShift <= 3);
    bool const hasFloorCeilOverride = sABConfig.IsPresetsEnabled() &&
        (mapInfo.overrides.dynamicFloorOverride >= 0 || mapInfo.overrides.dynamicCeilingOverride >= 0);

    float baselineScaledHealth = baselineHealthMult;
    float baselineScaledDamage = baselineDamageMult;

    // Level scaling calculations using authentic Vanilla creature class-level stats
    if ((mapInfo.isLevelScalingEnabled || levelMode != AB_LEVEL_MODE_INHERIT || hasLevelShift || hasFloorCeilOverride) && !cInfo.neverLevelScale)
    {
        cInfo.selectedLevel = CalculateScaledLevel(creature, mapInfo, cInfo.unmodifiedLevel, cInfo.isBoss);
        if (cInfo.unmodifiedLevel > 0 && cInfo.selectedLevel != cInfo.unmodifiedLevel)
        {
            uint8 const origLvl = cInfo.unmodifiedLevel;
            uint8 const newLvl = cInfo.selectedLevel;
            CreatureInfo const* cinfo = creature->GetCreatureInfo();
            uint8 const unitClass = cinfo ? cinfo->unit_class : 1;

            float const origHp = GetClassLevelHealth(unitClass, origLvl);
            float const newHp  = GetClassLevelHealth(unitClass, newLvl);
            float const hpRatio = (origHp > 0.0f) ? (newHp / origHp) : 1.0f;

            float const origDmg = GetClassLevelDamage(unitClass, origLvl);
            float const newDmg  = GetClassLevelDamage(unitClass, newLvl);
            float const dmgRatio = (origDmg > 0.0f) ? (newDmg / origDmg) : 1.0f;

            float const origArmor = GetClassLevelArmor(unitClass, origLvl);
            float const newArmor  = GetClassLevelArmor(unitClass, newLvl);
            float const armorRatio = (origArmor > 0.0f) ? (newArmor / origArmor) : 1.0f;

            float const origMana = GetClassLevelMana(unitClass, origLvl);
            float const newMana  = GetClassLevelMana(unitClass, newLvl);
            float const manaRatio = (origMana > 0.0f) ? (newMana / origMana) : 1.0f;

            cInfo.scaledHealthMultiplier = std::max(sABConfig.GetMinHPModifier(), cInfo.healthMultiplier * hpRatio);
            cInfo.scaledDamageMultiplier = std::max(sABConfig.GetMinDamageModifier(), cInfo.damageMultiplier * dmgRatio);
            cInfo.scaledArmorMultiplier  = statMod.armor == 0.0f
                ? 1.0f : std::max(0.0f, cInfo.armorMultiplier * armorRatio);
            cInfo.scaledManaMultiplier   = (cInfo.baseData.baseMana > 0) ? (cInfo.manaMultiplier * manaRatio) : 0.0f;

            baselineScaledHealth = std::max(sABConfig.GetMinHPModifier(), baselineHealthMult * hpRatio);
            baselineScaledDamage = std::max(sABConfig.GetMinDamageModifier(), baselineDamageMult * dmgRatio);

            if (newLvl > origLvl)
            {
                if (cInfo.scaledHealthMultiplier < cInfo.healthMultiplier)
                    cInfo.scaledHealthMultiplier = cInfo.healthMultiplier;
                if (cInfo.scaledDamageMultiplier < cInfo.damageMultiplier)
                    cInfo.scaledDamageMultiplier = cInfo.damageMultiplier;
                if (baselineScaledHealth < baselineHealthMult)
                    baselineScaledHealth = baselineHealthMult;
                if (baselineScaledDamage < baselineDamageMult)
                    baselineScaledDamage = baselineDamageMult;
            }
        }
        else
        {
            cInfo.selectedLevel = cInfo.unmodifiedLevel;
            cInfo.scaledHealthMultiplier = cInfo.healthMultiplier;
            cInfo.scaledManaMultiplier   = cInfo.manaMultiplier;
            cInfo.scaledArmorMultiplier  = cInfo.armorMultiplier;
            cInfo.scaledDamageMultiplier = cInfo.damageMultiplier;
        }
    }
    else
    {
        cInfo.selectedLevel = cInfo.unmodifiedLevel;
        cInfo.scaledHealthMultiplier = cInfo.healthMultiplier;
        cInfo.scaledManaMultiplier   = cInfo.manaMultiplier;
        cInfo.scaledArmorMultiplier  = cInfo.armorMultiplier;
        cInfo.scaledDamageMultiplier = cInfo.damageMultiplier;
    }

    // Keep dynamic XP/gold rewards independent from live mob/boss stat overrides
    float const avgHealthDamageMultipliers = (baselineScaledHealth + baselineScaledDamage) / 2.0f;
    float const presetXpMult   = GetEffectiveXPMultiplier(mapInfo);
    float const presetGoldMult = GetEffectiveGoldMultiplier(mapInfo);

    if (sABConfig.IsRewardScalingXPEnabled())
    {
        if (sABConfig.GetRewardScalingMethod() == AUTOBALANCE_SCALING_DYNAMIC)
            cInfo.xpModifier = avgHealthDamageMultipliers * sABConfig.GetRewardScalingXPModifier() * presetXpMult;
        else
            cInfo.xpModifier = sABConfig.GetRewardScalingXPModifier() * presetXpMult;
    }
    else
        cInfo.xpModifier = presetXpMult;

    if (sABConfig.IsRewardScalingMoneyEnabled())
    {
        if (sABConfig.GetRewardScalingMethod() == AUTOBALANCE_SCALING_DYNAMIC)
            cInfo.moneyModifier = avgHealthDamageMultipliers * sABConfig.GetRewardScalingMoneyModifier() * presetGoldMult;
        else
            cInfo.moneyModifier = sABConfig.GetRewardScalingMoneyModifier() * presetGoldMult;
    }
    else
        cInfo.moneyModifier = presetGoldMult;

    cInfo.instancePlayerCount = mapInfo.playerCount;
    cInfo.mapConfigTime = mapInfo.mapConfigTime;
    cInfo.isActive = true;
}

void ApplyCreatureStats(Creature* creature, AutoBalanceCreatureInfo const& cInfo)
{
    if (!creature || !cInfo.baseData.initialized)
        return;

    bool const wasAlive = creature->IsAlive();
    float const hpPercent = creature->GetHealthPercent() / 100.0f;
    float const manaPercent = creature->GetPowerPercent(POWER_MANA) / 100.0f;

    if (cInfo.selectedLevel != creature->GetLevel())
        creature->SetLevel(cInfo.selectedLevel);

    uint32 const newMaxHealth = std::max(1u, static_cast<uint32>(std::round(static_cast<float>(cInfo.baseData.baseHealth) * cInfo.scaledHealthMultiplier)));
    uint32 const newMaxMana   = static_cast<uint32>(std::round(static_cast<float>(cInfo.baseData.baseMana) * cInfo.scaledManaMultiplier));
    int32 const newArmor      = static_cast<int32>(std::min<double>(std::numeric_limits<int32>::max(),
        std::round(static_cast<double>(cInfo.baseData.baseArmor) * cInfo.scaledArmorMultiplier)));

    float const newMinDamage  = cInfo.baseData.baseMinDamage * cInfo.scaledDamageMultiplier;
    float const newMaxDamage  = cInfo.baseData.baseMaxDamage * cInfo.scaledDamageMultiplier;
    float const newRangedMinDamage = cInfo.baseData.baseRangedMinDamage * cInfo.scaledDamageMultiplier;
    float const newRangedMaxDamage = cInfo.baseData.baseRangedMaxDamage * cInfo.scaledDamageMultiplier;

    creature->SetMaxHealth(newMaxHealth);
    creature->SetHealth(wasAlive ? std::max(1u, static_cast<uint32>(std::round(static_cast<float>(newMaxHealth) * hpPercent))) : 0u);

    if (cInfo.baseData.baseMana > 0)
    {
        creature->SetMaxPower(POWER_MANA, newMaxMana);
        creature->SetPower(POWER_MANA, static_cast<uint32>(std::round(static_cast<float>(newMaxMana) * manaPercent)));
        creature->SetModifierValue(UNIT_MOD_MANA, BASE_VALUE, static_cast<float>(newMaxMana));
    }

    // SetCreateResistance is protected on Unit; offset UNIT_MOD_ARMOR BASE_VALUE by the armor delta before UpdateArmor.
    creature->SetModifierValue(UNIT_MOD_ARMOR, BASE_VALUE,
        cInfo.baseData.baseArmorModifier + (static_cast<float>(newArmor) - static_cast<float>(cInfo.baseData.baseArmor)));
    creature->UpdateArmor();

    creature->SetModifierValue(UNIT_MOD_HEALTH, BASE_VALUE, static_cast<float>(newMaxHealth));

    creature->SetBaseWeaponDamage(BASE_ATTACK, MINDAMAGE, newMinDamage);
    creature->SetBaseWeaponDamage(BASE_ATTACK, MAXDAMAGE, newMaxDamage);

    creature->SetBaseWeaponDamage(OFF_ATTACK, MINDAMAGE, newMinDamage);
    creature->SetBaseWeaponDamage(OFF_ATTACK, MAXDAMAGE, newMaxDamage);

    creature->SetBaseWeaponDamage(RANGED_ATTACK, MINDAMAGE, newRangedMinDamage);
    creature->SetBaseWeaponDamage(RANGED_ATTACK, MAXDAMAGE, newRangedMaxDamage);

    creature->UpdateDamagePhysical(BASE_ATTACK);
    creature->UpdateDamagePhysical(OFF_ATTACK);
    creature->UpdateDamagePhysical(RANGED_ATTACK);

    if (sABConfig.IsPresetsScaleVisualSize() && cInfo.baseData.baseScale > 0.0f)
    {
        float const targetScale = std::max(0.10f, cInfo.baseData.baseScale * cInfo.visualScaleMultiplier);
        if (std::fabs(creature->GetObjectScale() - targetScale) > 0.001f)
            creature->SetObjectScale(targetScale);
    }

    if (sABConfig.IsPresetsScaleAttackSpeed())
    {
        for (uint8 att = 0; att < MAX_ATTACK; ++att)
        {
            uint32 const baseTime = cInfo.baseData.baseAttackTime[att];
            if (baseTime == 0)
                continue;
            uint32 const targetTime = std::max<uint32>(200u, static_cast<uint32>(std::round(static_cast<float>(baseTime) * cInfo.attackSpeedMultiplier)));
            WeaponAttackType const attackType = static_cast<WeaponAttackType>(att);
            if (creature->GetAttackTime(attackType) != targetTime)
                creature->SetAttackTime(attackType, targetTime, false);
        }
    }

    if (sABConfig.IsPresetsScaleRespawn() && cInfo.baseData.baseRespawnDelay > 0)
    {
        uint32 const targetRespawn = std::max<uint32>(1u, static_cast<uint32>(std::round(static_cast<float>(cInfo.baseData.baseRespawnDelay) * cInfo.respawnMultiplier)));
        if (creature->GetRespawnDelay() != targetRespawn)
            creature->SetRespawnDelay(targetRespawn);
    }
}

void RestoreCreatureStats(Creature* creature, AutoBalanceCreatureInfo& cInfo)
{
    if (!creature || !cInfo.baseData.initialized)
        return;

    bool const wasAlive = creature->IsAlive();
    float const hpPercent = creature->GetHealthPercent() / 100.0f;
    float const manaPercent = creature->GetPowerPercent(POWER_MANA) / 100.0f;

    creature->SetLevel(cInfo.baseData.baseLevel);
    creature->SetMaxHealth(std::max(1u, cInfo.baseData.baseHealth));
    creature->SetHealth(wasAlive ? std::max(1u, static_cast<uint32>(std::round(cInfo.baseData.baseHealth * hpPercent))) : 0u);
    creature->SetModifierValue(UNIT_MOD_HEALTH, BASE_VALUE, static_cast<float>(cInfo.baseData.baseHealth));

    if (cInfo.baseData.baseMana > 0)
    {
        creature->SetMaxPower(POWER_MANA, cInfo.baseData.baseMana);
        creature->SetPower(POWER_MANA, static_cast<uint32>(std::round(cInfo.baseData.baseMana * manaPercent)));
        creature->SetModifierValue(UNIT_MOD_MANA, BASE_VALUE, static_cast<float>(cInfo.baseData.baseMana));
    }

    creature->SetModifierValue(UNIT_MOD_ARMOR, BASE_VALUE, cInfo.baseData.baseArmorModifier);
    creature->UpdateArmor();

    creature->SetBaseWeaponDamage(BASE_ATTACK, MINDAMAGE, cInfo.baseData.baseMinDamage);
    creature->SetBaseWeaponDamage(BASE_ATTACK, MAXDAMAGE, cInfo.baseData.baseMaxDamage);
    creature->SetBaseWeaponDamage(OFF_ATTACK, MINDAMAGE, cInfo.baseData.baseMinDamage);
    creature->SetBaseWeaponDamage(OFF_ATTACK, MAXDAMAGE, cInfo.baseData.baseMaxDamage);
    creature->SetBaseWeaponDamage(RANGED_ATTACK, MINDAMAGE, cInfo.baseData.baseRangedMinDamage);
    creature->SetBaseWeaponDamage(RANGED_ATTACK, MAXDAMAGE, cInfo.baseData.baseRangedMaxDamage);
    creature->UpdateDamagePhysical(BASE_ATTACK);
    creature->UpdateDamagePhysical(OFF_ATTACK);
    creature->UpdateDamagePhysical(RANGED_ATTACK);

    if (cInfo.baseData.baseScale > 0.0f && std::fabs(creature->GetObjectScale() - cInfo.baseData.baseScale) > 0.001f)
        creature->SetObjectScale(cInfo.baseData.baseScale);

    for (uint8 att = 0; att < MAX_ATTACK; ++att)
    {
        uint32 const baseTime = cInfo.baseData.baseAttackTime[att];
        WeaponAttackType const attackType = static_cast<WeaponAttackType>(att);
        if (baseTime > 0 && creature->GetAttackTime(attackType) != baseTime)
            creature->SetAttackTime(attackType, baseTime, false);
    }

    if (cInfo.baseData.baseRespawnDelay > 0 && creature->GetRespawnDelay() != cInfo.baseData.baseRespawnDelay)
        creature->SetRespawnDelay(cInfo.baseData.baseRespawnDelay);

    cInfo.selectedLevel = cInfo.unmodifiedLevel;
    cInfo.damageMultiplier = 1.0f;
    cInfo.scaledDamageMultiplier = 1.0f;
    cInfo.healthMultiplier = 1.0f;
    cInfo.scaledHealthMultiplier = 1.0f;
    cInfo.manaMultiplier = 1.0f;
    cInfo.scaledManaMultiplier = 1.0f;
    cInfo.armorMultiplier = 1.0f;
    cInfo.scaledArmorMultiplier = 1.0f;
    cInfo.ccDurationMultiplier = 1.0f;
    cInfo.attackSpeedMultiplier = 1.0f;
    cInfo.visualScaleMultiplier = 1.0f;
    cInfo.respawnMultiplier = 1.0f;
    cInfo.xpModifier = 1.0f;
    cInfo.moneyModifier = 1.0f;
    cInfo.isActive = false;
}

} // namespace AutoBalanceScaling
