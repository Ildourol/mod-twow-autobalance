/*
 * Copyright (C) 2018 AzerothCore <http://www.azerothcore.org>
 * Copyright (C) 2012 CVMagic <http://www.trinitycore.org/f/topic/6551-vas-autobalance/>
 * Adapted for TortoiseWoW / Turtle WoW (Vanilla 1.12.1 / client 1.18.1.7272)
 */

#include "AutoBalanceManager.h"
#include "AutoBalanceConfig.h"
#include "AutoBalancePresets.h"
#include "AutoBalanceScaling.h"
#include "Maps/Map.h"
#include "Objects/Creature.h"
#include "Objects/Player.h"
#include "Group/Group.h"
#include "Chat/Chat.h"
#include "Database/SQLStorages.h"
#include "ObjectMgr.h"
#include "Log.h"
#include "StringFormat.h"
#include "Message.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <sstream>
#include <vector>

namespace
{
uint8 ClampConfigByte(int value)
{
    return static_cast<uint8>(std::max(0, std::min(255, value)));
}

std::vector<std::string> SplitWireTokens(std::string const& str)
{
    char delim = '|';
    if (str.find(';') != std::string::npos)
        delim = ';';
    else if (str.find('\t') != std::string::npos)
        delim = '\t';

    std::vector<std::string> parts;
    size_t start = 0;
    while (true)
    {
        size_t const pos = str.find(delim, start);
        if (pos == std::string::npos)
        {
            parts.push_back(str.substr(start));
            break;
        }
        parts.push_back(str.substr(start, pos - start));
        start = pos + 1;
    }
    return parts;
}

bool ParseIntStrict(std::string const& s, long& out)
{
    if (s.empty())
        return false;
    char* end = nullptr;
    out = std::strtol(s.c_str(), &end, 10);
    return end != s.c_str() && *end == '\0';
}

bool ParseFloatStrict(std::string const& s, float& out)
{
    if (s.empty())
        return false;
    char* end = nullptr;
    double const val = std::strtod(s.c_str(), &end);
    if (end == s.c_str() || *end != '\0' || !std::isfinite(val))
        return false;
    out = static_cast<float>(val);
    return true;
}

bool ParseModeValuePair(std::string const& token, int8& outMode, int16& outVal, uint8 maxLevel)
{
    size_t const colon = token.find(':');
    if (colon == std::string::npos)
        return false;

    std::string const modeStr = token.substr(0, colon);
    std::string const valStr = token.substr(colon + 1);
    int8 parsedMode = -1;
    if (!AutoBalancePresetRegistry::ParseLevelMode(modeStr, parsedMode, true))
        return false;

    long parsedVal = 0;
    if (!ParseIntStrict(valStr, parsedVal))
        return false;

    if (parsedMode < 0)
    {
        outMode = -1;
        outVal = 0;
        return true;
    }

    outMode = parsedMode;
    if (parsedMode == AB_LEVEL_MODE_FIXED)
        outVal = static_cast<int16>(std::max<long>(1L, std::min<long>(static_cast<long>(maxLevel), parsedVal)));
    else if (parsedMode == AB_LEVEL_MODE_INHERIT)
        outVal = 0;
    else
        outVal = static_cast<int16>(std::max<long>(-50L, std::min<long>(50L, parsedVal)));

    return true;
}

std::string FormatOverrideFloat(float val)
{
    if (val < 0.0f)
        return "-1";
    return AutoBalanceFormatting::StringFormat("{:.2f}", val);
}

std::string FormatOverrideInt(int32 val)
{
    if (val < 0)
        return "-1";
    return AutoBalanceFormatting::StringFormat("{}", val);
}

bool ValidateStatOverrideField(float val, float minVal, float maxVal, char const* label, float& outVal, std::string& outError)
{
    if (!std::isfinite(val))
    {
        outError = AutoBalanceFormatting::StringFormat("{} must be a finite number.", label);
        return false;
    }
    if (val < 0.0f)
    {
        outVal = -1.0f;
        return true;
    }
    if (val < minVal || val > maxVal)
    {
        outError = AutoBalanceFormatting::StringFormat("{} must be between {:.2f} and {:.2f} (or < 0 to inherit).", label, minVal, maxVal);
        return false;
    }
    outVal = val;
    return true;
}

bool ValidateAndNormalizeStatOverrides(AutoBalanceInstanceOverrides const& in, AutoBalanceInstanceOverrides& out, std::string& outError)
{
    struct StatRule
    {
        float inVal;
        float* outPtr;
        float minVal;
        float maxVal;
        char const* label;
    };

    StatRule const rules[] =
    {
        { in.mobHealthOverride,       &out.mobHealthOverride,       0.05f, 20.0f, "Mob Health" },
        { in.mobDamageOverride,       &out.mobDamageOverride,       0.05f, 20.0f, "Mob Damage" },
        { in.mobManaOverride,         &out.mobManaOverride,         0.05f, 20.0f, "Mob Mana" },
        { in.mobArmorOverride,        &out.mobArmorOverride,        0.05f, 20.0f, "Mob Armor" },
        { in.mobCCDurationOverride,   &out.mobCCDurationOverride,   0.10f,  5.0f, "Mob CC Duration" },
        { in.mobAttackSpeedOverride,  &out.mobAttackSpeedOverride,  0.25f,  3.0f, "Mob Attack Interval" },
        { in.mobScaleOverride,        &out.mobScaleOverride,        0.25f,  3.0f, "Mob Visual Scale" },
        { in.bossHealthOverride,      &out.bossHealthOverride,      0.05f, 20.0f, "Boss Health" },
        { in.bossDamageOverride,      &out.bossDamageOverride,      0.05f, 20.0f, "Boss Damage" },
        { in.bossManaOverride,        &out.bossManaOverride,        0.05f, 20.0f, "Boss Mana" },
        { in.bossArmorOverride,       &out.bossArmorOverride,       0.05f, 20.0f, "Boss Armor" },
        { in.bossCCDurationOverride,  &out.bossCCDurationOverride,  0.10f,  5.0f, "Boss CC Duration" },
        { in.bossAttackSpeedOverride, &out.bossAttackSpeedOverride, 0.25f,  3.0f, "Boss Attack Interval" },
        { in.bossScaleOverride,       &out.bossScaleOverride,       0.25f,  3.0f, "Boss Visual Scale" },
        { in.respawnOverride,         &out.respawnOverride,         0.10f, 10.0f, "Respawn Delay" }
    };

    for (StatRule const& rule : rules)
    {
        if (!ValidateStatOverrideField(rule.inVal, rule.minVal, rule.maxVal, rule.label, *rule.outPtr, outError))
            return false;
    }
    return true;
}

bool CopyStatOverrides(AutoBalanceInstanceOverrides const& src, AutoBalanceInstanceOverrides& dst)
{
    bool const changed = dst.mobHealthOverride != src.mobHealthOverride ||
                         dst.mobDamageOverride != src.mobDamageOverride ||
                         dst.mobManaOverride != src.mobManaOverride ||
                         dst.mobArmorOverride != src.mobArmorOverride ||
                         dst.mobCCDurationOverride != src.mobCCDurationOverride ||
                         dst.mobAttackSpeedOverride != src.mobAttackSpeedOverride ||
                         dst.mobScaleOverride != src.mobScaleOverride ||
                         dst.bossHealthOverride != src.bossHealthOverride ||
                         dst.bossDamageOverride != src.bossDamageOverride ||
                         dst.bossManaOverride != src.bossManaOverride ||
                         dst.bossArmorOverride != src.bossArmorOverride ||
                         dst.bossCCDurationOverride != src.bossCCDurationOverride ||
                         dst.bossAttackSpeedOverride != src.bossAttackSpeedOverride ||
                         dst.bossScaleOverride != src.bossScaleOverride ||
                         dst.respawnOverride != src.respawnOverride;
    dst.mobHealthOverride       = src.mobHealthOverride;
    dst.mobDamageOverride       = src.mobDamageOverride;
    dst.mobManaOverride         = src.mobManaOverride;
    dst.mobArmorOverride        = src.mobArmorOverride;
    dst.mobCCDurationOverride   = src.mobCCDurationOverride;
    dst.mobAttackSpeedOverride  = src.mobAttackSpeedOverride;
    dst.mobScaleOverride        = src.mobScaleOverride;
    dst.bossHealthOverride      = src.bossHealthOverride;
    dst.bossDamageOverride      = src.bossDamageOverride;
    dst.bossManaOverride        = src.bossManaOverride;
    dst.bossArmorOverride       = src.bossArmorOverride;
    dst.bossCCDurationOverride  = src.bossCCDurationOverride;
    dst.bossAttackSpeedOverride = src.bossAttackSpeedOverride;
    dst.bossScaleOverride       = src.bossScaleOverride;
    dst.respawnOverride         = src.respawnOverride;
    return changed;
}

bool ParseBoolFlag(std::string const& s, bool& out)
{
    if (s == "0")
    {
        out = false;
        return true;
    }
    if (s == "1")
    {
        out = true;
        return true;
    }
    return false;
}

bool ParseBoostTriplet(std::string const& token, bool& g, bool& x, bool& d)
{
    size_t const c1 = token.find(':');
    if (c1 == std::string::npos)
        return false;
    size_t const c2 = token.find(':', c1 + 1);
    if (c2 == std::string::npos)
        return false;

    return ParseBoolFlag(token.substr(0, c1), g) &&
           ParseBoolFlag(token.substr(c1 + 1, c2 - c1 - 1), x) &&
           ParseBoolFlag(token.substr(c2 + 1), d);
}

int8 ClampLevelShiftValue(long raw)
{
    if (raw == 99)
        return 99;
    if (raw < -3 || raw > 3)
        return static_cast<int8>(std::max(-3L, std::min(3L, raw)));
    return static_cast<int8>(raw);
}

int8 ClampFloorOverride(long raw)
{
    if (raw < 0)
        return -1;
    return static_cast<int8>(std::min(5L, raw));
}

int8 ClampCeilingOverride(long raw)
{
    if (raw < 0)
        return -1;
    return static_cast<int8>(std::min(3L, raw));
}
}

AutoBalanceManager& AutoBalanceManager::Instance()
{
    static AutoBalanceManager instance;
    return instance;
}

uint32 AutoBalanceManager::GetNativeMapCapacity(uint32 mapId) const
{
    auto it = m_nativeMapCapacities.find(mapId);
    if (it != m_nativeMapCapacities.end())
        return it->second;
    return 0;
}

uint64 AutoBalanceManager::GetMapKey(Map* map) const
{
    if (!map)
        return 0;
    return MakeAutoBalanceInstanceKey(map->GetId(), map->GetInstanceId());
}

void AutoBalanceManager::RefreshMapSettings(Map* map, AutoBalanceMapInfo& mapInfo)
{
    if (!map)
        return;

    mapInfo.enabled = AutoBalanceScaling::ShouldMapBeEnabled(map);
    mapInfo.globalConfigTime = sABConfig.GetConfigTimestamp();
    mapInfo.mapConfigTime = std::max(mapInfo.mapConfigTime, mapInfo.globalConfigTime);
    mapInfo.minPlayers = sABConfig.GetMinPlayersForMap(map->GetId(), map->IsRaid());
    if (map->IsRaid())
        mapInfo.minPlayers = std::max<uint8>(mapInfo.minPlayers, sABConfig.GetRaidPlayerLimitMin());
    else
        mapInfo.minPlayers = std::max<uint8>(mapInfo.minPlayers, sABConfig.GetDungeonPlayerLimitMin());
    mapInfo.isLevelScalingEnabled = sABConfig.IsLevelScalingEnabled();

    if (AutoBalanceDynamicLevelSettings const* settings = sABConfig.GetDynamicLevelOverride(map->GetId()))
    {
        mapInfo.levelScalingSkipHigherLevels = ClampConfigByte(settings->skipHigher);
        mapInfo.levelScalingSkipLowerLevels = ClampConfigByte(settings->skipLower);
        mapInfo.levelScalingDynamicCeiling = ClampConfigByte(settings->ceiling);
        mapInfo.levelScalingDynamicFloor = ClampConfigByte(settings->floor);
    }
    else
    {
        mapInfo.levelScalingSkipHigherLevels = sABConfig.GetLevelScalingSkipHigherLevels();
        mapInfo.levelScalingSkipLowerLevels = sABConfig.GetLevelScalingSkipLowerLevels();
        mapInfo.levelScalingDynamicCeiling = sABConfig.GetDynamicLevelCeiling(map->IsRaid());
        mapInfo.levelScalingDynamicFloor = sABConfig.GetDynamicLevelFloor(map->IsRaid());
    }

    if (!sABConfig.IsPresetsEnabled())
        mapInfo.activePresetId = 1;
    else if (!sABPresets.IsValidPresetId(mapInfo.activePresetId))
        mapInfo.activePresetId = sABConfig.GetPresetsDefaultId();

    mapInfo.initialized = true;
}

