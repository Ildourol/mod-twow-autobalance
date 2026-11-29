/*
 * Copyright (C) 2018 AzerothCore <http://www.azerothcore.org>
 * Copyright (C) 2012 CVMagic <http://www.trinitycore.org/f/topic/6551-vas-autobalance/>
 * Adapted for TortoiseWoW / Turtle WoW (Vanilla 1.12.1)
 */

#include "AutoBalanceCommands.h"
#include "AutoBalanceManager.h"
#include "AutoBalanceConfig.h"
#include "AutoBalancePresets.h"
#include "AutoBalanceScaling.h"
#include "Chat/Chat.h"
#include "Maps/Map.h"
#include "Objects/Player.h"
#include "Objects/Creature.h"
#include "WorldSession.h"
#include "World.h"
#include "StringFormat.h"
#include <algorithm>
#include <cctype>
#include <cerrno>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <sstream>

namespace
{
std::string NextWord(std::string& rest)
{
    size_t const b = rest.find_first_not_of(" \t\r\n");
    if (b == std::string::npos)
    {
        rest.clear();
        return std::string();
    }
    size_t const e = rest.find_first_of(" \t\r\n", b);
    std::string const word = rest.substr(b, e == std::string::npos ? std::string::npos : e - b);
    rest = e == std::string::npos ? std::string() : rest.substr(e + 1);
    return word;
}

std::string ToLowerCmd(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c)
    {
        return static_cast<char>(std::tolower(c));
    });
    return s;
}

bool ParseStrictInt(std::string const& s, long& out)
{
    if (s.empty())
        return false;
    errno = 0;
    char* end = nullptr;
    out = std::strtol(s.c_str(), &end, 10);
    return errno == 0 && end != s.c_str() && *end == '\0';
}

bool ParseStrictFloat(std::string const& s, float& out)
{
    if (s.empty())
        return false;
    errno = 0;
    char* end = nullptr;
    double const val = std::strtod(s.c_str(), &end);
    if (errno != 0 || end == s.c_str() || *end != '\0' || !std::isfinite(val))
        return false;
    out = static_cast<float>(val);
    return true;
}

bool ParseCmdBool(std::string const& s, bool& out)
{
    std::string const lower = ToLowerCmd(s);
    if (lower == "1" || lower == "on" || lower == "true")
    {
        out = true;
        return true;
    }
    if (lower == "0" || lower == "off" || lower == "false")
    {
        out = false;
        return true;
    }
    return false;
}

bool ParseCmdBoostTriplet(std::string const& token, bool& g, bool& x, bool& d)
{
    size_t const c1 = token.find(':');
    if (c1 == std::string::npos)
        return false;
    size_t const c2 = token.find(':', c1 + 1);
    if (c2 == std::string::npos)
        return false;

    return ParseCmdBool(token.substr(0, c1), g) &&
           ParseCmdBool(token.substr(c1 + 1, c2 - c1 - 1), x) &&
           ParseCmdBool(token.substr(c2 + 1), d);
}

bool ParseCmdModeVal(std::string const& token, int8& outMode, int16& outVal, uint8 maxLevel)
{
    size_t const colon = token.find(':');
    if (colon == std::string::npos)
        return false;

    int8 parsedMode = -1;
    if (!AutoBalancePresetRegistry::ParseLevelMode(token.substr(0, colon), parsedMode, true))
        return false;

    long rawVal = 0;
    if (!ParseStrictInt(token.substr(colon + 1), rawVal))
        return false;

    if (parsedMode < 0)
    {
        outMode = -1;
        outVal = 0;
        return true;
    }

    outMode = parsedMode;
    if (parsedMode == AB_LEVEL_MODE_FIXED)
        outVal = static_cast<int16>(std::max<long>(1L, std::min<long>(static_cast<long>(maxLevel), rawVal)));
    else if (parsedMode == AB_LEVEL_MODE_INHERIT)
        outVal = 0;
    else
        outVal = static_cast<int16>(std::max<long>(-50L, std::min<long>(50L, rawVal)));

    return true;
}

bool ParseStatSeptuple(std::string const& token, float (&outVals)[7])
{
    size_t start = 0;
    for (int i = 0; i < 7; ++i)
    {
        size_t const comma = token.find(',', start);
        if (i < 6 && comma == std::string::npos)
            return false;
        if (i == 6 && comma != std::string::npos)
            return false;
        std::string const part = (i < 6) ? token.substr(start, comma - start) : token.substr(start);
        if (!ParseStrictFloat(part, outVals[i]))
            return false;
        if (i < 6)
            start = comma + 1;
    }
    return true;
}

bool ParseInstanceGuardToken(std::string const& token, uint32& outMapId, uint32& outInstId)
{
    size_t const colon = token.find(':');
    if (colon == std::string::npos)
        return false;
    long m = -1;
    long inst = -1;
    if (!ParseStrictInt(token.substr(0, colon), m) || !ParseStrictInt(token.substr(colon + 1), inst))
        return false;
    if (m < 0 || inst < 0)
        return false;
    outMapId = static_cast<uint32>(m);
    outInstId = static_cast<uint32>(inst);
    return true;
}
}

AutoBalanceCommandScript::AutoBalanceCommandScript()
    : AllCommandScript("AutoBalanceCommandScript")
{
}