void AutoBalanceManager::ApplyMemoryMapLimits()
{
    uint32 count = 0;
    for (auto itr = sMapStorage.begin<MapEntry>(); itr < sMapStorage.end<MapEntry>(); ++itr)
    {
        MapEntry* entry = const_cast<MapEntry*>(*itr);
        if (!entry || !entry->IsDungeon())
            continue;

        uint32 const mapId = entry->id;
        uint32 nativeCap = 5;
        auto itNative = m_nativeMapCapacities.find(mapId);
        if (itNative != m_nativeMapCapacities.end())
            nativeCap = itNative->second;

        if (sABConfig.IsGlobalEnabled() && !sABConfig.IsDungeonDisabled(mapId))
        {
            if (entry->IsRaid())
                entry->maxPlayers = sABConfig.GetRaidPlayerLimitMax();
            else
                entry->maxPlayers = sABConfig.GetDungeonPlayerLimitMax();
            ++count;
        }
        else
        {
            // When globally disabled or map explicitly excluded, release module-owned entrance override
            entry->maxPlayers = nativeCap;
        }
    }

    if (sABConfig.IsGlobalEnabled())
    {
        sLog.outString("[AutoBalance] Applied in-memory instance entrance limits to %u dungeons/raids (Dungeons Max: %u, Raids Max: %u).",
            count, sABConfig.GetDungeonPlayerLimitMax(), sABConfig.GetRaidPlayerLimitMax());
    }
}

void AutoBalanceManager::Initialize()
{
    // Capture boot's native map capacities once before applying entrance overrides
    if (!m_nativeCapacitiesCaptured)
    {
        for (auto itr = sMapStorage.begin<MapEntry>(); itr < sMapStorage.end<MapEntry>(); ++itr)
        {
            MapEntry* entry = const_cast<MapEntry*>(*itr);
            if (entry && entry->IsDungeon())
                m_nativeMapCapacities[entry->id] = entry->maxPlayers;
        }
        m_nativeCapacitiesCaptured = true;
    }

    sABConfig.Load();
    ApplyMemoryMapLimits();
}

void AutoBalanceManager::Reload()
{
    sABConfig.Reload();
    ApplyMemoryMapLimits();
    ScheduleAllMapsRefresh();
}

void AutoBalanceManager::ScheduleAllMapsRefresh()
{
    std::vector<MapInfoPtr> maps;
    {
        std::shared_lock<std::shared_mutex> guard(m_lock);
        maps.reserve(m_maps.size());
        for (auto const& pair : m_maps)
            maps.push_back(pair.second);
    }
    for (MapInfoPtr const& info : maps)
    {
        std::lock_guard<std::recursive_mutex> mapGuard(info->stateLock);
        info->configPending = true;
    }
}

AutoBalanceManager::MapInfoPtr AutoBalanceManager::GetMapInfo(Map* map)
{
    if (!map)
        return MapInfoPtr();
    return GetMapInfo(GetMapKey(map));
}

AutoBalanceManager::MapInfoPtr AutoBalanceManager::GetMapInfo(uint64 instanceKey)
{
    std::shared_lock<std::shared_mutex> guard(m_lock);
    auto it = m_maps.find(instanceKey);
    return it != m_maps.end() ? it->second : MapInfoPtr();
}

AutoBalanceManager::MapInfoPtr AutoBalanceManager::GetOrCreateMapInfo(Map* map)
{
    if (!map)
        return MapInfoPtr();

    uint64 const instanceKey = GetMapKey(map);
    if (MapInfoPtr existing = GetMapInfo(instanceKey))
        return existing;

    MapInfoPtr created = std::make_shared<AutoBalanceMapInfo>();
    created->instanceKey = instanceKey;
    created->activePresetId = sABConfig.IsPresetsEnabled() ? sABConfig.GetPresetsDefaultId() : 1;
    created->overrides.boostGold = sABConfig.IsPresetsBoostDefaultGold();
    created->overrides.boostXp   = sABConfig.IsPresetsBoostDefaultXP();
    created->overrides.boostDrop = sABConfig.IsPresetsBoostDefaultDrop();
    RefreshMapSettings(map, *created);

    std::unique_lock<std::shared_mutex> guard(m_lock);
    auto result = m_maps.emplace(instanceKey, created);
    return result.first->second;
}

AutoBalanceManager::CreatureInfoPtr AutoBalanceManager::GetCreatureInfo(Creature* creature)
{
    if (!creature)
        return CreatureInfoPtr();
    return GetCreatureInfo(GetMapKey(creature->GetMap()), creature->GetObjectGuid());
}

AutoBalanceManager::CreatureInfoPtr AutoBalanceManager::GetCreatureInfo(uint64 instanceKey, ObjectGuid guid)
{
    AutoBalanceCreatureKey const key{ instanceKey, guid };
    std::shared_lock<std::shared_mutex> guard(m_lock);
    auto it = m_creatures.find(key);
    return it != m_creatures.end() ? it->second : CreatureInfoPtr();
}

AutoBalanceManager::CreatureInfoPtr AutoBalanceManager::GetOrCreateCreatureInfo(Creature* creature)
{
    if (!creature)
        return CreatureInfoPtr();

    uint64 const instanceKey = GetMapKey(creature->GetMap());
    ObjectGuid const guid = creature->GetObjectGuid();
    AutoBalanceCreatureKey const key{ instanceKey, guid };

    {
        std::shared_lock<std::shared_mutex> guard(m_lock);
        auto it = m_creatures.find(key);
        if (it != m_creatures.end())
        {
            CreatureInfoPtr existing = it->second;
            // Check captured creature identity: if entry doesn't match, GUID was reused for a different creature
            if (existing && existing->entry == creature->GetEntry())
                return existing;
        }
    }

    CreatureInfoPtr created = std::make_shared<AutoBalanceCreatureInfo>();
    created->instanceKey = instanceKey;
    created->entry = creature->GetEntry();

    std::unique_lock<std::shared_mutex> guard(m_lock);
    auto const result = m_creatures.emplace(key, created);
    if (!result.second)
    {
        CreatureInfoPtr& existing = result.first->second;
        if (existing && existing->entry == created->entry)
            return existing;
        existing = created;
    }
    return created;
}

bool AutoBalanceManager::IsMapScaled(Map* map)
{
    if (!map || !map->IsDungeon() || !sABConfig.IsGlobalEnabled())
        return false;

    if (MapInfoPtr info = GetMapInfo(map))
    {
        std::lock_guard<std::recursive_mutex> guard(info->stateLock);
        return info->enabled;
    }

    return AutoBalanceScaling::ShouldMapBeEnabled(map);
}

bool AutoBalanceManager::IsCreatureScaled(Creature* creature)
{
    if (!creature || !sABConfig.IsGlobalEnabled())
        return false;

    if (CreatureInfoPtr cInfo = GetCreatureInfo(creature))
    {
        std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
        return cInfo->isActive;
    }

    return false;
}

void AutoBalanceManager::UpdateMapPlayerCounts(Map* map, AutoBalanceMapInfo& mapInfo, Player const* excludedPlayer)
{
    if (!map)
        return;

    std::lock_guard<std::recursive_mutex> guard(mapInfo.stateLock);

    float effective = 0.0f;
    float weightedLevels = 0.0f;
    float levelWeight = 0.0f;
    bool const hybrid = sABConfig.GetLevelScalingMethod() == AUTOBALANCE_SCALING_HYBRID;
    bool const includeBotsInHybrid = sABConfig.IsHybridIncludeBotsEnabled();
    uint8 count = 0;
    uint8 lowestLvl = 255;
    uint8 highestLvl = 0;
    mapInfo.players.clear();

    for (const auto& ref : map->GetPlayers())
    {
        if (Player* player = ref.getSource())
        {
            if (player == excludedPlayer)
                continue;

            uint8 const level = std::min<uint8>(60, player->GetLevel());
            bool const isBot = (player->GetSession() && player->GetSession()->IsHeadless());
            if (player->IsGameMaster() && !sABConfig.IsCountGameMastersEnabled())
                continue;

            ++count;
            mapInfo.players.insert(player->GetObjectGuid());
            if (level < lowestLvl)
                lowestLvl = level;
            if (level > highestLvl)
                highestLvl = level;

            float const weight = isBot
                ? (sABConfig.IsCountBotsEnabled() ? sABConfig.GetBotWeight() : 0.0f)
                : 1.0f;
            effective += weight;
            if (hybrid && weight > 0.0f && (!isBot || includeBotsInHybrid))
            {
                weightedLevels += level * weight;
                levelWeight += weight;
            }
        }
    }

    if (highestLvl == 0)
    {
        for (const auto& ref : map->GetPlayers())
        {
            if (Player* gm = ref.getSource())
            {
                if (gm != excludedPlayer)
                {
                    uint8 const lvl = std::min<uint8>(60, gm->GetLevel());
                    if (lvl < lowestLvl)
                        lowestLvl = lvl;
                    if (lvl > highestLvl)
                        highestLvl = lvl;
                }
            }
        }
    }

    mapInfo.playerCount = count;
    mapInfo.lowestPlayerLevel = (lowestLvl == 255) ? 0 : lowestLvl;
    mapInfo.highestPlayerLevel = highestLvl;
    mapInfo.levelScalingPlayerLevel = highestLvl;
    if (hybrid)
        mapInfo.levelScalingPlayerLevel = levelWeight > 0.0f
            ? static_cast<uint8>(std::round(weightedLevels / levelWeight)) : 0;

    if (mapInfo.combatLocked && mapInfo.combatLockMinPlayers > 0)
        effective = std::max(effective, static_cast<float>(mapInfo.combatLockMinPlayers));
    effective = std::max(effective, static_cast<float>(mapInfo.minPlayers));

    float adjusted = effective + static_cast<float>(sABConfig.GetPlayerCountDifficultyOffset());
    auto const context = AutoBalanceScaling::GetMapScalingContext(map);
    uint32 const maxPlayers = std::max<uint32>(1, context.maxPlayers);
    mapInfo.maxPlayers = maxPlayers;
    adjusted = std::max(1.0f, std::min(static_cast<float>(maxPlayers), adjusted));
    mapInfo.adjustedPlayerCount = static_cast<uint8>(std::round(adjusted));

    if (sABConfig.IsDebugLoggingEnabled())
    {
        sLog.outString("[AutoBalance] Map %u (%s): %u active player(s) (levels %u-%u, scaling reference %u), effective %.2f -> difficulty %u player(s).",
            map->GetId(), map->GetMapName(), mapInfo.playerCount, mapInfo.lowestPlayerLevel,
            mapInfo.highestPlayerLevel, mapInfo.levelScalingPlayerLevel, effective, static_cast<uint32>(mapInfo.adjustedPlayerCount));
    }

    AutoBalanceInflectionPointSettings const inflection = AutoBalanceScaling::GetInflectionPointSettings(map, false, context);
    AutoBalanceStatModifiers const statMod = AutoBalanceScaling::GetStatModifiers(map, nullptr, false, context);
    float const defaultMult = AutoBalanceScaling::GetDefaultMultiplier(maxPlayers, adjusted, inflection);

    float presetDamage = 1.0f;
    float presetHealth = 1.0f;
    if (sABConfig.IsPresetsEnabled())
    {
        AutoBalancePresetDefinition const preset = sABPresets.GetPresetOrDefault(mapInfo.activePresetId);
        presetDamage = preset.mobDamage;
        presetHealth = preset.mobHealth;
    }

    mapInfo.worldDamageMultiplier = std::max(sABConfig.GetMinDamageModifier(), defaultMult * statMod.global * statMod.damage * presetDamage);
    mapInfo.worldHealthMultiplier = std::max(sABConfig.GetMinHPModifier(), defaultMult * statMod.global * statMod.health * presetHealth);

    if (mapInfo.isLevelScalingEnabled && mapInfo.levelScalingPlayerLevel > 0 && mapInfo.avgCreatureLevel > 0.0f)
    {
        uint8 const origLvl = static_cast<uint8>(std::round(mapInfo.avgCreatureLevel));
        uint8 const newLvl = mapInfo.levelScalingPlayerLevel;
        if (origLvl > 0 && newLvl != origLvl)
        {
            float const origDmg = AutoBalanceScaling::GetClassLevelDamage(1, origLvl);
            float const newDmg = AutoBalanceScaling::GetClassLevelDamage(1, newLvl);
            float const dmgRatio = (origDmg > 0.0f) ? (newDmg / origDmg) : 1.0f;
            mapInfo.scaledWorldDamageMultiplier = std::max(sABConfig.GetMinDamageModifier(), mapInfo.worldDamageMultiplier * dmgRatio);
        }
        else
        {
            mapInfo.scaledWorldDamageMultiplier = mapInfo.worldDamageMultiplier;
        }
    }
    else
    {
        mapInfo.scaledWorldDamageMultiplier = mapInfo.worldDamageMultiplier;
    }
}

void AutoBalanceManager::SendNotification(Map* map, std::string const& message)
{
    if (!map || message.empty())
        return;

    for (const auto& ref : map->GetPlayers())
    {
        if (Player* player = ref.getSource())
        {
            if (player->GetSession() && player->GetSession()->IsHeadless())
                continue;

            ChatHandler(player).SendSysMessage(message.c_str());
        }
    }
}

void AutoBalanceManager::RescaleMapCreatures(Map* map)
{
    if (!map || !map->IsDungeon())
        return;

    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!mapInfo)
        return;

    std::vector<ObjectGuid> allGuids;
    {
        std::lock_guard<std::recursive_mutex> mapGuard(mapInfo->stateLock);
        if (!mapInfo->enabled)
            return;

        allGuids.assign(mapInfo->creatures.begin(), mapInfo->creatures.end());
        allGuids.insert(allGuids.end(), mapInfo->summons.begin(), mapInfo->summons.end());
    }

    uint64 const instanceKey = GetMapKey(map);
    auto const context = AutoBalanceScaling::GetMapScalingContext(map);
    uint32 deferred = 0;
    uint32 rescaled = 0;
    uint32 levelChanges = 0;
    for (ObjectGuid const& guid : allGuids)
    {
        Creature* creature = map->GetCreature(guid);
        if (!creature || !creature->IsAlive())
            continue;

        if (creature->IsInCombat())
        {
            ++deferred;
            continue;
        }

        CreatureInfoPtr cInfo = GetCreatureInfo(instanceKey, guid);
        if (!AutoBalanceScaling::IsCreatureRelevant(creature))
        {
            if (cInfo)
            {
                std::lock_guard<std::recursive_mutex> creatureGuard(cInfo->stateLock);
                AutoBalanceScaling::RestoreCreatureStats(creature, *cInfo);
            }
            continue;
        }

        if (!cInfo)
            cInfo = GetOrCreateCreatureInfo(creature);
        if (!cInfo)
            continue;

        std::lock_guard<std::recursive_mutex> mapGuard(mapInfo->stateLock);
        std::lock_guard<std::recursive_mutex> creatureGuard(cInfo->stateLock);
        uint32 const oldLevel = creature->GetLevel();
        AutoBalanceScaling::CalculateMultipliers(map, creature, *mapInfo, *cInfo, context);
        AutoBalanceScaling::ApplyCreatureStats(creature, *cInfo);
        ++rescaled;
        if (creature->GetLevel() != oldLevel)
            ++levelChanges;
    }

    std::lock_guard<std::recursive_mutex> mapGuard(mapInfo->stateLock);
    mapInfo->pendingRescale = deferred != 0;
    if (sABConfig.IsDebugLoggingEnabled())
        sLog.outString("[AutoBalance] Map %u instance %u: rescaled %u creatures, changed %u levels, deferred %u in combat.",
            map->GetId(), map->GetInstanceId(), rescaled, levelChanges, deferred);
}

void AutoBalanceManager::RestoreMapCreatures(Map* map)
{
    if (!map)
        return;

    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!mapInfo)
        return;

    std::vector<ObjectGuid> allGuids;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        allGuids.assign(mapInfo->creatures.begin(), mapInfo->creatures.end());
        allGuids.insert(allGuids.end(), mapInfo->summons.begin(), mapInfo->summons.end());
    }

    uint64 const instanceKey = GetMapKey(map);
    bool deferred = false;
    for (ObjectGuid const& guid : allGuids)
    {
        Creature* creature = map->GetCreature(guid);
        CreatureInfoPtr cInfo = GetCreatureInfo(instanceKey, guid);
        if (!creature || !cInfo)
            continue;

        if (creature->IsInCombat())
        {
            deferred = true;
            continue;
        }

        std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
        AutoBalanceScaling::RestoreCreatureStats(creature, *cInfo);
    }

    std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
    mapInfo->pendingRestore = deferred;
    if (!deferred)
    {
        mapInfo->combatLocked = false;
        mapInfo->combatLockTripped = false;
        mapInfo->combatLockMinPlayers = 0;
    }
}

void AutoBalanceManager::OnPlayerEnter(Map* map, Player* player)
{
    if (!map || !player)
        return;

    bool const isHeadless = (player->GetSession() && player->GetSession()->IsHeadless());
    if (!map->IsDungeon())
    {
        if (!isHeadless)
            SendStateToPlayer(player);
        return;
    }

    MapInfoPtr mapInfo = GetOrCreateMapInfo(map);
    if (!mapInfo)
        return;

    bool changed = false;
    bool isMapEnabled = false;
    uint8 activePresetId = 1;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!mapInfo->enabled)
        {
            if (!isHeadless)
                SendStateToPlayer(player);
            return;
        }

        isMapEnabled = true;

        if (!isHeadless && !mapInfo->presetInitialized)
        {
            mapInfo->presetInitialized = true;
            if (sABConfig.IsPresetsEnabled())
            {
                AutoBalancePlayerPreference const pref = GetPlayerPresetPreference(player->GetObjectGuid());
                if (sABPresets.IsValidPresetId(pref.presetId) && pref.presetId != mapInfo->activePresetId)
                {
                    mapInfo->activePresetId = pref.presetId;
                    changed = true;
                }
                if (mapInfo->overrides.boostGold != pref.boostGold ||
                    mapInfo->overrides.boostXp != pref.boostXp ||
                    mapInfo->overrides.boostDrop != pref.boostDrop)
                {
                    mapInfo->overrides.boostGold = pref.boostGold;
                    mapInfo->overrides.boostXp   = pref.boostXp;
                    mapInfo->overrides.boostDrop = pref.boostDrop;
                    changed = true;
                }
            }
        }

        uint8 const oldCount = mapInfo->playerCount;
        uint8 const oldAdjusted = mapInfo->adjustedPlayerCount;
        uint8 const oldReference = mapInfo->levelScalingPlayerLevel;
        uint8 const oldHighest = mapInfo->highestPlayerLevel;
        UpdateMapPlayerCounts(map, *mapInfo);
        changed = changed || (mapInfo->playerCount != oldCount) || (mapInfo->adjustedPlayerCount != oldAdjusted) ||
            (mapInfo->levelScalingPlayerLevel != oldReference) || (mapInfo->highestPlayerLevel != oldHighest);
        if (changed)
            mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
        activePresetId = mapInfo->activePresetId;
    }

    if (sABConfig.IsDebugLoggingEnabled())
    {
        sLog.outString("[AutoBalance] Player %s%s entered map %u (%s) - player count: %u, adjusted difficulty: %u, preset: %u.",
            player->GetName(), player->IsGameMaster() ? " (GM)" : "", map->GetId(), map->GetMapName(),
            mapInfo->playerCount, static_cast<uint32>(mapInfo->adjustedPlayerCount), static_cast<uint32>(activePresetId));
    }

    if (changed)
        RescaleMapCreatures(map);

    if (sABConfig.IsPlayerChangeNotifyEnabled())
    {
        uint8 playerCount;
        uint8 adjustedCount;
        {
            std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
            playerCount = mapInfo->playerCount;
            adjustedCount = mapInfo->adjustedPlayerCount;
        }

        auto const context = AutoBalanceScaling::GetMapScalingContext(map);
        uint32 const maxPlayers = context.maxPlayers;
        char const* mapName = map->GetMapName();
        char const* difficulty = context.isRaid ? "Raid" : "Normal";

        for (const auto& ref : map->GetPlayers())
        {
            Player* thisPlayer = ref.getSource();
            if (!thisPlayer || (thisPlayer->GetSession() && thisPlayer->GetSession()->IsHeadless()))
                continue;

            LocaleConstant const loc = thisPlayer->GetSession() ? thisPlayer->GetSession()->GetSessionDbcLocale() : LOCALE_enUS;

            if (thisPlayer == player)
            {
                std::string const welcomeTemplate = ABGetLocaleText(loc, "welcome_to_player");
                std::string const welcomeMsg = AutoBalanceFormatting::StringFormat(
                    welcomeTemplate, mapName, maxPlayers, difficulty, playerCount, adjustedCount);
                ChatHandler(thisPlayer).SendSysMessage(welcomeMsg.c_str());

                if (player->IsGameMaster() && !sABConfig.IsCountGameMastersEnabled())
                {
                    std::string const gmMsg = ABGetLocaleText(loc, "welcome_to_gm");
                    ChatHandler(thisPlayer).SendSysMessage(gmMsg.c_str());
                }
            }
            else
            {
                if (!player->IsGameMaster() || sABConfig.IsCountGameMastersEnabled())
                {
                    std::string const announceTemplate = ABGetLocaleText(loc, "announce_non_gm_entering_instance");
                    std::string const announceMsg = AutoBalanceFormatting::StringFormat(
                        announceTemplate, player->GetName(), playerCount, adjustedCount);
                    ChatHandler(thisPlayer).SendSysMessage(announceMsg.c_str());
                }
            }
        }
    }

    if (isMapEnabled)
    {
        if (!isHeadless)
        {
            SendFullSyncToPlayer(player);
            if (sABConfig.IsPresetsEnabled() && sABConfig.IsPresetsPopupOnEnter())
            {
                std::string dummyReason;
                bool canChange = false;
                {
                    std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
                    canChange = CanPlayerChangePreset(player, map, *mapInfo, dummyReason);
                }
                std::string const cleanName = AutoBalancePresetRegistry::SanitizeWireText(map->GetMapName(), 48);
                std::string const enterPayload = AutoBalanceFormatting::StringFormat("ENTER|{}|{}|{}|{}|{}",
                    map->GetId(), map->GetInstanceId(), cleanName,
                    static_cast<uint32>(activePresetId), canChange ? 1 : 0);
                player->SendAddonMessage("TW_AB", enterPayload);
            }
        }

        if (changed)
        {
            for (const auto& ref : map->GetPlayers())
            {
                Player* other = ref.getSource();
                if (!other || other == player || (other->GetSession() && other->GetSession()->IsHeadless()))
                    continue;
                SendStateToPlayer(other);
            }
        }
    }
}