bool AutoBalanceCommandScript::CanExecuteCommand(ChatHandler* handler, char const* cmd, char const* argsIn)
{
    if (!handler || !cmd)
        return true;

    if (strcmp(cmd, "ab") != 0 && strcmp(cmd, "autobalance") != 0)
        return true;

    std::string rest = argsIn ? argsIn : "";
    std::string const sub = ToLowerCmd(NextWord(rest));

    if (sub == "mapstat" || sub == "map")
        HandleMapStat(handler);
    else if (sub == "creaturestat" || sub == "creature")
        HandleCreatureStat(handler);
    else if (sub == "getoffset")
        HandleGetOffset(handler);
    else if (sub == "setoffset")
        HandleSetOffset(handler, rest);
    else if (sub == "reload")
        HandleReload(handler);
    else if (sub == "info" || sub == "status")
        HandleInfo(handler);
    else if (sub == "preset")
        HandlePreset(handler, rest);
    else if (sub == "pref")
        HandlePref(handler, rest);
    else if (sub == "boost")
        HandleBoost(handler, rest);
    else if (sub == "levelshift")
        HandleLevelShift(handler, rest);
    else if (sub == "level")
        HandleLevel(handler, rest);
    else if (sub == "rates")
        HandleRates(handler, rest);
    else if (sub == "tune")
        HandleTune(handler, rest);
    else if (sub == "stats")
        HandleStats(handler, rest);
    else if (sub == "sync")
        HandleSync(handler);
    else if (sub == "reset")
        HandleReset(handler);
    else
    {
        handler->SendSysMessage(".ab mapstat / creaturestat / getoffset / setoffset <N> / reload / info / preset [list|<id|key>] / pref <id|key> / levelshift <-3..+3|preset> [floor] [ceil] / level <mob|boss> <mode> [val] / rates <drop|rolls|xp|gold|rep|reset> [val] / tune ... / stats ... / sync / reset");
    }

    return false; // Handled / claimed
}

bool AutoBalanceCommandScript::HandleMapStat(ChatHandler* handler)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    Map* map = player->GetMap();
    if (!map || !map->IsDungeon())
    {
        handler->SendSysMessage("You are not currently in a dungeon or raid instance.");
        return true;
    }

    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    uint32 const maxPlayers = AutoBalanceScaling::GetMapMaxPlayers(map);

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("=== AutoBalance Map Stats: {} (Map ID: {}, Instance: {}) ===",
        map->GetMapName(), map->GetId(), map->GetInstanceId()).c_str());

    if (!mapInfo)
    {
        handler->SendSysMessage("AutoBalance is DISABLED for this map.");
        return true;
    }

    std::lock_guard<std::recursive_mutex> mapGuard(mapInfo->stateLock);
    if (!mapInfo->enabled)
    {
        handler->SendSysMessage("AutoBalance is DISABLED for this map.");
        return true;
    }

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Status: ENABLED - Combat Locked: {}",
        mapInfo->combatLocked ? "YES" : "NO").c_str());

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Players: {}/{} (Min: {}, Adjusted/Effective: {})",
        mapInfo->playerCount, maxPlayers, mapInfo->minPlayers, mapInfo->adjustedPlayerCount).c_str());

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Player Levels: [{} - {}] - Creature Levels: [{} - {}]",
        mapInfo->lowestPlayerLevel, mapInfo->highestPlayerLevel,
        mapInfo->lowestCreatureLevel, mapInfo->highestCreatureLevel).c_str());

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Level Scaling: {} - Tracked Creatures: {}",
        mapInfo->isLevelScalingEnabled ? "ON" : "OFF", mapInfo->creatures.size()).c_str());

    AutoBalancePresetDefinition const activePreset = sABPresets.GetPresetOrDefault(mapInfo->activePresetId);
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Difficulty Preset: |cff{}{}|r (ID: {}, Key: {}) - Boss Killed: {}",
        activePreset.colorHex, activePreset.name, static_cast<uint32>(activePreset.id), activePreset.key,
        mapInfo->anyBossKilled ? "YES" : "NO").c_str());

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Effective Rates -> Drop: {:.2f}x - Extra Boss Rolls: {} - XP: {:.2f}x - Gold: {:.2f}x - Rep: {:.2f}x",
        AutoBalanceScaling::GetEffectiveDropRate(*mapInfo),
        AutoBalanceScaling::GetEffectiveExtraBossRolls(*mapInfo),
        AutoBalanceScaling::GetEffectiveXPMultiplier(*mapInfo),
        AutoBalanceScaling::GetEffectiveGoldMultiplier(*mapInfo),
        AutoBalanceScaling::GetEffectiveRepMultiplier(*mapInfo)).c_str());

    if (mapInfo->overrides.HasAny())
    {
        handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Active Overrides -> MobLvl: {}:{} - BossLvl: {}:{} - Shift: {} - Floor/Ceil: {}/{}",
            AutoBalancePresetRegistry::LevelModeToString(mapInfo->overrides.mobLevelMode),
            static_cast<int>(mapInfo->overrides.mobLevelValue),
            AutoBalancePresetRegistry::LevelModeToString(mapInfo->overrides.bossLevelMode),
            static_cast<int>(mapInfo->overrides.bossLevelValue),
            static_cast<int>(mapInfo->overrides.levelShift),
            static_cast<int>(mapInfo->overrides.dynamicFloorOverride),
            static_cast<int>(mapInfo->overrides.dynamicCeilingOverride)).c_str());
    }

    return true;
}

bool AutoBalanceCommandScript::HandleCreatureStat(ChatHandler* handler)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    Creature* target = player->GetMap() ? player->GetMap()->GetAnyTypeCreature(player->GetSelectionGuid()) : nullptr;
    if (!target)
    {
        handler->SendSysMessage("You must select a creature first.");
        return true;
    }

    AutoBalanceManager::CreatureInfoPtr cInfo = sAutoBalanceMgr.GetCreatureInfo(target);

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("=== AutoBalance Creature Stats: {} (Entry: {}, GUID: {}) ===",
        target->GetName(), target->GetEntry(), target->GetGUIDLow()).c_str());

    if (!cInfo)
    {
        handler->SendSysMessage("This creature is not currently managed/scaled by AutoBalance.");
        return true;
    }

    std::lock_guard<std::recursive_mutex> creatureGuard(cInfo->stateLock);
    if (!cInfo->isActive)
    {
        handler->SendSysMessage("This creature is not currently managed/scaled by AutoBalance.");
        return true;
    }

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Boss: {} - Level: {} (Base: {})",
        cInfo->isBoss ? "YES" : "NO", target->GetLevel(), cInfo->unmodifiedLevel).c_str());

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Health: {}/{} (Base: {}, Mult: {:.3f}, Scaled: {:.3f})",
        target->GetHealth(), target->GetMaxHealth(), cInfo->baseData.baseHealth,
        cInfo->healthMultiplier, cInfo->scaledHealthMultiplier).c_str());

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Mana: {}/{} (Base: {}, Mult: {:.3f}, Scaled: {:.3f})",
        target->GetPower(POWER_MANA), target->GetMaxPower(POWER_MANA), cInfo->baseData.baseMana,
        cInfo->manaMultiplier, cInfo->scaledManaMultiplier).c_str());

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Damage Mult: {:.3f} (Scaled: {:.3f}) - Armor Mult: {:.3f} (Scaled: {:.3f})",
        cInfo->damageMultiplier, cInfo->scaledDamageMultiplier,
        cInfo->armorMultiplier, cInfo->scaledArmorMultiplier).c_str());

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("CC Duration Mult: {:.3f} - AtkSpd Mult: {:.3f} - Scale Mult: {:.3f} - Respawn Mult: {:.3f}",
        cInfo->ccDurationMultiplier, cInfo->attackSpeedMultiplier, cInfo->visualScaleMultiplier, cInfo->respawnMultiplier).c_str());

    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("XP Mod: {:.3f} - Money Mod: {:.3f}",
        cInfo->xpModifier, cInfo->moneyModifier).c_str());

    return true;
}