void AutoBalanceManager::OnPlayerLeave(Map* map, Player* player)
{
    if (!map || !map->IsDungeon() || !player)
        return;

    if (player->IsGameMaster() && !sABConfig.IsCountGameMastersEnabled())
        return;

    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!mapInfo)
        return;

    bool changed = false;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!mapInfo->enabled)
            return;
        uint8 const oldCount = mapInfo->playerCount;
        uint8 const oldAdjusted = mapInfo->adjustedPlayerCount;
        uint8 const oldReference = mapInfo->levelScalingPlayerLevel;
        uint8 const oldHighest = mapInfo->highestPlayerLevel;
        UpdateMapPlayerCounts(map, *mapInfo, player);
        changed = (mapInfo->playerCount != oldCount) || (mapInfo->adjustedPlayerCount != oldAdjusted) ||
            (mapInfo->levelScalingPlayerLevel != oldReference) || (mapInfo->highestPlayerLevel != oldHighest);
        if (changed)
            mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
        // Request post-unlink refresh on the map thread
        mapInfo->playerUnlinkPending = true;
    }

    if (sABConfig.IsDebugLoggingEnabled())
    {
        sLog.outString("[AutoBalance] Player %s left map %u (%s) - remaining players: %u, adjusted difficulty: %u.",
            player->GetName(), map->GetId(), map->GetMapName(),
            mapInfo->playerCount, static_cast<uint32>(mapInfo->adjustedPlayerCount));
    }

    if (changed)
    {
        RescaleMapCreatures(map);
        for (const auto& ref : map->GetPlayers())
        {
            Player* other = ref.getSource();
            if (!other || other == player || (other->GetSession() && other->GetSession()->IsHeadless()))
                continue;
            SendStateToPlayer(other);
        }
    }

    if (sABConfig.IsPlayerChangeNotifyEnabled())
    {
        uint8 playerCount;
        uint8 adjustedCount;
        bool combatLocked;
        {
            std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
            playerCount = mapInfo->playerCount;
            adjustedCount = mapInfo->adjustedPlayerCount;
            combatLocked = mapInfo->combatLocked;
        }

        if (!player->IsGameMaster() && playerCount > 0)
        {
            for (const auto& ref : map->GetPlayers())
            {
                Player* thisPlayer = ref.getSource();
                if (!thisPlayer || thisPlayer == player || (thisPlayer->GetSession() && thisPlayer->GetSession()->IsHeadless()))
                    continue;

                LocaleConstant const loc = thisPlayer->GetSession() ? thisPlayer->GetSession()->GetSessionDbcLocale() : LOCALE_enUS;
                std::string leaveMsg;
                if (combatLocked)
                {
                    std::string const leaveTemplate = ABGetLocaleText(loc, "leaving_instance_combat");
                    leaveMsg = AutoBalanceFormatting::StringFormat(leaveTemplate, player->GetName(), adjustedCount);
                }
                else
                {
                    std::string const leaveTemplate = ABGetLocaleText(loc, "leaving_instance");
                    leaveMsg = AutoBalanceFormatting::StringFormat(leaveTemplate, player->GetName(), playerCount, adjustedCount);
                }

                ChatHandler(thisPlayer).SendSysMessage(leaveMsg.c_str());
            }
        }
    }
}

void AutoBalanceManager::HandlePlayerLevelChanged(Map* map, Player* player)
{
    if (!map || !map->IsDungeon() || !player || !sABConfig.IsLevelScalingEnabled())
        return;

    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!mapInfo)
        return;

    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!mapInfo->enabled)
            return;
        mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
    }

    UpdateMapPlayerCounts(map, *mapInfo);
    RescaleMapCreatures(map);
}

void AutoBalanceManager::OnCreatureAdd(Creature* creature)
{
    if (!creature || !creature->IsAlive())
        return;

    Map* map = creature->GetMap();
    if (!map || !map->IsDungeon() || !AutoBalanceScaling::IsCreatureRelevant(creature))
        return;

    MapInfoPtr mapInfo = GetOrCreateMapInfo(map);
    if (!mapInfo)
        return;

    {
        std::lock_guard<std::recursive_mutex> mapGuard(mapInfo->stateLock);
        if (!mapInfo->enabled)
            return;

        if (mapInfo->playerCount == 0)
            UpdateMapPlayerCounts(map, *mapInfo);

        CreatureInfoPtr cInfo = GetOrCreateCreatureInfo(creature);
        if (!cInfo)
            return;

        std::lock_guard<std::recursive_mutex> creatureGuard(cInfo->stateLock);
        AutoBalanceScaling::InitializeCreatureBaseData(creature, *cInfo);
        uint8 const creatureLevel = cInfo->unmodifiedLevel;

        auto const context = AutoBalanceScaling::GetMapScalingContext(map);
        bool const isTempSummon = creature->IsTemporarySummon();
        if (!isTempSummon)
        {
            bool creatureBoundsChanged = false;
            if (mapInfo->lowestCreatureLevel == 0 || creatureLevel < mapInfo->lowestCreatureLevel)
            {
                mapInfo->lowestCreatureLevel = creatureLevel;
                creatureBoundsChanged = true;
            }
            if (creatureLevel > mapInfo->highestCreatureLevel)
            {
                mapInfo->highestCreatureLevel = creatureLevel;
                creatureBoundsChanged = true;
            }

            float const oldAvg = mapInfo->avgCreatureLevel;
            size_t const prevCount = mapInfo->creatures.size();
            mapInfo->creatures.insert(creature->GetObjectGuid());
            mapInfo->activeCreatureCount = static_cast<uint32>(mapInfo->creatures.size());
            if (mapInfo->creatures.size() > prevCount)
            {
                float const newCount = static_cast<float>(mapInfo->creatures.size());
                mapInfo->avgCreatureLevel = ((oldAvg * static_cast<float>(prevCount)) + static_cast<float>(creatureLevel)) / newCount;

                if (mapInfo->isLevelScalingEnabled && mapInfo->levelScalingPlayerLevel > 0 && mapInfo->avgCreatureLevel > 0.0f)
                {
                    uint8 const origLvl = static_cast<uint8>(std::round(mapInfo->avgCreatureLevel));
                    uint8 const newLvl = mapInfo->levelScalingPlayerLevel;
                    if (origLvl > 0 && newLvl != origLvl)
                    {
                        float const origDmg = AutoBalanceScaling::GetClassLevelDamage(1, origLvl);
                        float const newDmg = AutoBalanceScaling::GetClassLevelDamage(1, newLvl);
                        float const dmgRatio = (origDmg > 0.0f) ? (newDmg / origDmg) : 1.0f;
                        mapInfo->scaledWorldDamageMultiplier = std::max(sABConfig.GetMinDamageModifier(), mapInfo->worldDamageMultiplier * dmgRatio);
                    }
                    else
                    {
                        mapInfo->scaledWorldDamageMultiplier = mapInfo->worldDamageMultiplier;
                    }
                }
            }

            AutoBalanceScaling::CalculateMultipliers(map, creature, *mapInfo, *cInfo, context);
            AutoBalanceScaling::ApplyCreatureStats(creature, *cInfo);

            if (creatureBoundsChanged && sABConfig.IsLevelScalingEnabled() && mapInfo->creatures.size() > 1)
            {
                mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
                mapInfo->creatureRescalePending = true;
            }
        }
        else
        {
            // Summons scale from their own captured native stats without altering map bounds or averages
            cInfo->isTemporarySummon = true;
            mapInfo->summons.insert(creature->GetObjectGuid());
            AutoBalanceScaling::CalculateMultipliers(map, creature, *mapInfo, *cInfo, context);
            AutoBalanceScaling::ApplyCreatureStats(creature, *cInfo);
        }
    }
}

void AutoBalanceManager::OnCreatureRemove(Creature* creature)
{
    if (!creature)
        return;

    uint64 const instanceKey = GetMapKey(creature->GetMap());
    ObjectGuid const guid = creature->GetObjectGuid();

    if (CreatureInfoPtr cInfo = GetCreatureInfo(instanceKey, guid))
    {
        std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
        AutoBalanceScaling::RestoreCreatureStats(creature, *cInfo);
    }

    if (Map* map = creature->GetMap())
    {
        if (MapInfoPtr mapInfo = GetMapInfo(map))
        {
            std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
            mapInfo->creatures.erase(guid);
            mapInfo->summons.erase(guid);
            mapInfo->activeCreatureCount = static_cast<uint32>(mapInfo->creatures.size());
        }
    }

    AutoBalanceCreatureKey const key{ instanceKey, guid };
    std::unique_lock<std::shared_mutex> guard(m_lock);
    m_creatures.erase(key);
}

void AutoBalanceManager::OnCreatureDeath(Creature* creature)
{
    if (!creature)
        return;

    if (CreatureInfoPtr cInfo = GetCreatureInfo(creature))
    {
        std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
        cInfo->wasAliveNowDead = true;
    }

    if (!AutoBalanceScaling::IsBoss(creature))
        return;

    Map* map = creature->GetMap();
    if (!map || !map->IsDungeon())
        return;

    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!mapInfo)
        return;

    uint32 tokenId = 0;
    uint32 tokenCount = 0;
    bool mapEnabled = false;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        mapEnabled = mapInfo->enabled;
        if (mapEnabled)
        {
            if (!mapInfo->anyBossKilled)
            {
                mapInfo->anyBossKilled = true;
                mapInfo->syncStatePending = true;
            }

            if (sABConfig.IsPresetsEnabled())
            {
                AutoBalancePresetDefinition const preset = sABPresets.GetPresetOrDefault(mapInfo->activePresetId);
                tokenId = preset.bonusTokenId;
                if (tokenId == 0)
                    tokenId = map->IsRaid() ? sABConfig.GetRewardRaidToken() : sABConfig.GetRewardDungeonToken();
                tokenCount = preset.bonusTokenCount;
            }
        }
    }

    if (mapEnabled && sABConfig.IsPresetsEnabled() && tokenId > 0 && tokenCount > 0 && creature->HasLootRecipient())
    {
        if (sObjectMgr.GetItemPrototype(tokenId) != nullptr)
        {
            for (const auto& ref : map->GetPlayers())
            {
                Player* player = ref.getSource();
                if (!player || !player->IsInWorld() || player->IsGameMaster())
                    continue;
                if (player->GetSession() && player->GetSession()->IsHeadless())
                    continue;

                player->AddItem(tokenId, tokenCount);
            }
        }
    }
}

void AutoBalanceManager::OnCreatureRespawn(Creature* creature)
{
    if (!creature)
        return;

    if (CreatureInfoPtr cInfo = GetCreatureInfo(creature))
    {
        std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
        cInfo->baseData = CreatureBaseData();
        cInfo->isActive = false;
        cInfo->wasAliveNowDead = false;
    }

    OnCreatureAdd(creature);
}

void AutoBalanceManager::OnMapDestroy(Map* map)
{
    if (!map)
        return;

    uint64 const instanceKey = GetMapKey(map);
    MapInfoPtr mapInfo;
    {
        std::unique_lock<std::shared_mutex> guard(m_lock);
        auto it = m_maps.find(instanceKey);
        if (it == m_maps.end())
            return;
        mapInfo = it->second;
        m_maps.erase(it);
    }

    std::vector<ObjectGuid> allGuids;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        allGuids.assign(mapInfo->creatures.begin(), mapInfo->creatures.end());
        allGuids.insert(allGuids.end(), mapInfo->summons.begin(), mapInfo->summons.end());
        mapInfo->creatures.clear();
        mapInfo->summons.clear();
    }

    std::unique_lock<std::shared_mutex> guard(m_lock);
    for (ObjectGuid const& guid : allGuids)
    {
        AutoBalanceCreatureKey const key{ instanceKey, guid };
        m_creatures.erase(key);
    }
}

void AutoBalanceManager::PerformMapMaintenance(Map* map, AutoBalanceMapInfo& mapInfo)
{
    if (!map)
        return;

    std::vector<ObjectGuid> retiredCreatures;
    std::vector<ObjectGuid> retiredSummons;

    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo.stateLock);
        for (ObjectGuid const& guid : mapInfo.creatures)
        {
            Creature* c = map->GetCreature(guid);
            if (!c || !c->IsInWorld())
                retiredCreatures.push_back(guid);
        }
        for (ObjectGuid const& guid : mapInfo.summons)
        {
            Creature* c = map->GetCreature(guid);
            if (!c || !c->IsInWorld())
                retiredSummons.push_back(guid);
        }

        for (ObjectGuid const& guid : retiredCreatures)
            mapInfo.creatures.erase(guid);
        for (ObjectGuid const& guid : retiredSummons)
            mapInfo.summons.erase(guid);

        mapInfo.activeCreatureCount = static_cast<uint32>(mapInfo.creatures.size());

        if (!retiredCreatures.empty())
        {
            // Recompute base level bounds and average using unmodified creature levels
            uint64 const instanceKey = GetMapKey(map);
            uint8 lowest = 255;
            uint8 highest = 0;
            double sumLevels = 0.0;
            uint32 counted = 0;

            for (ObjectGuid const& guid : mapInfo.creatures)
            {
                Creature* c = map->GetCreature(guid);
                if (c && c->IsAlive())
                {
                    uint8 lvl = c->GetLevel();
                    if (CreatureInfoPtr cInfo = GetCreatureInfo(instanceKey, guid))
                    {
                        std::lock_guard<std::recursive_mutex> cGuard(cInfo->stateLock);
                        if (cInfo->unmodifiedLevel > 0)
                            lvl = cInfo->unmodifiedLevel;
                    }
                    if (lvl < lowest)
                        lowest = lvl;
                    if (lvl > highest)
                        highest = lvl;
                    sumLevels += lvl;
                    ++counted;
                }
            }

            if (counted > 0)
            {
                mapInfo.lowestCreatureLevel = lowest;
                mapInfo.highestCreatureLevel = highest;
                mapInfo.avgCreatureLevel = static_cast<float>(sumLevels / counted);
            }
            else
            {
                mapInfo.lowestCreatureLevel = 0;
                mapInfo.highestCreatureLevel = 0;
                mapInfo.avgCreatureLevel = 0.0f;
            }
        }
    }

    if (!retiredCreatures.empty() || !retiredSummons.empty())
    {
        uint64 const instanceKey = GetMapKey(map);
        std::unique_lock<std::shared_mutex> guard(m_lock);
        for (ObjectGuid const& guid : retiredCreatures)
            m_creatures.erase(AutoBalanceCreatureKey{ instanceKey, guid });
        for (ObjectGuid const& guid : retiredSummons)
            m_creatures.erase(AutoBalanceCreatureKey{ instanceKey, guid });
    }
}

void AutoBalanceManager::OnMapUpdate(Map* map, uint32 diff)
{
    if (!map || !map->IsDungeon())
        return;

    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!mapInfo)
        return;

    bool anyPlayerCombatNow = false;
    for (const auto& ref : map->GetPlayers())
    {
        if (Player* p = ref.getSource())
        {
            if (p->IsInCombat())
            {
                anyPlayerCombatNow = true;
                break;
            }
        }
    }

    bool needsRescale = false;
    bool needsRestore = false;
    bool sendSyncState = false;
    bool sendNotify = false;
    std::string notifyMsg;

    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);

        if (mapInfo->anyPlayerInCombat != anyPlayerCombatNow)
        {
            mapInfo->anyPlayerInCombat = anyPlayerCombatNow;
            mapInfo->syncStatePending = true;
        }

        if (mapInfo->configPending)
        {
            RefreshMapSettings(map, *mapInfo);
            mapInfo->configPending = false;
            mapInfo->playerUnlinkPending = false;
            UpdateMapPlayerCounts(map, *mapInfo);
            needsRescale = mapInfo->enabled;
            needsRestore = !mapInfo->enabled;
            mapInfo->syncStatePending = true;
        }
        else if (mapInfo->playerUnlinkPending)
        {
            mapInfo->playerUnlinkPending = false;
            uint8 const oldCount = mapInfo->playerCount;
            uint8 const oldAdjusted = mapInfo->adjustedPlayerCount;
            uint8 const oldReference = mapInfo->levelScalingPlayerLevel;
            uint8 const oldHighest = mapInfo->highestPlayerLevel;
            UpdateMapPlayerCounts(map, *mapInfo);
            if ((mapInfo->playerCount != oldCount) || (mapInfo->adjustedPlayerCount != oldAdjusted) ||
                (mapInfo->levelScalingPlayerLevel != oldReference) || (mapInfo->highestPlayerLevel != oldHighest))
            {
                mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
                needsRescale = true;
                mapInfo->syncStatePending = true;
            }
        }

        if (mapInfo->creatureRescalePending)
        {
            mapInfo->creatureRescalePending = false;
            needsRescale = needsRescale || mapInfo->enabled;
        }

        if (mapInfo->notifyPending)
        {
            mapInfo->notifyPending = false;
            sendNotify = true;
            notifyMsg.swap(mapInfo->pendingNotifyMessage);
        }

        if (mapInfo->syncStatePending)
        {
            mapInfo->syncStatePending = false;
            sendSyncState = true;
        }

        mapInfo->maintenanceTimer += diff;
        if (mapInfo->maintenanceTimer >= 5000)
        {
            mapInfo->maintenanceTimer = 0;
            PerformMapMaintenance(map, *mapInfo);
        }
    }

    if (needsRescale)
        RescaleMapCreatures(map);
    else if (needsRestore)
        RestoreMapCreatures(map);

    if (sendNotify && !notifyMsg.empty())
        SendNotification(map, notifyMsg);

    if (sendSyncState)
        BroadcastStateToMap(map);
}

void AutoBalanceManager::OnUnitEnterCombat(Unit* unit, Unit* victim)
{
    if (!unit)
        return;

    Map* map = unit->GetMap();
    if (!map || !map->IsDungeon())
        return;

    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!mapInfo)
        return;

    if (unit->IsPlayer() || (victim && victim->IsPlayer()))
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (mapInfo->enabled && !mapInfo->anyPlayerInCombat)
        {
            mapInfo->anyPlayerInCombat = true;
            mapInfo->syncStatePending = true;
        }
    }

    Creature* creature = unit->IsCreature() ? static_cast<Creature*>(unit) :
        (victim && victim->IsCreature() ? static_cast<Creature*>(victim) : nullptr);
    if (!creature || !AutoBalanceScaling::IsBoss(creature))
        return;

    std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
    if (!mapInfo->enabled || mapInfo->combatLocked)
        return;

    mapInfo->combatLocked = true;
    mapInfo->combatLockMinPlayers = mapInfo->playerCount;
    mapInfo->combatLockTripped = true;
    mapInfo->syncStatePending = true;

    if (sABConfig.IsDebugLoggingEnabled())
    {
        sLog.outString("[AutoBalance] Combat lock engaged for boss %u (%s) on map %u (locked at %u players).",
            creature->GetEntry(), creature->GetName(), map->GetId(), static_cast<uint32>(mapInfo->combatLockMinPlayers));
    }
}

void AutoBalanceManager::OnUnitExitCombat(Unit* unit)
{
    if (!unit)
        return;

    Map* map = unit->GetMap();
    if (!map || !map->IsDungeon())
        return;

    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!mapInfo)
        return;

    bool anyInCombat = false;
    for (const auto& ref : map->GetPlayers())
    {
        if (Player* player = ref.getSource())
        {
            if (player->IsInCombat())
            {
                anyInCombat = true;
                break;
            }
        }
    }

    bool shouldRescale = false;
    bool shouldRestore = false;
    bool lockWasTripped = false;
    bool syncState = false;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!mapInfo->enabled || anyInCombat)
            return;

        lockWasTripped = mapInfo->combatLockTripped;
        shouldRescale = mapInfo->combatLockTripped || mapInfo->pendingRescale;
        shouldRestore = mapInfo->pendingRestore;

        if (mapInfo->anyPlayerInCombat || mapInfo->combatLocked)
            syncState = true;

        mapInfo->anyPlayerInCombat = false;
        mapInfo->combatLocked = false;
        mapInfo->combatLockMinPlayers = 0;
        mapInfo->combatLockTripped = false;
        mapInfo->pendingRescale = false;
        mapInfo->pendingRestore = false;
        UpdateMapPlayerCounts(map, *mapInfo);

        if (lockWasTripped && sABConfig.IsDebugLoggingEnabled())
        {
            sLog.outString("[AutoBalance] Combat lock released on map %u (%s).",
                map->GetId(), map->GetMapName());
        }
    }

    if (shouldRescale)
        RescaleMapCreatures(map);
    if (shouldRestore)
        RestoreMapCreatures(map);
    if (syncState)
        BroadcastStateToMap(map);

    if (lockWasTripped && sABConfig.IsPlayerChangeNotifyEnabled())
    {
        for (const auto& ref : map->GetPlayers())
        {
            Player* player = ref.getSource();
            if (!player || (player->GetSession() && player->GetSession()->IsHeadless()))
                continue;

            LocaleConstant const loc = player->GetSession() ? player->GetSession()->GetSessionDbcLocale() : LOCALE_enUS;
            std::string const msg = ABGetLocaleText(loc, "leaving_instance_combat_change");
            ChatHandler(player).SendSysMessage(msg.c_str());
        }
    }
}

void AutoBalanceManager::HandlePlayerLogout(Player* player)
{
    if (!player)
        return;

    std::unique_lock<std::shared_mutex> guard(m_prefsLock);
    m_playerPrefs.erase(player->GetObjectGuid());
}

AutoBalancePlayerPreference AutoBalanceManager::GetPlayerPresetPreference(ObjectGuid guid) const
{
    AutoBalancePlayerPreference out;
    out.presetId  = sABConfig.GetPresetsDefaultId();
    out.boostGold = sABConfig.IsPresetsBoostDefaultGold();
    out.boostXp   = sABConfig.IsPresetsBoostDefaultXP();
    out.boostDrop = sABConfig.IsPresetsBoostDefaultDrop();

    std::shared_lock<std::shared_mutex> guard(m_prefsLock);
    auto it = m_playerPrefs.find(guid);
    if (it != m_playerPrefs.end())
    {
        out = it->second;
        if (!sABPresets.IsValidPresetId(out.presetId))
            out.presetId = sABConfig.GetPresetsDefaultId();
    }
    return out;
}

void AutoBalanceManager::SetPlayerPresetPreference(ObjectGuid guid, AutoBalancePlayerPreference const& pref)
{
    if (!sABPresets.IsValidPresetId(pref.presetId))
        return;

    std::unique_lock<std::shared_mutex> guard(m_prefsLock);
    m_playerPrefs[guid] = pref;
}

bool AutoBalanceManager::IsPlayerGameMaster(Player const* player) const
{
    if (!player)
        return false;
    if (player->IsGameMaster())
        return true;
    return player->GetSession() && player->GetSession()->GetSecurity() >= SEC_MODERATOR;
}