bool AutoBalanceCommandScript::HandleGetOffset(ChatHandler* handler)
{
    if (!handler)
        return true;

    int8 const offset = sABConfig.GetPlayerCountDifficultyOffset();
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] Current PlayerCountDifficultyOffset: {}", static_cast<int>(offset)).c_str());
    return true;
}

bool AutoBalanceCommandScript::HandleSetOffset(ChatHandler* handler, std::string const& args)
{
    if (!handler)
        return true;

    // SEC_DEVELOPER (3) is native rank for development/balancing commands
    if (handler->GetSession() && handler->GetSession()->GetSecurity() < SEC_DEVELOPER)
    {
        handler->SendSysMessage("You do not have permission to execute this command.");
        return true;
    }

    if (args.empty())
    {
        handler->SendSysMessage("Usage: .ab setoffset <-N .. +N>");
        return true;
    }

    errno = 0;
    char* end = nullptr;
    long const parsedOffset = std::strtol(args.c_str(), &end, 10);
    while (end && *end == ' ')
        ++end;
    if (errno != 0 || end == args.c_str() || (end && *end != '\0'))
    {
        handler->SendSysMessage("Invalid offset. Enter a whole number from -128 to 127.");
        return true;
    }

    int const offset = static_cast<int>(std::max(-128L, std::min(127L, parsedOffset)));
    sABConfig.SetPlayerCountDifficultyOffset(static_cast<int8>(offset));

    // Global offset: schedule refreshes on the owning map thread for all tracked instances
    sAutoBalanceMgr.ScheduleAllMapsRefresh();
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] PlayerCountDifficultyOffset set to {}. Scheduled instance refreshes.", offset).c_str());

    return true;
}

bool AutoBalanceCommandScript::HandleReload(ChatHandler* handler)
{
    if (!handler)
        return true;

    if (handler->GetSession() && handler->GetSession()->GetSecurity() < SEC_ADMINISTRATOR)
    {
        handler->SendSysMessage("You do not have permission to execute this command.");
        return true;
    }

    sWorld.LoadConfigSettings(true);
    handler->SendSysMessage("[AutoBalance] Native configuration reload requested.");
    return true;
}

bool AutoBalanceCommandScript::HandleInfo(ChatHandler* handler)
{
    if (!handler)
        return true;

    handler->SendSysMessage("=== mod-twow-autobalance for TortoiseWoW / Turtle WoW ===");
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Global State: {}", sABConfig.IsGlobalEnabled() ? "ENABLED" : "DISABLED").c_str());
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Level Scaling: {} - Reward Scaling (XP/Money): {}/{}",
        sABConfig.IsLevelScalingEnabled() ? "ON" : "OFF",
        sABConfig.IsRewardScalingXPEnabled() ? "ON" : "OFF",
        sABConfig.IsRewardScalingMoneyEnabled() ? "ON" : "OFF").c_str());

    AutoBalancePresetDefinition const defPreset = sABPresets.GetPresetOrDefault(sABConfig.GetPresetsDefaultId());
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Difficulty Presets: {} (Default: {} [{}], MaxLevel: {})",
        sABConfig.IsPresetsEnabled() ? "ENABLED" : "DISABLED",
        defPreset.name, static_cast<uint32>(defPreset.id),
        static_cast<uint32>(sABConfig.GetPresetsMaxCreatureLevel())).c_str());

    if (Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr)
    {
        AutoBalancePlayerPreference const pref = sAutoBalanceMgr.GetPlayerPresetPreference(player->GetObjectGuid());
        AutoBalancePresetDefinition const prefPreset = sABPresets.GetPresetOrDefault(pref.presetId);
        handler->SendSysMessage(AutoBalanceFormatting::StringFormat("Your Preferred Preset: |cff{}{}|r ({})",
            prefPreset.colorHex, prefPreset.name, static_cast<uint32>(prefPreset.id)).c_str());
    }
    return true;
}