bool AutoBalanceManager::CanPlayerChangePreset(Player const* player, Map* map, AutoBalanceMapInfo const& mapInfo, std::string& outReason) const
{
    if (!sABConfig.IsPresetsEnabled())
    {
        outReason = "Difficulty presets are disabled.";
        return false;
    }

    if (!player || !map || !map->IsDungeon() || !mapInfo.enabled)
    {
        outReason = "You must be inside an AutoBalance-scaled dungeon or raid.";
        return false;
    }

    bool const isGM = IsPlayerGameMaster(player);

    if (!sABConfig.IsPresetsAllowChangeInside() && !isGM)
    {
        outReason = "Changing difficulty inside an instance is disabled. Set your preference before entering.";
        return false;
    }

    if (!sABConfig.IsPresetsAllowInCombat() && (mapInfo.combatLocked || mapInfo.anyPlayerInCombat || player->IsInCombat()))
    {
        outReason = "Cannot change difficulty while combat is in progress.";
        return false;
    }

    if (sABConfig.IsPresetsLockAfterBossKill() && mapInfo.anyBossKilled && !isGM)
    {
        outReason = "Difficulty is locked because a boss has already been defeated in this instance.";
        return false;
    }

    if (sABConfig.IsPresetsLeaderOnlyInGroup() && !isGM)
    {
        if (Group const* group = player->GetGroup())
        {
            bool const allowed = group->isRaidGroup()
                ? (group->IsLeader(player->GetObjectGuid()) || group->IsAssistant(player->GetObjectGuid()))
                : group->IsLeader(player->GetObjectGuid());
            if (!allowed)
            {
                outReason = group->isRaidGroup()
                    ? "Only the raid leader or an assistant can change instance difficulty."
                    : "Only the party leader can change instance difficulty.";
                return false;
            }
        }
    }

    return true;
}

bool AutoBalanceManager::CanPlayerTune(Player const* player, Map* map, AutoBalanceMapInfo const& mapInfo, std::string& outReason) const
{
    if (!CanPlayerChangePreset(player, map, mapInfo, outReason))
        return false;

    if (!sABConfig.IsPresetsAllowCustomOverrides())
    {
        outReason = "Custom difficulty overrides are disabled.";
        return false;
    }

    if (sABConfig.IsPresetsCustomOverridesGMOnly() && !IsPlayerGameMaster(player))
    {
        outReason = "Custom difficulty overrides are restricted to Game Masters.";
        return false;
    }

    return true;
}

bool AutoBalanceManager::RequestSetInstancePreset(Player* player, uint8 presetId, std::string& outMessage)
{
    return RequestSetInstancePreset(player, presetId, false, false, false, false, outMessage);
}

bool AutoBalanceManager::RequestSetInstancePreset(Player* player, uint8 presetId, bool hasBoosts, bool boostGold, bool boostXp, bool boostDrop, std::string& outMessage)
{
    if (!player)
    {
        outMessage = "Invalid player.";
        return false;
    }

    AutoBalancePresetDefinition preset;
    if (!sABPresets.GetPreset(presetId, preset))
    {
        outMessage = "Unknown preset ID.";
        return false;
    }

    Map* map = player->GetMap();
    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        outMessage = "You must be inside an AutoBalance-scaled dungeon or raid.";
        return false;
    }

    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!CanPlayerChangePreset(player, map, *mapInfo, outMessage))
            return false;

        mapInfo->activePresetId = preset.id;
        mapInfo->presetInitialized = true;
        if (hasBoosts && sABConfig.IsPresetsAllowBoostToggles())
        {
            mapInfo->overrides.boostGold = boostGold;
            mapInfo->overrides.boostXp   = boostXp;
            mapInfo->overrides.boostDrop = boostDrop;
        }
        mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
        mapInfo->configPending = true;
        mapInfo->syncStatePending = true;
        if (sABConfig.IsPresetsNotifyOnChange())
        {
            mapInfo->notifyPending = true;
            mapInfo->pendingNotifyMessage = AutoBalanceFormatting::StringFormat(
                "|cffc3dbff [AutoBalance]|r|cffFF8000 {} changed instance difficulty preset to |cff{}{}|r|cffFF8000.|r",
                player->GetName(), preset.colorHex, preset.name);
        }
    }

    outMessage = AutoBalanceFormatting::StringFormat("Difficulty preset set to {}.", preset.name);
    return true;
}

bool AutoBalanceManager::RequestBoostInstance(Player* player, bool boostGold, bool boostXp, bool boostDrop, std::string& outMessage)
{
    if (!player)
    {
        outMessage = "Invalid player.";
        return false;
    }

    Map* map = player->GetMap();
    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        outMessage = "You must be inside an AutoBalance-scaled dungeon or raid.";
        return false;
    }

    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!CanPlayerChangePreset(player, map, *mapInfo, outMessage))
            return false;

        if (!sABConfig.IsPresetsAllowBoostToggles())
        {
            outMessage = "Reward boost toggles are disabled on this server.";
            return false;
        }

        mapInfo->overrides.boostGold = boostGold;
        mapInfo->overrides.boostXp   = boostXp;
        mapInfo->overrides.boostDrop = boostDrop;
        mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
        mapInfo->configPending = true;
        mapInfo->syncStatePending = true;
        if (sABConfig.IsPresetsNotifyOnChange())
        {
            mapInfo->notifyPending = true;
            mapInfo->pendingNotifyMessage = AutoBalanceFormatting::StringFormat(
                "|cffc3dbff [AutoBalance]|r|cffFF8000 {} updated instance boosts (Gold: {}, XP: {}, Drop: {}).|r",
                player->GetName(), boostGold ? "ON" : "OFF", boostXp ? "ON" : "OFF", boostDrop ? "ON" : "OFF");
        }
    }

    outMessage = AutoBalanceFormatting::StringFormat("Boosts updated (Gold: {}, XP: {}, Drop: {}).",
        boostGold ? "ON" : "OFF", boostXp ? "ON" : "OFF", boostDrop ? "ON" : "OFF");
    return true;
}

bool AutoBalanceManager::RequestLevelShiftInstance(Player* player, int8 shift, int8 floorOvr, int8 ceilOvr, bool updateFloorCeil, std::string& outMessage)
{
    if (!player)
    {
        outMessage = "Invalid player.";
        return false;
    }

    Map* map = player->GetMap();
    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        outMessage = "You must be inside an AutoBalance-scaled dungeon or raid.";
        return false;
    }

    int8 const cleanShift = (shift == 99) ? 99 : static_cast<int8>(std::max<int>(-3, std::min<int>(3, shift)));
    int8 const cleanFloor = (floorOvr < 0) ? -1 : static_cast<int8>(std::min<int>(5, floorOvr));
    int8 const cleanCeil  = (ceilOvr < 0) ? -1 : static_cast<int8>(std::min<int>(3, ceilOvr));

    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!CanPlayerChangePreset(player, map, *mapInfo, outMessage))
            return false;

        mapInfo->overrides.levelShift = cleanShift;
        if (updateFloorCeil)
        {
            mapInfo->overrides.dynamicFloorOverride = cleanFloor;
            mapInfo->overrides.dynamicCeilingOverride = cleanCeil;
        }
        mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
        mapInfo->configPending = true;
        mapInfo->syncStatePending = true;
        if (sABConfig.IsPresetsNotifyOnChange())
        {
            mapInfo->notifyPending = true;
            std::string const shiftStr = (cleanShift == 99)
                ? "Preset"
                : AutoBalanceFormatting::StringFormat("{}{}", cleanShift > 0 ? "+" : "", static_cast<int>(cleanShift));
            mapInfo->pendingNotifyMessage = AutoBalanceFormatting::StringFormat(
                "|cffc3dbff [AutoBalance]|r|cffFF8000 {} updated instance level shift to {} (Floor: {}, Ceiling: {}).|r",
                player->GetName(), shiftStr,
                static_cast<int>(mapInfo->overrides.dynamicFloorOverride),
                static_cast<int>(mapInfo->overrides.dynamicCeilingOverride));
        }
    }

    outMessage = "Level shift updated.";
    return true;
}

bool AutoBalanceManager::RequestTuneInstance(Player* player, AutoBalanceInstanceOverrides const& newOverrides, std::string& outMessage)
{
    if (!player)
    {
        outMessage = "Invalid player.";
        return false;
    }

    Map* map = player->GetMap();
    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        outMessage = "You must be inside an AutoBalance-scaled dungeon or raid.";
        return false;
    }

    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!CanPlayerTune(player, map, *mapInfo, outMessage))
            return false;

        // Preserve live mob/boss stat overrides so legacy tune never clobbers them
        AutoBalanceInstanceOverrides merged = newOverrides;
        CopyStatOverrides(mapInfo->overrides, merged);
        mapInfo->overrides = merged;
        mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
        mapInfo->configPending = true;
        mapInfo->syncStatePending = true;
        if (sABConfig.IsPresetsNotifyOnChange())
        {
            mapInfo->notifyPending = true;
            mapInfo->pendingNotifyMessage = AutoBalanceFormatting::StringFormat(
                "|cffc3dbff [AutoBalance]|r|cffFF8000 {} updated custom instance tuning overrides.|r",
                player->GetName());
        }
    }

    outMessage = "Custom instance tuning applied.";
    return true;
}

bool AutoBalanceManager::RequestUpdateStats(Player* player, AutoBalanceInstanceOverrides const& statOverrides, bool hasInstanceGuard, uint32 expectedMapId, uint32 expectedInstanceId, std::string& outMessage)
{
    if (!player)
    {
        outMessage = "Invalid player.";
        return false;
    }

    AutoBalanceInstanceOverrides normalized;
    if (!ValidateAndNormalizeStatOverrides(statOverrides, normalized, outMessage))
        return false;

    Map* map = player->GetMap();
    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        outMessage = "You must be inside an AutoBalance-scaled dungeon or raid.";
        return false;
    }

    if (hasInstanceGuard && (map->GetId() != expectedMapId || map->GetInstanceId() != expectedInstanceId))
    {
        outMessage = "Instance changed; stale stat request ignored.";
        return false;
    }

    bool deferredCombat = false;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!CanPlayerTune(player, map, *mapInfo, outMessage))
            return false;

        if (!CopyStatOverrides(normalized, mapInfo->overrides))
        {
            outMessage = "Live stat overrides are already set to these values.";
            return true;
        }
        deferredCombat = mapInfo->anyPlayerInCombat || mapInfo->combatLocked;
        mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
        mapInfo->creatureRescalePending = true;
        mapInfo->syncStatePending = true;
        if (sABConfig.IsPresetsNotifyOnChange())
        {
            mapInfo->notifyPending = true;
            mapInfo->pendingNotifyMessage = AutoBalanceFormatting::StringFormat(
                "|cffc3dbff [AutoBalance]|r|cffFF8000 {} updated live mob/boss stat overrides.|r",
                player->GetName());
        }
    }

    outMessage = deferredCombat
        ? "Live stat overrides accepted (creatures in combat will rescale out of combat)."
        : "Live stat overrides applied.";
    return true;
}

bool AutoBalanceManager::RequestResetStats(Player* player, bool hasInstanceGuard, uint32 expectedMapId, uint32 expectedInstanceId, std::string& outMessage)
{
    if (!player)
    {
        outMessage = "Invalid player.";
        return false;
    }

    Map* map = player->GetMap();
    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        outMessage = "You must be inside an AutoBalance-scaled dungeon or raid.";
        return false;
    }

    if (hasInstanceGuard && (map->GetId() != expectedMapId || map->GetInstanceId() != expectedInstanceId))
    {
        outMessage = "Instance changed; stale stat reset ignored.";
        return false;
    }

    bool deferredCombat = false;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!CanPlayerTune(player, map, *mapInfo, outMessage))
            return false;

        if (!mapInfo->overrides.HasStatOverrides())
        {
            outMessage = "Live stat overrides already inherit the preset.";
            return true;
        }
        mapInfo->overrides.ResetStatOverrides();
        deferredCombat = mapInfo->anyPlayerInCombat || mapInfo->combatLocked;
        mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
        mapInfo->creatureRescalePending = true;
        mapInfo->syncStatePending = true;
        if (sABConfig.IsPresetsNotifyOnChange())
        {
            mapInfo->notifyPending = true;
            mapInfo->pendingNotifyMessage = AutoBalanceFormatting::StringFormat(
                "|cffc3dbff [AutoBalance]|r|cffFF8000 {} reset live mob/boss stat overrides to preset defaults.|r",
                player->GetName());
        }
    }

    outMessage = deferredCombat
        ? "Live stat overrides reset (creatures in combat will rescale out of combat)."
        : "Live stat overrides reset to preset defaults.";
    return true;
}

bool AutoBalanceManager::RequestResetInstance(Player* player, std::string& outMessage)
{
    if (!player)
    {
        outMessage = "Invalid player.";
        return false;
    }

    Map* map = player->GetMap();
    MapInfoPtr mapInfo = GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        outMessage = "You must be inside an AutoBalance-scaled dungeon or raid.";
        return false;
    }

    uint8 const defId = sABConfig.GetPresetsDefaultId();
    AutoBalancePresetDefinition const defPreset = sABPresets.GetPresetOrDefault(defId);

    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!CanPlayerChangePreset(player, map, *mapInfo, outMessage))
            return false;

        if (mapInfo->overrides.HasAny() && sABConfig.IsPresetsCustomOverridesGMOnly() && !IsPlayerGameMaster(player))
        {
            outMessage = "Only Game Masters can clear GM-only custom overrides.";
            return false;
        }

        mapInfo->overrides = AutoBalanceInstanceOverrides();
        mapInfo->overrides.boostGold = sABConfig.IsPresetsBoostDefaultGold();
        mapInfo->overrides.boostXp   = sABConfig.IsPresetsBoostDefaultXP();
        mapInfo->overrides.boostDrop = sABConfig.IsPresetsBoostDefaultDrop();
        mapInfo->activePresetId = defPreset.id;
        mapInfo->presetInitialized = true;
        mapInfo->mapConfigTime = GetCurrentAutoBalanceConfigTime();
        mapInfo->configPending = true;
        mapInfo->syncStatePending = true;
        if (sABConfig.IsPresetsNotifyOnChange())
        {
            mapInfo->notifyPending = true;
            mapInfo->pendingNotifyMessage = AutoBalanceFormatting::StringFormat(
                "|cffc3dbff [AutoBalance]|r|cffFF8000 {} reset instance difficulty to |cff{}{}|r|cffFF8000.|r",
                player->GetName(), defPreset.colorHex, defPreset.name);
        }
    }

    outMessage = AutoBalanceFormatting::StringFormat("Instance difficulty reset to {}.", defPreset.name);
    return true;
}

void AutoBalanceManager::SendHelloAndPresetsToPlayer(Player* player) const
{
    if (!player || !player->GetSession() || player->GetSession()->IsHeadless())
        return;

    ScalingMethod const method = sABConfig.GetLevelScalingMethod();
    char const* methodName = method == AUTOBALANCE_SCALING_HYBRID ? "hybrid" :
        (method == AUTOBALANCE_SCALING_FIXED ? "fixed" : "dynamic");
    std::string const hello = AutoBalanceFormatting::StringFormat(
        "HELLO|3|{}|{}|{}|{}|{}|0|{}|1|{}|{}|{}",
        sABConfig.IsPresetsEnabled() ? 1 : 0,
        sABConfig.IsPresetsAllowChangeInside() ? 1 : 0,
        (sABConfig.IsPresetsAllowCustomOverrides() && (!sABConfig.IsPresetsCustomOverridesGMOnly() || IsPlayerGameMaster(player))) ? 1 : 0,
        static_cast<uint32>(sABConfig.GetPresetsMaxCreatureLevel()),
        static_cast<uint32>(sABConfig.GetPresetsDefaultId()),
        methodName,
        sABConfig.IsPresetsScaleAttackSpeed() ? 1 : 0,
        sABConfig.IsPresetsScaleVisualSize() ? 1 : 0,
        sABConfig.IsPresetsScaleRespawn() ? 1 : 0);
    player->SendAddonMessage("TW_AB", hello);

    std::vector<AutoBalancePresetDefinition> const presets = sABPresets.GetAllPresets();
    for (AutoBalancePresetDefinition const& p : presets)
    {
        std::string const line = AutoBalanceFormatting::StringFormat(
            "PRESET|{}|{}|{}|{}|{:.2f}|{:.2f}|{:.2f}|{:.2f}|{}:{}|{}:{}|{:.2f}|{}|{:.2f}|{:.2f}|{:.2f}",
            static_cast<uint32>(p.id),
            AutoBalancePresetRegistry::SanitizeWireText(p.key, 24),
            AutoBalancePresetRegistry::SanitizeWireText(p.name, 32),
            AutoBalancePresetRegistry::SanitizeWireText(p.colorHex, 6),
            p.mobHealth, p.mobDamage, p.bossHealth, p.bossDamage,
            static_cast<int>(p.mobLevelMode), static_cast<int>(p.mobLevelValue),
            static_cast<int>(p.bossLevelMode), static_cast<int>(p.bossLevelValue),
            p.dropRateMultiplier, p.extraBossRolls,
            p.xpMultiplier, p.goldMultiplier, p.repMultiplier);
        player->SendAddonMessage("TW_AB", line);
    }

    player->SendAddonMessage("TW_AB", AutoBalanceFormatting::StringFormat("PRESET_END|{}", presets.size()));
}

void AutoBalanceManager::SendStateToPlayer(Player* player)
{
    if (!player || !player->GetSession() || player->GetSession()->IsHeadless())
        return;

    AutoBalancePlayerPreference const pref = GetPlayerPresetPreference(player->GetObjectGuid());
    Map* map = player->GetMap();
    bool inInst = false;
    uint32 mapId = map ? map->GetId() : 0;
    uint32 instId = map ? map->GetInstanceId() : 0;
    std::string mapName = map ? AutoBalancePresetRegistry::SanitizeWireText(map->GetMapName(), 48) : "World";
    if (mapName.empty())
        mapName = "World";

    uint8 activePresetId = sABConfig.GetPresetsDefaultId();
    bool canChange = false;
    bool combatLock = false;
    bool bossKilled = false;
    uint8 players = 0;
    uint32 maxPlayers = 0;
    uint8 adjPlayers = 0;
    AutoBalanceInstanceOverrides ovr;
    ovr.boostGold = pref.boostGold;
    ovr.boostXp   = pref.boostXp;
    ovr.boostDrop = pref.boostDrop;

    if (map && map->IsDungeon())
    {
        if (MapInfoPtr mapInfo = GetMapInfo(map))
        {
            std::string dummyReason;
            std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
            if (mapInfo->enabled)
            {
                inInst = true;
                activePresetId = mapInfo->activePresetId;
                canChange = CanPlayerChangePreset(player, map, *mapInfo, dummyReason);
                combatLock = mapInfo->combatLocked || mapInfo->anyPlayerInCombat;
                bossKilled = mapInfo->anyBossKilled;
                players = mapInfo->playerCount;
                maxPlayers = mapInfo->maxPlayers;
                adjPlayers = mapInfo->adjustedPlayerCount;
                ovr = mapInfo->overrides;
            }
        }
    }

    std::string const state = AutoBalanceFormatting::StringFormat(
        "STATE|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}:{}|{}:{}|{}|{}|{}|{}|{}|{}:{}:{}|{}|{}:{}",
        inInst ? 1 : 0,
        mapId,
        instId,
        mapName,
        static_cast<uint32>(activePresetId),
        static_cast<uint32>(pref.presetId),
        canChange ? 1 : 0,
        combatLock ? 1 : 0,
        bossKilled ? 1 : 0,
        static_cast<uint32>(players),
        maxPlayers,
        static_cast<uint32>(adjPlayers),
        static_cast<int>(ovr.mobLevelMode), static_cast<int>(ovr.mobLevelValue),
        static_cast<int>(ovr.bossLevelMode), static_cast<int>(ovr.bossLevelValue),
        FormatOverrideFloat(ovr.dropRateOverride),
        FormatOverrideInt(ovr.extraBossRollsOverride),
        FormatOverrideFloat(ovr.xpOverride),
        FormatOverrideFloat(ovr.goldOverride),
        FormatOverrideFloat(ovr.repOverride),
        ovr.boostGold ? 1 : 0, ovr.boostXp ? 1 : 0, ovr.boostDrop ? 1 : 0,
        static_cast<int>(ovr.levelShift),
        static_cast<int>(ovr.dynamicFloorOverride), static_cast<int>(ovr.dynamicCeilingOverride));

    player->SendAddonMessage("TW_AB", state);
    SendStatsToPlayer(player);
}

void AutoBalanceManager::SendStatsToPlayer(Player* player)
{
    if (!player || !player->GetSession() || player->GetSession()->IsHeadless())
        return;

    AutoBalancePlayerPreference const pref = GetPlayerPresetPreference(player->GetObjectGuid());
    Map* map = player->GetMap();
    bool inInst = false;
    uint32 const mapId = map ? map->GetId() : 0;
    uint32 const instId = map ? map->GetInstanceId() : 0;
    uint8 activePresetId = pref.presetId;
    bool canTune = false;
    AutoBalanceInstanceOverrides ovr;

    if (map && map->IsDungeon())
    {
        if (MapInfoPtr mapInfo = GetMapInfo(map))
        {
            std::string dummyReason;
            std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
            if (mapInfo->enabled)
            {
                inInst = true;
                activePresetId = mapInfo->activePresetId;
                canTune = CanPlayerTune(player, map, *mapInfo, dummyReason);
                ovr = mapInfo->overrides;
            }
        }
    }

    AutoBalancePresetDefinition const preset = sABPresets.GetPresetOrDefault(activePresetId);
    bool const presetsOn = sABConfig.IsPresetsEnabled();

    auto Eff = [presetsOn](float ovrVal, float presetVal) -> float
    {
        if (!presetsOn)
            return 1.0f;
        return (ovrVal >= 0.0f) ? ovrVal : presetVal;
    };

    std::string const mobOvr = AutoBalanceFormatting::StringFormat("{},{},{},{},{},{},{}",
        FormatOverrideFloat(ovr.mobHealthOverride),
        FormatOverrideFloat(ovr.mobDamageOverride),
        FormatOverrideFloat(ovr.mobManaOverride),
        FormatOverrideFloat(ovr.mobArmorOverride),
        FormatOverrideFloat(ovr.mobCCDurationOverride),
        FormatOverrideFloat(ovr.mobAttackSpeedOverride),
        FormatOverrideFloat(ovr.mobScaleOverride));

    std::string const mobEff = AutoBalanceFormatting::StringFormat("{:.2f},{:.2f},{:.2f},{:.2f},{:.2f},{:.2f},{:.2f}",
        Eff(ovr.mobHealthOverride, preset.mobHealth),
        Eff(ovr.mobDamageOverride, preset.mobDamage),
        Eff(ovr.mobManaOverride, preset.mobMana),
        Eff(ovr.mobArmorOverride, preset.mobArmor),
        Eff(ovr.mobCCDurationOverride, preset.mobCCDuration),
        Eff(ovr.mobAttackSpeedOverride, preset.mobAttackSpeed),
        Eff(ovr.mobScaleOverride, preset.mobScale));

    std::string const bossOvr = AutoBalanceFormatting::StringFormat("{},{},{},{},{},{},{}",
        FormatOverrideFloat(ovr.bossHealthOverride),
        FormatOverrideFloat(ovr.bossDamageOverride),
        FormatOverrideFloat(ovr.bossManaOverride),
        FormatOverrideFloat(ovr.bossArmorOverride),
        FormatOverrideFloat(ovr.bossCCDurationOverride),
        FormatOverrideFloat(ovr.bossAttackSpeedOverride),
        FormatOverrideFloat(ovr.bossScaleOverride));

    std::string const bossEff = AutoBalanceFormatting::StringFormat("{:.2f},{:.2f},{:.2f},{:.2f},{:.2f},{:.2f},{:.2f}",
        Eff(ovr.bossHealthOverride, preset.bossHealth),
        Eff(ovr.bossDamageOverride, preset.bossDamage),
        Eff(ovr.bossManaOverride, preset.bossMana),
        Eff(ovr.bossArmorOverride, preset.bossArmor),
        Eff(ovr.bossCCDurationOverride, preset.bossCCDuration),
        Eff(ovr.bossAttackSpeedOverride, preset.bossAttackSpeed),
        Eff(ovr.bossScaleOverride, preset.bossScale));

    std::string const statsPayload = AutoBalanceFormatting::StringFormat(
        "STATS|{}|{}|{}|{}|{}|{}|{}|{}|{}|{}|{:.2f}",
        inInst ? 1 : 0,
        mapId,
        instId,
        canTune ? 1 : 0,
        static_cast<uint32>(activePresetId),
        mobOvr,
        mobEff,
        bossOvr,
        bossEff,
        FormatOverrideFloat(ovr.respawnOverride),
        Eff(ovr.respawnOverride, preset.respawnMultiplier));

    player->SendAddonMessage("TW_AB", statsPayload);
}