bool AutoBalanceCommandScript::HandlePreset(ChatHandler* handler, std::string const& args)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    std::string rest = args;
    std::string const arg = NextWord(rest);
    std::string const lowerArg = ToLowerCmd(arg);

    if (arg.empty() || lowerArg == "list")
    {
        AutoBalancePlayerPreference const pref = sAutoBalanceMgr.GetPlayerPresetPreference(player->GetObjectGuid());
        int activeId = -1;
        if (Map* map = player->GetMap())
        {
            if (map->IsDungeon())
            {
                if (AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map))
                {
                    std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
                    if (mapInfo->enabled)
                        activeId = static_cast<int>(mapInfo->activePresetId);
                }
            }
        }

        handler->SendSysMessage(AutoBalanceFormatting::StringFormat("=== AutoBalance Difficulty Presets ({}) ===",
            sABConfig.IsPresetsEnabled() ? "ENABLED" : "DISABLED").c_str());
        for (AutoBalancePresetDefinition const& p : sABPresets.GetAllPresets())
        {
            std::string tags;
            if (static_cast<int>(p.id) == activeId)
                tags += " [ACTIVE]";
            if (p.id == pref.presetId)
                tags += " [PREF]";
            handler->SendSysMessage(AutoBalanceFormatting::StringFormat(
                "[{}] |cff{}{}|r ({}) - Mob HP/Dmg: {:.2f}/{:.2f}, Boss HP/Dmg: {:.2f}/{:.2f}, XP/Gold/Rep: {:.2f}/{:.2f}/{:.2f}, Drop: {:.2f}x, Rolls: {}{}",
                static_cast<uint32>(p.id), p.colorHex, p.name, p.key,
                p.mobHealth, p.mobDamage, p.bossHealth, p.bossDamage,
                p.xpMultiplier, p.goldMultiplier, p.repMultiplier, p.dropRateMultiplier, p.extraBossRolls, tags).c_str());
        }
        return true;
    }

    AutoBalancePresetDefinition preset;
    if (!sABPresets.FindPresetByIdOrKey(arg, preset))
    {
        std::string const errMsg = "Unknown preset. Use '.ab preset list' to view available presets.";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "SET", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    std::string const gStr = NextWord(rest);
    std::string const xStr = NextWord(rest);
    std::string const dStr = NextWord(rest);
    bool hasBoosts = false;
    bool g = false, x = false, d = false;
    if (!gStr.empty())
    {
        if (xStr.empty() || dStr.empty() || !ParseCmdBool(gStr, g) || !ParseCmdBool(xStr, x) || !ParseCmdBool(dStr, d))
        {
            std::string const errMsg = "Usage: .ab preset <id or key> [gold:0/1 xp:0/1 drop:0/1]";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "SET", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }
        hasBoosts = true;
    }

    std::string msg;
    bool const ok = sAutoBalanceMgr.RequestSetInstancePreset(player, preset.id, hasBoosts, g, x, d, msg);
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
    sAutoBalanceMgr.SendAckToPlayer(player, ok, "SET", msg);
    sAutoBalanceMgr.SendStateToPlayer(player);
    return true;
}

bool AutoBalanceCommandScript::HandlePref(ChatHandler* handler, std::string const& args)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    std::string rest = args;
    std::string const arg = NextWord(rest);
    if (arg.empty() || ToLowerCmd(arg) == "list")
    {
        AutoBalancePlayerPreference const pref = sAutoBalanceMgr.GetPlayerPresetPreference(player->GetObjectGuid());
        AutoBalancePresetDefinition const prefPreset = sABPresets.GetPresetOrDefault(pref.presetId);
        handler->SendSysMessage(AutoBalanceFormatting::StringFormat(
            "[AutoBalance] Current preferred preset: |cff{}{}|r (ID: {}, Key: {}). Usage: .ab pref <id or key>",
            prefPreset.colorHex, prefPreset.name, static_cast<uint32>(prefPreset.id), prefPreset.key).c_str());
        return true;
    }

    AutoBalancePresetDefinition preset;
    if (!sABPresets.FindPresetByIdOrKey(arg, preset))
    {
        std::string const errMsg = "Unknown preset. Use '.ab preset list' to view available presets.";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "PREF", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    AutoBalancePlayerPreference pref = sAutoBalanceMgr.GetPlayerPresetPreference(player->GetObjectGuid());
    pref.presetId = preset.id;

    std::string const gStr = NextWord(rest);
    std::string const xStr = NextWord(rest);
    std::string const dStr = NextWord(rest);
    if (!gStr.empty())
    {
        bool g = pref.boostGold, x = pref.boostXp, d = pref.boostDrop;
        if (xStr.empty() || dStr.empty() || !ParseCmdBool(gStr, g) || !ParseCmdBool(xStr, x) || !ParseCmdBool(dStr, d))
        {
            std::string const errMsg = "Usage: .ab pref <id|key> [gold:0/1 xp:0/1 drop:0/1]";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "PREF", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }
        if (sABConfig.IsPresetsAllowBoostToggles())
        {
            pref.boostGold = g;
            pref.boostXp   = x;
            pref.boostDrop = d;
        }
    }

    sAutoBalanceMgr.SetPlayerPresetPreference(player->GetObjectGuid(), pref);
    std::string const okMsg = AutoBalanceFormatting::StringFormat("Preferred preset set to {}.", preset.name);
    sAutoBalanceMgr.SendAckToPlayer(player, true, "PREF", okMsg);
    sAutoBalanceMgr.SendStateToPlayer(player);
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] Preferred preset set to |cff{}{}|r (applied on next fresh instance entry).",
        preset.colorHex, preset.name).c_str());
    return true;
}

bool AutoBalanceCommandScript::HandleBoost(ChatHandler* handler, std::string const& args)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    Map* map = player->GetMap();
    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        std::string const errMsg = "You must be inside an AutoBalance-scaled dungeon or raid.";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "BOOST", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    bool g = false, x = false, d = false;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        g = mapInfo->overrides.boostGold;
        x = mapInfo->overrides.boostXp;
        d = mapInfo->overrides.boostDrop;
    }

    std::string rest = args;
    std::string const a1 = ToLowerCmd(NextWord(rest));
    std::string const a2 = NextWord(rest);
    std::string const a3 = NextWord(rest);

    if (a1.empty())
    {
        handler->SendSysMessage("Usage: .ab boost <gold|xp|drop|all> <0|1> OR .ab boost <g:0/1> <x:0/1> <d:0/1>");
        return true;
    }

    bool parsed = false;
    if (a2.empty() && ParseCmdBoostTriplet(a1, g, x, d))
    {
        parsed = true;
    }
    else if (!a2.empty() && !a3.empty())
    {
        auto const parsePrefixedFlag = [](std::string const& tok, char const* keyName, bool& outVal) -> bool
        {
            size_t const colon = tok.find(':');
            if (colon != std::string::npos)
            {
                if (ToLowerCmd(tok.substr(0, colon)) != keyName)
                    return false;
                return ParseCmdBool(tok.substr(colon + 1), outVal);
            }
            return ParseCmdBool(tok, outVal);
        };
        parsed = parsePrefixedFlag(a1, "g", g) && parsePrefixedFlag(a2, "x", x) && parsePrefixedFlag(a3, "d", d);
    }
    else if ((a1 == "gold" || a1 == "xp" || a1 == "drop" || a1 == "all") && !a2.empty())
    {
        bool val = false;
        if (ParseCmdBool(a2, val))
        {
            if (a1 == "gold")
                g = val;
            else if (a1 == "xp")
                x = val;
            else if (a1 == "drop")
                d = val;
            else
            {
                g = val;
                x = val;
                d = val;
            }
            parsed = true;
        }
    }

    if (!parsed)
    {
        std::string const errMsg = "Usage: .ab boost <gold|xp|drop|all> <0|1> OR .ab boost <g:0/1> <x:0/1> <d:0/1>";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "BOOST", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    std::string msg;
    bool const ok = sAutoBalanceMgr.RequestBoostInstance(player, g, x, d, msg);
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
    sAutoBalanceMgr.SendAckToPlayer(player, ok, "BOOST", msg);
    sAutoBalanceMgr.SendStateToPlayer(player);
    return true;
}