void AutoBalanceManager::SendFullSyncToPlayer(Player* player)
{
    if (!player || !player->GetSession() || player->GetSession()->IsHeadless())
        return;

    if (sABConfig.IsDebugLoggingEnabled())
        sLog.outString("[AutoBalance] Sending TW_AB sync to %s (map %u).", player->GetName(), player->GetMapId());
    SendHelloAndPresetsToPlayer(player);
    SendStateToPlayer(player);
}

void AutoBalanceManager::SendAckToPlayer(Player* player, bool ok, std::string const& action, std::string const& message) const
{
    if (!player || !player->GetSession() || player->GetSession()->IsHeadless())
        return;

    std::string const cleanAction = AutoBalancePresetRegistry::SanitizeWireText(action, 24);
    std::string const cleanMsg = AutoBalancePresetRegistry::SanitizeWireText(message, 140);
    if (sABConfig.IsDebugLoggingEnabled())
        sLog.outString("[AutoBalance] %s for %s (map %u): %s.", cleanAction.c_str(), player->GetName(),
            player->GetMapId(), ok ? "accepted" : cleanMsg.c_str());
    std::string const ack = AutoBalanceFormatting::StringFormat("ACK|{}|{}|{}", ok ? 1 : 0, cleanAction, cleanMsg);
    player->SendAddonMessage("TW_AB", ack);
}

void AutoBalanceManager::BroadcastStateToMap(Map* map)
{
    if (!map)
        return;

    for (const auto& ref : map->GetPlayers())
    {
        Player* player = ref.getSource();
        if (!player || (player->GetSession() && player->GetSession()->IsHeadless()))
            continue;
        SendStateToPlayer(player);
    }
}

void AutoBalanceManager::HandleAddonMessage(Player* player, std::string const& payload)
{
    if (!player || !player->GetSession() || player->GetSession()->IsHeadless())
        return;

    std::vector<std::string> const parts = SplitWireTokens(payload);
    if (parts.empty() || parts[0].empty())
        return;

    std::string const& op = parts[0];
    if (op == "SYNC")
    {
        SendFullSyncToPlayer(player);
        return;
    }

    if (!sABConfig.IsPresetsEnabled())
    {
        SendAckToPlayer(player, false, op, "Difficulty presets are disabled.");
        SendStateToPlayer(player);
        return;
    }

    if (op == "PREF")
    {
        long parsedId = -1;
        if (parts.size() < 2 || !ParseIntStrict(parts[1], parsedId) || parsedId < 0 || parsedId > 255)
        {
            SendAckToPlayer(player, false, "PREF", "Invalid preset ID.");
            return;
        }

        AutoBalancePresetDefinition preset;
        if (!sABPresets.GetPreset(static_cast<uint8>(parsedId), preset))
        {
            SendAckToPlayer(player, false, "PREF", "Unknown preset ID.");
            return;
        }

        AutoBalancePlayerPreference pref = GetPlayerPresetPreference(player->GetObjectGuid());
        pref.presetId = preset.id;
        if (parts.size() >= 5 && sABConfig.IsPresetsAllowBoostToggles())
        {
            bool g = pref.boostGold, x = pref.boostXp, d = pref.boostDrop;
            if (!ParseBoolFlag(parts[2], g) || !ParseBoolFlag(parts[3], x) || !ParseBoolFlag(parts[4], d))
            {
                SendAckToPlayer(player, false, "PREF", "Invalid boost toggle values.");
                return;
            }
            pref.boostGold = g;
            pref.boostXp   = x;
            pref.boostDrop = d;
        }

        SetPlayerPresetPreference(player->GetObjectGuid(), pref);
        SendAckToPlayer(player, true, "PREF", AutoBalanceFormatting::StringFormat("Preferred preset set to {}.", preset.name));
        SendStateToPlayer(player);
        return;
    }

    if (op == "SET")
    {
        long parsedId = -1;
        if (parts.size() < 2 || !ParseIntStrict(parts[1], parsedId) || parsedId < 0 || parsedId > 255)
        {
            SendAckToPlayer(player, false, "SET", "Invalid preset ID.");
            return;
        }

        bool hasBoosts = false;
        bool g = false, x = false, d = false;
        if (parts.size() >= 5)
        {
            if (!ParseBoolFlag(parts[2], g) || !ParseBoolFlag(parts[3], x) || !ParseBoolFlag(parts[4], d))
            {
                SendAckToPlayer(player, false, "SET", "Invalid boost toggle values.");
                return;
            }
            hasBoosts = true;
        }

        std::string msg;
        bool const ok = RequestSetInstancePreset(player, static_cast<uint8>(parsedId), hasBoosts, g, x, d, msg);
        SendAckToPlayer(player, ok, "SET", msg);
        SendStateToPlayer(player);
        return;
    }

    if (op == "BOOST")
    {
        bool g = false, x = false, d = false;
        if (parts.size() < 4 || !ParseBoolFlag(parts[1], g) || !ParseBoolFlag(parts[2], x) || !ParseBoolFlag(parts[3], d))
        {
            SendAckToPlayer(player, false, "BOOST", "Malformed BOOST payload.");
            return;
        }

        std::string msg;
        bool const ok = RequestBoostInstance(player, g, x, d, msg);
        SendAckToPlayer(player, ok, "BOOST", msg);
        SendStateToPlayer(player);
        return;
    }

    if (op == "LEVELSHIFT")
    {
        long shiftRaw = 99;
        if (parts.size() < 2 || !ParseIntStrict(parts[1], shiftRaw))
        {
            SendAckToPlayer(player, false, "LEVELSHIFT", "Invalid level shift value.");
            return;
        }

        int8 const shift = ClampLevelShiftValue(shiftRaw);
        bool updateFloorCeil = false;
        int8 floorOvr = -1;
        int8 ceilOvr = -1;
        if (parts.size() >= 4)
        {
            long fRaw = -1, cRaw = -1;
            if (!ParseIntStrict(parts[2], fRaw) || !ParseIntStrict(parts[3], cRaw))
            {
                SendAckToPlayer(player, false, "LEVELSHIFT", "Invalid floor/ceiling override.");
                return;
            }
            floorOvr = ClampFloorOverride(fRaw);
            ceilOvr  = ClampCeilingOverride(cRaw);
            updateFloorCeil = true;
        }

        std::string msg;
        bool const ok = RequestLevelShiftInstance(player, shift, floorOvr, ceilOvr, updateFloorCeil, msg);
        SendAckToPlayer(player, ok, "LEVELSHIFT", msg);
        SendStateToPlayer(player);
        return;
    }

    if (op == "TUNE")
    {
        if (parts.size() < 8)
        {
            SendAckToPlayer(player, false, "TUNE", "Malformed TUNE payload.");
            return;
        }

        uint8 const maxLevel = sABConfig.GetPresetsMaxCreatureLevel();
        AutoBalanceInstanceOverrides ovr;
        if (Map* map = player->GetMap())
        {
            if (MapInfoPtr mapInfo = GetMapInfo(map))
            {
                std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
                ovr.boostGold = mapInfo->overrides.boostGold;
                ovr.boostXp   = mapInfo->overrides.boostXp;
                ovr.boostDrop = mapInfo->overrides.boostDrop;
                ovr.levelShift = mapInfo->overrides.levelShift;
                ovr.dynamicFloorOverride = mapInfo->overrides.dynamicFloorOverride;
                ovr.dynamicCeilingOverride = mapInfo->overrides.dynamicCeilingOverride;
                CopyStatOverrides(mapInfo->overrides, ovr);
            }
        }

        if (!ParseModeValuePair(parts[1], ovr.mobLevelMode, ovr.mobLevelValue, maxLevel) ||
            !ParseModeValuePair(parts[2], ovr.bossLevelMode, ovr.bossLevelValue, maxLevel))
        {
            SendAckToPlayer(player, false, "TUNE", "Invalid level override.");
            return;
        }

        float dropVal = -1.0f;
        long rollsVal = -1;
        float xpVal = -1.0f;
        float goldVal = -1.0f;
        float repVal = -1.0f;

        if (!ParseFloatStrict(parts[3], dropVal) ||
            !ParseIntStrict(parts[4], rollsVal) ||
            !ParseFloatStrict(parts[5], xpVal) ||
            !ParseFloatStrict(parts[6], goldVal) ||
            !ParseFloatStrict(parts[7], repVal))
        {
            SendAckToPlayer(player, false, "TUNE", "Invalid rate override value.");
            return;
        }

        float const maxDrop = sABConfig.GetPresetsMaxDropRate();
        int32 const maxRolls = static_cast<int32>(sABConfig.GetPresetsMaxExtraBossRolls());
        float const maxReward = sABConfig.GetPresetsMaxRewardMultiplier();

        ovr.dropRateOverride       = (dropVal < 0.0f) ? -1.0f : std::max(0.1f, std::min(maxDrop, dropVal));
        ovr.extraBossRollsOverride = (rollsVal < 0) ? -1 : static_cast<int32>(std::max<long>(0L, std::min<long>(maxRolls, rollsVal)));
        ovr.xpOverride             = (xpVal < 0.0f) ? -1.0f : std::max(0.1f, std::min(maxReward, xpVal));
        ovr.goldOverride           = (goldVal < 0.0f) ? -1.0f : std::max(0.1f, std::min(maxReward, goldVal));
        ovr.repOverride            = (repVal < 0.0f) ? -1.0f : std::max(0.1f, std::min(maxReward, repVal));

        if (parts.size() >= 9 && !parts[8].empty())
        {
            bool g = ovr.boostGold, x = ovr.boostXp, d = ovr.boostDrop;
            if (!ParseBoostTriplet(parts[8], g, x, d))
            {
                SendAckToPlayer(player, false, "TUNE", "Invalid boost triplet in TUNE.");
                return;
            }
            if (sABConfig.IsPresetsAllowBoostToggles())
            {
                ovr.boostGold = g;
                ovr.boostXp   = x;
                ovr.boostDrop = d;
            }
        }

        if (parts.size() >= 10 && !parts[9].empty())
        {
            long shiftRaw = 99;
            if (!ParseIntStrict(parts[9], shiftRaw))
            {
                SendAckToPlayer(player, false, "TUNE", "Invalid level shift in TUNE.");
                return;
            }
            ovr.levelShift = ClampLevelShiftValue(shiftRaw);
        }

        if (parts.size() >= 11 && !parts[10].empty())
        {
            size_t const colon = parts[10].find(':');
            long fRaw = -1, cRaw = -1;
            if (colon == std::string::npos ||
                !ParseIntStrict(parts[10].substr(0, colon), fRaw) ||
                !ParseIntStrict(parts[10].substr(colon + 1), cRaw))
            {
                SendAckToPlayer(player, false, "TUNE", "Invalid floor/ceiling in TUNE.");
                return;
            }
            ovr.dynamicFloorOverride = ClampFloorOverride(fRaw);
            ovr.dynamicCeilingOverride = ClampCeilingOverride(cRaw);
        }

        std::string msg;
        bool const ok = RequestTuneInstance(player, ovr, msg);
        SendAckToPlayer(player, ok, "TUNE", msg);
        SendStateToPlayer(player);
        return;
    }

    if (op == "RESET")
    {
        std::string msg;
        bool const ok = RequestResetInstance(player, msg);
        SendAckToPlayer(player, ok, "RESET", msg);
        SendStateToPlayer(player);
        return;
    }

    SendAckToPlayer(player, false, op, "Unsupported addon command.");
}