bool AutoBalanceCommandScript::HandleLevelShift(ChatHandler* handler, std::string const& args)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    std::string rest = args;
    std::string const shiftTok = ToLowerCmd(NextWord(rest));
    if (shiftTok.empty())
    {
        handler->SendSysMessage("Usage: .ab levelshift <-3..+3|preset|99> [floor:-1..5] [ceil:-1..3]");
        return true;
    }

    int8 shift = 99;
    if (shiftTok == "preset" || shiftTok == "unset" || shiftTok == "reset")
    {
        shift = 99;
    }
    else
    {
        long raw = 99;
        if (!ParseStrictInt(shiftTok, raw) || (raw != 99 && (raw < -3 || raw > 3)))
        {
            std::string const errMsg = "Invalid level shift. Use -3..+3 or 'preset' (99).";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "LEVELSHIFT", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }
        shift = static_cast<int8>(raw);
    }

    bool updateFloorCeil = false;
    int8 floorOvr = -1;
    int8 ceilOvr = -1;
    std::string const fTok = ToLowerCmd(NextWord(rest));
    std::string const cTok = ToLowerCmd(NextWord(rest));
    if (!fTok.empty())
    {
        auto const parsePrefixedInt = [](std::string const& tok, char const* keyName, long& outVal) -> bool
        {
            size_t const colon = tok.find(':');
            if (colon != std::string::npos)
            {
                if (ToLowerCmd(tok.substr(0, colon)) != keyName)
                    return false;
                return ParseStrictInt(tok.substr(colon + 1), outVal);
            }
            return ParseStrictInt(tok, outVal);
        };

        long fRaw = -1;
        long cRaw = -1;
        if (!parsePrefixedInt(fTok, "floor", fRaw) || (!cTok.empty() && !parsePrefixedInt(cTok, "ceil", cRaw)))
        {
            std::string const errMsg = "Usage: .ab levelshift <-3..+3|preset|99> [floor:-1..5] [ceil:-1..3]";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "LEVELSHIFT", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }

        floorOvr = (fRaw < 0) ? -1 : static_cast<int8>(std::min(5L, fRaw));
        if (cTok.empty())
        {
            if (Map* map = player->GetMap())
            {
                if (AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map))
                {
                    std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
                    ceilOvr = mapInfo->overrides.dynamicCeilingOverride;
                }
            }
        }
        else
        {
            ceilOvr = (cRaw < 0) ? -1 : static_cast<int8>(std::min(3L, cRaw));
        }
        updateFloorCeil = true;
    }

    std::string msg;
    bool const ok = sAutoBalanceMgr.RequestLevelShiftInstance(player, shift, floorOvr, ceilOvr, updateFloorCeil, msg);
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
    sAutoBalanceMgr.SendAckToPlayer(player, ok, "LEVELSHIFT", msg);
    sAutoBalanceMgr.SendStateToPlayer(player);
    return true;
}

bool AutoBalanceCommandScript::HandleLevel(ChatHandler* handler, std::string const& args)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    std::string rest = args;
    std::string const targetStr = ToLowerCmd(NextWord(rest));
    std::string const modeStr   = ToLowerCmd(NextWord(rest));
    std::string const valStr    = NextWord(rest);

    if ((targetStr != "mob" && targetStr != "boss") || modeStr.empty())
    {
        std::string const errMsg = "Usage: .ab level <mob|boss> <inherit|offset|fixed|player|preset> [value]";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    int8 parsedMode = -1;
    if (!AutoBalancePresetRegistry::ParseLevelMode(modeStr, parsedMode, true))
    {
        std::string const errMsg = "Invalid level mode. Valid modes: inherit, offset, fixed, player, preset.";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    int16 parsedVal = 0;
    if (parsedMode == AB_LEVEL_MODE_OFFSET || parsedMode == AB_LEVEL_MODE_FIXED || parsedMode == AB_LEVEL_MODE_PLAYER)
    {
        long raw = 0;
        if (!ParseStrictInt(valStr, raw))
        {
            std::string const errMsg = "This level mode requires an integer value (e.g. .ab level mob offset 2).";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }
        uint8 const maxLvl = sABConfig.GetPresetsMaxCreatureLevel();
        if (parsedMode == AB_LEVEL_MODE_FIXED)
            parsedVal = static_cast<int16>(std::max<long>(1L, std::min<long>(static_cast<long>(maxLvl), raw)));
        else
            parsedVal = static_cast<int16>(std::max<long>(-50L, std::min<long>(50L, raw)));
    }

    Map* map = player->GetMap();
    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        std::string const errMsg = "You must be inside an AutoBalance-scaled dungeon or raid.";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    AutoBalanceInstanceOverrides ovr;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        ovr = mapInfo->overrides;
    }

    if (targetStr == "mob")
    {
        ovr.mobLevelMode = parsedMode;
        ovr.mobLevelValue = parsedVal;
    }
    else
    {
        ovr.bossLevelMode = parsedMode;
        ovr.bossLevelValue = parsedVal;
    }

    std::string msg;
    bool const ok = sAutoBalanceMgr.RequestTuneInstance(player, ovr, msg);
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
    sAutoBalanceMgr.SendAckToPlayer(player, ok, "TUNE", msg);
    sAutoBalanceMgr.SendStateToPlayer(player);
    return true;
}

bool AutoBalanceCommandScript::HandleStats(ChatHandler* handler, std::string const& args)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    std::string rest = args;
    std::string const sub = ToLowerCmd(NextWord(rest));

    Map* map = player->GetMap();
    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        std::string const errMsg = "You must be inside an AutoBalance-scaled dungeon or raid.";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "STATS", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    if (sub.empty() || sub == "show")
    {
        AutoBalanceInstanceOverrides ovr;
        uint8 presetId = 1;
        {
            std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
            ovr = mapInfo->overrides;
            presetId = mapInfo->activePresetId;
        }
        AutoBalancePresetDefinition const p = sABPresets.GetPresetOrDefault(presetId);
        auto Eff = [](float o, float d) { return (o >= 0.0f) ? o : d; };
        handler->SendSysMessage(AutoBalanceFormatting::StringFormat(
            "[AutoBalance] Live Stats (Preset: {}) - Mob HP:{:.2f} Dmg:{:.2f} Mana:{:.2f} Armor:{:.2f} CC:{:.2f} Atk:{:.2f} Scale:{:.2f}",
            p.name,
            Eff(ovr.mobHealthOverride, p.mobHealth),
            Eff(ovr.mobDamageOverride, p.mobDamage),
            Eff(ovr.mobManaOverride, p.mobMana),
            Eff(ovr.mobArmorOverride, p.mobArmor),
            Eff(ovr.mobCCDurationOverride, p.mobCCDuration),
            Eff(ovr.mobAttackSpeedOverride, p.mobAttackSpeed),
            Eff(ovr.mobScaleOverride, p.mobScale)).c_str());
        handler->SendSysMessage(AutoBalanceFormatting::StringFormat(
            "[AutoBalance] Boss HP:{:.2f} Dmg:{:.2f} Mana:{:.2f} Armor:{:.2f} CC:{:.2f} Atk:{:.2f} Scale:{:.2f} | Respawn:{:.2f}",
            Eff(ovr.bossHealthOverride, p.bossHealth),
            Eff(ovr.bossDamageOverride, p.bossDamage),
            Eff(ovr.bossManaOverride, p.bossMana),
            Eff(ovr.bossArmorOverride, p.bossArmor),
            Eff(ovr.bossCCDurationOverride, p.bossCCDuration),
            Eff(ovr.bossAttackSpeedOverride, p.bossAttackSpeed),
            Eff(ovr.bossScaleOverride, p.bossScale),
            Eff(ovr.respawnOverride, p.respawnMultiplier)).c_str());
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    if (sub == "reset")
    {
        std::string const guardTok = NextWord(rest);
        bool hasGuard = false;
        uint32 expMapId = 0, expInstId = 0;
        if (!guardTok.empty())
        {
            if (!ParseInstanceGuardToken(guardTok, expMapId, expInstId))
            {
                std::string const errMsg = "Malformed instance guard in .ab stats reset.";
                handler->SendSysMessage(errMsg.c_str());
                sAutoBalanceMgr.SendAckToPlayer(player, false, "STATS", errMsg);
                sAutoBalanceMgr.SendStateToPlayer(player);
                return true;
            }
            hasGuard = true;
        }

        std::string msg;
        bool const ok = sAutoBalanceMgr.RequestResetStats(player, hasGuard, expMapId, expInstId, msg);
        handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, ok, "STATS", msg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    if (sub == "set")
    {
        std::string const mobTok = NextWord(rest);
        std::string const bossTok = NextWord(rest);
        std::string const respTok = NextWord(rest);
        std::string const guardTok = NextWord(rest);

        float mobVals[7] = {};
        float bossVals[7] = {};
        float respVal = -1.0f;
        if (mobTok.empty() || bossTok.empty() || respTok.empty() ||
            !ParseStatSeptuple(mobTok, mobVals) ||
            !ParseStatSeptuple(bossTok, bossVals) ||
            !ParseStrictFloat(respTok, respVal))
        {
            std::string const errMsg = "Malformed .ab stats set payload.";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "STATS", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }

        bool hasGuard = false;
        uint32 expMapId = 0, expInstId = 0;
        if (!guardTok.empty())
        {
            if (!ParseInstanceGuardToken(guardTok, expMapId, expInstId))
            {
                std::string const errMsg = "Malformed instance guard in .ab stats set.";
                handler->SendSysMessage(errMsg.c_str());
                sAutoBalanceMgr.SendAckToPlayer(player, false, "STATS", errMsg);
                sAutoBalanceMgr.SendStateToPlayer(player);
                return true;
            }
            hasGuard = true;
        }

        AutoBalanceInstanceOverrides ovr;
        ovr.mobHealthOverride       = mobVals[0];
        ovr.mobDamageOverride       = mobVals[1];
        ovr.mobManaOverride         = mobVals[2];
        ovr.mobArmorOverride        = mobVals[3];
        ovr.mobCCDurationOverride   = mobVals[4];
        ovr.mobAttackSpeedOverride  = mobVals[5];
        ovr.mobScaleOverride        = mobVals[6];
        ovr.bossHealthOverride      = bossVals[0];
        ovr.bossDamageOverride      = bossVals[1];
        ovr.bossManaOverride        = bossVals[2];
        ovr.bossArmorOverride       = bossVals[3];
        ovr.bossCCDurationOverride  = bossVals[4];
        ovr.bossAttackSpeedOverride = bossVals[5];
        ovr.bossScaleOverride       = bossVals[6];
        ovr.respawnOverride         = respVal;

        std::string msg;
        bool const ok = sAutoBalanceMgr.RequestUpdateStats(player, ovr, hasGuard, expMapId, expInstId, msg);
        handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, ok, "STATS", msg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    if (sub == "respawn")
    {
        std::string const valTok = NextWord(rest);
        float val = -1.0f;
        if (!ParseStrictFloat(valTok, val))
        {
            std::string const errMsg = "Usage: .ab stats respawn <multiplier|-1>";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "STATS", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }

        std::string msg;
        bool ok;
        {
            std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
            AutoBalanceInstanceOverrides ovr = mapInfo->overrides;
            ovr.respawnOverride = val;
            ok = sAutoBalanceMgr.RequestUpdateStats(player, ovr, true, map->GetId(), map->GetInstanceId(), msg);
        }
        handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, ok, "STATS", msg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    if (sub == "mob" || sub == "boss")
    {
        std::string const statTok = ToLowerCmd(NextWord(rest));
        std::string const valTok = NextWord(rest);
        float val = -1.0f;
        if (statTok.empty() || !ParseStrictFloat(valTok, val))
        {
            std::string const errMsg = "Usage: .ab stats <mob|boss> <hp|dmg|mana|armor|cc|atk|scale> <multiplier|-1>";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "STATS", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }


        bool const isBoss = sub == "boss";
        float AutoBalanceInstanceOverrides::* field = nullptr;
        if (statTok == "hp" || statTok == "health")
            field = isBoss ? &AutoBalanceInstanceOverrides::bossHealthOverride : &AutoBalanceInstanceOverrides::mobHealthOverride;
        else if (statTok == "dmg" || statTok == "damage")
            field = isBoss ? &AutoBalanceInstanceOverrides::bossDamageOverride : &AutoBalanceInstanceOverrides::mobDamageOverride;
        else if (statTok == "mana")
            field = isBoss ? &AutoBalanceInstanceOverrides::bossManaOverride : &AutoBalanceInstanceOverrides::mobManaOverride;
        else if (statTok == "armor")
            field = isBoss ? &AutoBalanceInstanceOverrides::bossArmorOverride : &AutoBalanceInstanceOverrides::mobArmorOverride;
        else if (statTok == "cc" || statTok == "ccduration")
            field = isBoss ? &AutoBalanceInstanceOverrides::bossCCDurationOverride : &AutoBalanceInstanceOverrides::mobCCDurationOverride;
        else if (statTok == "atk" || statTok == "attackspeed" || statTok == "interval")
            field = isBoss ? &AutoBalanceInstanceOverrides::bossAttackSpeedOverride : &AutoBalanceInstanceOverrides::mobAttackSpeedOverride;
        else if (statTok == "scale" || statTok == "size")
            field = isBoss ? &AutoBalanceInstanceOverrides::bossScaleOverride : &AutoBalanceInstanceOverrides::mobScaleOverride;
        else
        {
            std::string const errMsg = "Unknown stat. Use: hp, dmg, mana, armor, cc, atk, scale.";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "STATS", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }

        std::string msg;
        bool ok;
        {
            std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
            AutoBalanceInstanceOverrides ovr = mapInfo->overrides;
            ovr.*field = val;
            ok = sAutoBalanceMgr.RequestUpdateStats(player, ovr, true, map->GetId(), map->GetInstanceId(), msg);
        }
        handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, ok, "STATS", msg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    std::string const errMsg = "Usage: .ab stats [show | reset | <mob|boss> <hp|dmg|mana|armor|cc|atk|scale> <val> | respawn <val>]";
    handler->SendSysMessage(errMsg.c_str());
    sAutoBalanceMgr.SendAckToPlayer(player, false, "STATS", errMsg);
    sAutoBalanceMgr.SendStateToPlayer(player);
    return true;
}

bool AutoBalanceCommandScript::HandleRates(ChatHandler* handler, std::string const& args)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    std::string rest = args;
    std::string const kind   = ToLowerCmd(NextWord(rest));
    std::string const valStr = NextWord(rest);

    if (kind.empty())
    {
        std::string const errMsg = "Usage: .ab rates <drop|rolls|xp|gold|rep|reset> [value] (negative value inherits preset)";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    Map* map = player->GetMap();
    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        std::string const errMsg = "You must be inside an AutoBalance-scaled dungeon or raid.";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    AutoBalanceInstanceOverrides ovr;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        ovr = mapInfo->overrides;
    }

    if (kind == "reset")
    {
        ovr.dropRateOverride = -1.0f;
        ovr.extraBossRollsOverride = -1;
        ovr.xpOverride = -1.0f;
        ovr.goldOverride = -1.0f;
        ovr.repOverride = -1.0f;
    }
    else if (kind == "rolls")
    {
        long raw = 0;
        if (!ParseStrictInt(valStr, raw))
        {
            std::string const errMsg = "Usage: .ab rates rolls <integer> (negative clears override)";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }
        int32 const maxRolls = static_cast<int32>(sABConfig.GetPresetsMaxExtraBossRolls());
        ovr.extraBossRollsOverride = (raw < 0) ? -1 : static_cast<int32>(std::max<long>(0L, std::min<long>(maxRolls, raw)));
    }
    else if (kind == "drop" || kind == "xp" || kind == "gold" || kind == "rep")
    {
        float raw = 0.0f;
        if (!ParseStrictFloat(valStr, raw))
        {
            std::string const errMsg = "Usage: .ab rates <drop|xp|gold|rep> <multiplier> (negative clears override)";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }
        float const maxCap = (kind == "drop") ? sABConfig.GetPresetsMaxDropRate() : sABConfig.GetPresetsMaxRewardMultiplier();
        float const clamped = (raw < 0.0f) ? -1.0f : std::max(0.1f, std::min(maxCap, raw));
        if (kind == "drop")
            ovr.dropRateOverride = clamped;
        else if (kind == "xp")
            ovr.xpOverride = clamped;
        else if (kind == "gold")
            ovr.goldOverride = clamped;
        else
            ovr.repOverride = clamped;
    }
    else
    {
        std::string const errMsg = "Usage: .ab rates <drop|rolls|xp|gold|rep|reset> [value]";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    std::string msg;
    bool const ok = sAutoBalanceMgr.RequestTuneInstance(player, ovr, msg);
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
    sAutoBalanceMgr.SendAckToPlayer(player, ok, "TUNE", msg);
    sAutoBalanceMgr.SendStateToPlayer(player);
    return true;
}

bool AutoBalanceCommandScript::HandleTune(ChatHandler* handler, std::string const& args)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    std::string rest = args;
    std::string const mobTok   = NextWord(rest);
    std::string const bossTok  = NextWord(rest);
    std::string const dropTok  = NextWord(rest);
    std::string const rollsTok = NextWord(rest);
    std::string const xpTok    = NextWord(rest);
    std::string const goldTok  = NextWord(rest);
    std::string const repTok   = NextWord(rest);
    std::string const boostTok = NextWord(rest);
    std::string const shiftTok = NextWord(rest);
    std::string const fcTok    = NextWord(rest);

    if (repTok.empty())
    {
        std::string const errMsg = "Usage: .ab tune <mobMode:val> <bossMode:val> <drop> <rolls> <xp> <gold> <rep> [g:x:d] [lvlShift] [floor:ceil]";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    Map* map = player->GetMap();
    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!map || !map->IsDungeon() || !mapInfo)
    {
        std::string const errMsg = "You must be inside an AutoBalance-scaled dungeon or raid.";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    AutoBalanceInstanceOverrides ovr;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        ovr = mapInfo->overrides;
    }

    uint8 const maxLevel = sABConfig.GetPresetsMaxCreatureLevel();
    float dropVal = -1.0f, xpVal = -1.0f, goldVal = -1.0f, repVal = -1.0f;
    long rollsVal = -1;

    if (!ParseCmdModeVal(mobTok, ovr.mobLevelMode, ovr.mobLevelValue, maxLevel) ||
        !ParseCmdModeVal(bossTok, ovr.bossLevelMode, ovr.bossLevelValue, maxLevel) ||
        !ParseStrictFloat(dropTok, dropVal) ||
        !ParseStrictInt(rollsTok, rollsVal) ||
        !ParseStrictFloat(xpTok, xpVal) ||
        !ParseStrictFloat(goldTok, goldVal) ||
        !ParseStrictFloat(repTok, repVal))
    {
        std::string const errMsg = "Malformed .ab tune arguments.";
        handler->SendSysMessage(errMsg.c_str());
        sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
        sAutoBalanceMgr.SendStateToPlayer(player);
        return true;
    }

    float const maxDrop = sABConfig.GetPresetsMaxDropRate();
    int32 const maxRolls = static_cast<int32>(sABConfig.GetPresetsMaxExtraBossRolls());
    float const maxReward = sABConfig.GetPresetsMaxRewardMultiplier();

    ovr.dropRateOverride       = (dropVal < 0.0f) ? -1.0f : std::max(0.1f, std::min(maxDrop, dropVal));
    ovr.extraBossRollsOverride = (rollsVal < 0) ? -1 : static_cast<int32>(std::max<long>(0L, std::min<long>(maxRolls, rollsVal)));
    ovr.xpOverride             = (xpVal < 0.0f) ? -1.0f : std::max(0.1f, std::min(maxReward, xpVal));
    ovr.goldOverride           = (goldVal < 0.0f) ? -1.0f : std::max(0.1f, std::min(maxReward, goldVal));
    ovr.repOverride            = (repVal < 0.0f) ? -1.0f : std::max(0.1f, std::min(maxReward, repVal));

    if (!boostTok.empty())
    {
        bool g = ovr.boostGold, x = ovr.boostXp, d = ovr.boostDrop;
        if (!ParseCmdBoostTriplet(boostTok, g, x, d))
        {
            std::string const errMsg = "Invalid boost triplet (expected g:x:d, e.g. 1:1:0).";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }
        if (sABConfig.IsPresetsAllowBoostToggles())
        {
            ovr.boostGold = g;
            ovr.boostXp   = x;
            ovr.boostDrop = d;
        }
    }

    if (!shiftTok.empty())
    {
        long shiftRaw = 99;
        if (!ParseStrictInt(shiftTok, shiftRaw))
        {
            std::string const errMsg = "Invalid level shift value in .ab tune.";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }
        ovr.levelShift = (shiftRaw == 99) ? 99 : static_cast<int8>(std::max(-3L, std::min(3L, shiftRaw)));
    }

    if (!fcTok.empty())
    {
        size_t const colon = fcTok.find(':');
        long fRaw = -1, cRaw = -1;
        if (colon == std::string::npos ||
            !ParseStrictInt(fcTok.substr(0, colon), fRaw) ||
            !ParseStrictInt(fcTok.substr(colon + 1), cRaw))
        {
            std::string const errMsg = "Invalid floor:ceil in .ab tune.";
            handler->SendSysMessage(errMsg.c_str());
            sAutoBalanceMgr.SendAckToPlayer(player, false, "TUNE", errMsg);
            sAutoBalanceMgr.SendStateToPlayer(player);
            return true;
        }
        ovr.dynamicFloorOverride = (fRaw < 0) ? -1 : static_cast<int8>(std::min(5L, fRaw));
        ovr.dynamicCeilingOverride = (cRaw < 0) ? -1 : static_cast<int8>(std::min(3L, cRaw));
    }

    std::string msg;
    bool const ok = sAutoBalanceMgr.RequestTuneInstance(player, ovr, msg);
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
    sAutoBalanceMgr.SendAckToPlayer(player, ok, "TUNE", msg);
    sAutoBalanceMgr.SendStateToPlayer(player);
    return true;
}

bool AutoBalanceCommandScript::HandleSync(ChatHandler* handler)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    sAutoBalanceMgr.SendFullSyncToPlayer(player);
    handler->SendSysMessage("[AutoBalance] Addon preset & instance state synchronized.");
    return true;
}

bool AutoBalanceCommandScript::HandleReset(ChatHandler* handler)
{
    if (!handler)
        return true;

    Player* player = handler->GetSession() ? handler->GetSession()->GetPlayer() : nullptr;
    if (!player)
    {
        handler->SendSysMessage("This command must be used in-game.");
        return true;
    }

    std::string msg;
    bool const ok = sAutoBalanceMgr.RequestResetInstance(player, msg);
    handler->SendSysMessage(AutoBalanceFormatting::StringFormat("[AutoBalance] {}", msg).c_str());
    sAutoBalanceMgr.SendAckToPlayer(player, ok, "RESET", msg);
    sAutoBalanceMgr.SendStateToPlayer(player);
    return true;
}
