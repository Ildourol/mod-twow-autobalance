/*
 * Copyright (C) 2018 AzerothCore <http://www.azerothcore.org>
 * Copyright (C) 2012 CVMagic <http://www.trinitycore.org/f/topic/6551-vas-autobalance/>
 * Adapted for TortoiseWoW / Turtle WoW (Vanilla 1.12.1 / client 1.18.1.7272)
 */

#include "AutoBalanceScripts.h"
#include "AutoBalanceManager.h"
#include "AutoBalanceConfig.h"
#include "AutoBalancePresets.h"
#include "AutoBalanceScaling.h"
#include "Objects/Player.h"
#include "Objects/Creature.h"
#include "Objects/ItemPrototype.h"
#include "Maps/Map.h"
#include "Spells/SpellAuras.h"
#include "Chat/Chat.h"
#include "LootMgr.h"
#include "ObjectMgr.h"
#include "Protocol/Opcodes.h"
#include "ReputationMgr.h"
#include "Util.h"
#include "Utilities/Random.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "Log.h"
#include <algorithm>
#include <cmath>

namespace
{
    thread_local bool s_inBonusLootGeneration = false;

    struct BonusLootGuard
    {
        BonusLootGuard() { s_inBonusLootGeneration = true; }
        ~BonusLootGuard() { s_inBonusLootGeneration = false; }
    };
}

// --- AutoBalanceWorldScript --------------------------------------------------

AutoBalanceWorldScript::AutoBalanceWorldScript()
    : WorldScript("AutoBalanceWorldScript", {
        WORLDHOOK_ON_STARTUP,
        WORLDHOOK_ON_AFTER_CONFIG_LOAD
    })
{
}

void AutoBalanceWorldScript::OnStartup()
{
    sAutoBalanceMgr.Initialize();
}

void AutoBalanceWorldScript::OnAfterConfigLoad(bool reload)
{
    if (reload)
        sAutoBalanceMgr.Reload();
}

// --- AutoBalancePlayerScript -------------------------------------------------

AutoBalancePlayerScript::AutoBalancePlayerScript()
    : PlayerScript("AutoBalancePlayerScript", {
        PLAYERHOOK_ON_LOGIN,
        PLAYERHOOK_ON_LOGOUT,
        PLAYERHOOK_ON_LEVEL_CHANGED,
        PLAYERHOOK_ON_GIVE_EXP,
        PLAYERHOOK_ON_MONEY_CHANGED,
        PLAYERHOOK_ON_REPUTATION_CHANGE,
        PLAYERHOOK_ON_CREATURE_KILL,
        PLAYERHOOK_ON_ADDON_MESSAGE
    })
{
}

void AutoBalancePlayerScript::OnLogin(Player* player)
{
    if (!player)
        return;

    if (player->GetSession() && player->GetSession()->IsHeadless())
        return;

    if (sABConfig.IsAnnouncementEnabled() && sABConfig.IsGlobalEnabled())
    {
        ChatHandler(player).SendSysMessage("This server is running the |cff4CFF00AutoBalance |rmodule.");
    }

    sAutoBalanceMgr.SendFullSyncToPlayer(player);
}

void AutoBalancePlayerScript::OnLogout(Player* player)
{
    sAutoBalanceMgr.HandlePlayerLogout(player);
}

void AutoBalancePlayerScript::OnLevelChanged(Player* player, uint8 /*oldLevel*/)
{
    if (!player || !player->IsInWorld())
        return;

    Map* map = player->GetMap();
    if (map && map->IsDungeon())
        sAutoBalanceMgr.HandlePlayerLevelChanged(map, player);
}

void AutoBalancePlayerScript::OnGiveXP(Player* player, uint32& amount, Unit* victim)
{
    if (!player || !victim || amount == 0)
        return;

    if (!sABConfig.IsRewardScalingXPEnabled() && !sABConfig.IsPresetsEnabled())
        return;

    if (!victim->IsCreature())
        return;

    Creature* creature = static_cast<Creature*>(victim);
    Map* map = creature->GetMap();
    if (!map || !map->IsDungeon())
        return;

    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!mapInfo || !mapInfo->enabled)
        return;

    AutoBalanceManager::CreatureInfoPtr cInfo = sAutoBalanceMgr.GetCreatureInfo(creature);
    if (!cInfo)
        return;

    std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
    if (!cInfo->isActive || cInfo->xpModifier <= 0.0f)
        return;

    if (!sABConfig.IsRewardScalingXPEnabled())
    {
        if (std::fabs(cInfo->xpModifier - 1.0f) > 0.0001f)
            amount = std::max<uint32>(1u, static_cast<uint32>(std::round(static_cast<float>(amount) * cInfo->xpModifier)));
        return;
    }

    if (sABConfig.GetRewardScalingMethod() == AUTOBALANCE_SCALING_DYNAMIC)
    {
        amount = static_cast<uint32>(std::round(static_cast<float>(amount) * cInfo->xpModifier));
    }
    else if (sABConfig.GetRewardScalingMethod() == AUTOBALANCE_SCALING_FIXED)
    {
        uint32 const maxPlayers = AutoBalanceScaling::GetMapMaxPlayers(map);
        if (maxPlayers > 0)
        {
            float const ratio = static_cast<float>(mapInfo->playerCount) / static_cast<float>(maxPlayers);
            amount = static_cast<uint32>(std::round(static_cast<float>(amount) * cInfo->xpModifier * ratio));
        }
    }
}

void AutoBalancePlayerScript::OnMoneyChanged(Player* player, int32& amount)
{
    if (!player || amount <= 0)
        return;

    if (!sABConfig.IsRewardScalingMoneyEnabled() && !sABConfig.IsPresetsEnabled())
        return;

    Map* map = player->GetMap();
    if (!map || !map->IsDungeon())
        return;

    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!mapInfo)
        return;

    float presetGoldMult = 1.0f;
    uint8 playerCount = 0;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!mapInfo->enabled)
            return;
        presetGoldMult = AutoBalanceScaling::GetEffectiveGoldMultiplier(*mapInfo);
        playerCount = mapInfo->playerCount;
    }

    ObjectGuid const lootGuid = player->GetLootGuid();
    if (lootGuid.IsCreature())
    {
        uint64 const instanceKey = sAutoBalanceMgr.GetMapKey(map);
        AutoBalanceManager::CreatureInfoPtr cInfo = sAutoBalanceMgr.GetCreatureInfo(instanceKey, lootGuid);
        float moneyMod = sABConfig.IsRewardScalingMoneyEnabled() ? sABConfig.GetRewardScalingMoneyModifier() * presetGoldMult : presetGoldMult;
        if (cInfo)
        {
            std::lock_guard<std::recursive_mutex> creatureGuard(cInfo->stateLock);
            if (cInfo->isActive)
                moneyMod = cInfo->moneyModifier;
        }

        if (!sABConfig.IsRewardScalingMoneyEnabled())
        {
            if (std::fabs(moneyMod - 1.0f) > 0.0001f)
                amount = std::max<int32>(1, static_cast<int32>(std::round(static_cast<float>(amount) * moneyMod)));
            return;
        }

        if (sABConfig.GetRewardScalingMethod() == AUTOBALANCE_SCALING_DYNAMIC)
        {
            amount = static_cast<int32>(std::round(static_cast<float>(amount) * moneyMod));
        }
        else if (sABConfig.GetRewardScalingMethod() == AUTOBALANCE_SCALING_FIXED)
        {
            uint32 const maxPlayers = AutoBalanceScaling::GetMapMaxPlayers(map);
            if (maxPlayers > 0)
            {
                float const ratio = static_cast<float>(playerCount) / static_cast<float>(maxPlayers);
                amount = static_cast<int32>(std::round(static_cast<float>(amount) * moneyMod * ratio));
            }
        }
    }
    else
    {
        if (!sABConfig.IsRewardScalingMoneyEnabled())
            return;

        // Container / non-creature loot distribution in Fixed mode
        if (sABConfig.GetRewardScalingMethod() == AUTOBALANCE_SCALING_FIXED)
        {
            uint32 const maxPlayers = AutoBalanceScaling::GetMapMaxPlayers(map);
            if (maxPlayers > 0)
            {
                float const ratio = static_cast<float>(playerCount) / static_cast<float>(maxPlayers);
                amount = static_cast<int32>(std::round(static_cast<float>(amount) * ratio));
            }
        }
    }
}

void AutoBalancePlayerScript::OnReputationChange(Player* player, uint32 factionId, int32& standing)
{
    if (!player || !sABConfig.IsGlobalEnabled() || !sABConfig.IsPresetsEnabled() || !sABConfig.IsPresetsScaleReputation())
        return;

    Map* map = player->GetMap();
    if (!map || !map->IsDungeon())
        return;

    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!mapInfo)
        return;

    float repMult = 1.0f;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!mapInfo->enabled)
            return;
        repMult = AutoBalanceScaling::GetEffectiveRepMultiplier(*mapInfo);
    }

    if (std::fabs(repMult - 1.0f) <= 0.0001f)
        return;

    int32 const current = player->GetReputationMgr().GetReputation(factionId);
    int32 const delta = standing - current;
    if (delta <= 0)
        return;

    int32 const scaledDelta = std::max<int32>(1, static_cast<int32>(std::round(static_cast<float>(delta) * repMult)));
    int64 newStanding = static_cast<int64>(current) + static_cast<int64>(scaledDelta);
    if (newStanding > ReputationMgr::Reputation_Cap)
        newStanding = ReputationMgr::Reputation_Cap;
    else if (newStanding < ReputationMgr::Reputation_Bottom)
        newStanding = ReputationMgr::Reputation_Bottom;

    standing = static_cast<int32>(newStanding);
}

void AutoBalancePlayerScript::OnCreatureKill(Player* killer, Creature* killed)
{
    if (!killer || !killed || !sABConfig.IsRewardSystemEnabled())
        return;

    Map* map = killer->GetMap();
    if (!map || !map->IsDungeon())
        return;

    if (!AutoBalanceScaling::IsBoss(killed))
        return;

    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!mapInfo)
        return;

    std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
    if (!mapInfo->enabled || !sABConfig.IsLevelScalingEnabled())
        return;

    if (mapInfo->adjustedPlayerCount < sABConfig.GetMinPlayerReward())
        return;

    uint32 const rewardToken = map->IsRaid() ? sABConfig.GetRewardRaidToken() : sABConfig.GetRewardDungeonToken();
    if (!rewardToken)
        return;

    for (const auto& ref : map->GetPlayers())
    {
        Player* player = ref.getSource();
        if (!player || player->IsGameMaster() || player->GetLevel() < 60)
            continue;

        player->AddItem(rewardToken, 1);
    }
}

bool AutoBalancePlayerScript::OnAddonMessage(Player* from, std::string const& msg)
{
    if (!from || !from->GetSession() || from->GetSession()->IsHeadless())
        return false;

    if (msg.rfind("TW_AB\t", 0) != 0)
        return false;

    sAutoBalanceMgr.HandleAddonMessage(from, msg.substr(6));
    return true;
}

// --- AutoBalanceUnitScript ---------------------------------------------------

AutoBalanceUnitScript::AutoBalanceUnitScript()
    : UnitScript("AutoBalanceUnitScript", {
        UNITHOOK_MODIFY_MELEE_DAMAGE,
        UNITHOOK_MODIFY_SPELL_DAMAGE_TAKEN,
        UNITHOOK_MODIFY_HEAL_RECEIVED,
        UNITHOOK_ON_AURA_APPLY,
        UNITHOOK_ON_UNIT_ENTER_COMBAT,
        UNITHOOK_ON_UNIT_EXIT_COMBAT,
        UNITHOOK_ON_UNIT_UPDATE,
        UNITHOOK_ON_UNIT_DEATH
    })
{
}

void AutoBalanceUnitScript::ModifyMeleeDamage(Unit* target, Unit* attacker, uint32& damage)
{
    if (!target || !attacker || damage == 0)
        return;

    // Exclude players and player-owned attackers from PvE world-damage adjustment
    if (attacker->IsPlayer() || (attacker->GetOwner() && attacker->GetOwner()->IsPlayer()))
        return;

    if (!target->IsPlayer() && !(target->IsPet() && target->GetOwner() && target->GetOwner()->IsPlayer()))
        return;

    Map* map = target->GetMap();
    if (!map || !map->IsDungeon())
        return;

    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!mapInfo)
        return;

    // Tracked creatures have weapon damage adjusted directly in ApplyCreatureStats
    if (attacker->IsCreature())
    {
        Creature* creature = static_cast<Creature*>(attacker);
        AutoBalanceManager::CreatureInfoPtr cInfo = sAutoBalanceMgr.GetCreatureInfo(creature);
        if (cInfo)
        {
            std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
            if (cInfo->isActive)
                return;
        }
    }

    // Untracked attacker (environmental hazard, trap, untracked summon) striking a player or pet
    std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
    if (!mapInfo->enabled)
        return;

    float const mult = mapInfo->scaledWorldDamageMultiplier;
    if (mult != 1.0f)
        damage = std::max<uint32>(1, static_cast<uint32>(std::round(static_cast<float>(damage) * mult)));
}

void AutoBalanceUnitScript::ModifySpellDamageTaken(Unit* target, Unit* attacker, int32& damage, SpellEntry const* spellInfo)
{
    if (!target || !attacker || damage <= 0)
        return;

    // Exclude players and player-owned attackers from PvE damage adjustment
    if (attacker->IsPlayer() || (attacker->GetOwner() && attacker->GetOwner()->IsPlayer()))
        return;

    // Upstream exception checking
    if (spellInfo)
    {
        if (sABConfig.IsSpellToNeverModify(spellInfo->Id))
            return;
        if (sABConfig.IsSpellThatSpendsPlayerHealth(spellInfo->Id))
            return;
    }

    if (!target->IsPlayer() && !(target->IsPet() && target->GetOwner() && target->GetOwner()->IsPlayer()))
        return;

    Map* map = target->GetMap();
    if (!map || !map->IsDungeon())
        return;

    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!mapInfo)
        return;

    bool isPercentSpell = false;
    if (spellInfo)
    {
        for (uint32 i = 0; i < 3; ++i)
        {
            if (spellInfo->EffectApplyAuraName[i] == SPELL_AURA_PERIODIC_DAMAGE_PERCENT)
            {
                isPercentSpell = true;
                break;
            }
        }
    }

    bool hasMultiplier = false;
    float mult = 1.0f;

    if (attacker->IsCreature())
    {
        Creature* creature = static_cast<Creature*>(attacker);
        AutoBalanceManager::CreatureInfoPtr cInfo = sAutoBalanceMgr.GetCreatureInfo(creature);
        if (cInfo)
        {
            std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
            if (cInfo->isActive)
            {
                mult = isPercentSpell ? cInfo->damageMultiplier : cInfo->scaledDamageMultiplier;
                hasMultiplier = true;
            }
        }
    }

    // Explicitly distinguish tracked source from untracked source.
    // A tracked multiplier of 1.0 must not select the unrelated world multiplier.
    if (!hasMultiplier)
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (mapInfo->enabled)
        {
            mult = isPercentSpell ? mapInfo->worldDamageMultiplier : mapInfo->scaledWorldDamageMultiplier;
            hasMultiplier = true;
        }
    }

    if (hasMultiplier && mult != 1.0f)
        damage = std::max(1, static_cast<int32>(std::round(static_cast<float>(damage) * mult)));
}

void AutoBalanceUnitScript::ModifyHealReceived(Unit* target, Unit* healer, uint32& heal, SpellEntry const* spellInfo)
{
    if (!target || !healer || heal == 0)
        return;

    if (spellInfo && sABConfig.IsSpellToNeverModify(spellInfo->Id))
        return;

    if (!target->IsCreature() || healer->IsPlayer())
        return;

    Creature* creature = static_cast<Creature*>(target);
    Map* map = creature->GetMap();
    if (!map || !map->IsDungeon())
        return;

    AutoBalanceManager::CreatureInfoPtr cInfo = sAutoBalanceMgr.GetCreatureInfo(creature);
    if (cInfo)
    {
        std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
        if (cInfo->isActive && cInfo->scaledHealthMultiplier != 1.0f)
            heal = std::max(1u, static_cast<uint32>(std::round(static_cast<float>(heal) * cInfo->scaledHealthMultiplier)));
    }
}

void AutoBalanceUnitScript::OnAuraApply(Unit* unit, Aura* aura)
{
    if (!unit || !aura)
        return;

    if (!unit->IsPlayer())
        return;

    SpellAuraHolder* holder = aura->GetHolder();
    if (!holder)
        return;

    Unit* caster = holder->GetCaster();
    if (!caster || !caster->IsCreature())
        return;

    Creature* creature = static_cast<Creature*>(caster);
    Map* map = creature->GetMap();
    if (!map || !map->IsDungeon())
        return;

    AutoBalanceManager::CreatureInfoPtr cInfo = sAutoBalanceMgr.GetCreatureInfo(creature);
    if (!cInfo)
        return;

    std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
    if (!cInfo->isActive || cInfo->ccDurationMultiplier == 1.0f)
        return;

    bool const isCC = holder->HasMechanic(MECHANIC_CHARM) ||
                      holder->HasMechanic(MECHANIC_DISORIENTED) ||
                      holder->HasMechanic(MECHANIC_FEAR) ||
                      holder->HasMechanic(MECHANIC_ROOT) ||
                      holder->HasMechanic(MECHANIC_SILENCE) ||
                      holder->HasMechanic(MECHANIC_SLEEP) ||
                      holder->HasMechanic(MECHANIC_STUN) ||
                      holder->HasMechanic(MECHANIC_FREEZE) ||
                      holder->HasMechanic(MECHANIC_KNOCKOUT) ||
                      holder->HasMechanic(MECHANIC_POLYMORPH) ||
                      holder->HasMechanic(MECHANIC_BANISH) ||
                      holder->HasMechanic(MECHANIC_SHACKLE) ||
                      holder->HasMechanic(MECHANIC_HORROR);

    if (isCC && !holder->IsPermanent())
    {
        int32 const curDuration = holder->GetAuraDuration();
        int32 const maxDuration = holder->GetAuraMaxDuration();
        if (curDuration > 0)
        {
            int32 const newCur = static_cast<int32>(std::round(static_cast<float>(curDuration) * cInfo->ccDurationMultiplier));
            int32 const newMax = static_cast<int32>(std::round(static_cast<float>(maxDuration) * cInfo->ccDurationMultiplier));
            holder->SetAuraDuration(std::max(1000, newCur));
            holder->SetAuraMaxDuration(std::max(1000, newMax));
        }
    }
}

void AutoBalanceUnitScript::OnUnitEnterCombat(Unit* unit, Unit* victim)
{
    sAutoBalanceMgr.OnUnitEnterCombat(unit, victim);
}

void AutoBalanceUnitScript::OnUnitExitCombat(Unit* unit)
{
    sAutoBalanceMgr.OnUnitExitCombat(unit);
}

void AutoBalanceUnitScript::OnUnitUpdate(Unit* unit, uint32 /*diff*/)
{
    if (!sABConfig.IsGlobalEnabled() || !unit || !unit->IsCreature())
        return;

    Map* map = unit->GetMap();
    if (!map || !map->IsDungeon())
        return;

    Creature* creature = static_cast<Creature*>(unit);
    if (!creature->IsAlive())
        return;

    AutoBalanceManager::CreatureInfoPtr cInfo = sAutoBalanceMgr.GetCreatureInfo(creature);
    if (cInfo)
    {
        bool wasDead = false;
        bool isActive = false;
        {
            std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
            wasDead = cInfo->wasAliveNowDead;
            isActive = cInfo->isActive;
        }
        if (wasDead)
        {
            sAutoBalanceMgr.OnCreatureRespawn(creature);
            return;
        }
        if (isActive)
            return;
    }

    sAutoBalanceMgr.OnCreatureAdd(creature);
}

void AutoBalanceUnitScript::OnUnitDeath(Unit* unit, Unit* /*killer*/)
{
    if (!unit || !unit->IsCreature())
        return;

    Creature* creature = static_cast<Creature*>(unit);
    sAutoBalanceMgr.OnCreatureDeath(creature);

    if (!sABConfig.IsGlobalEnabled() || !sABConfig.IsPresetsEnabled() || !sABConfig.IsPresetsScaleLoot())
        return;

    if (creature->loot.items.empty())
        return;

    Map* map = creature->GetMap();
    if (!map || !map->IsDungeon())
        return;

    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!mapInfo)
        return;

    float dropRate = 1.0f;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!mapInfo->enabled)
            return;
        dropRate = AutoBalanceScaling::GetEffectiveDropRate(*mapInfo);
    }

    if (dropRate >= 0.999f)
        return;

    if (!sAutoBalanceMgr.IsCreatureScaled(creature))
        return;

    for (LootItem& item : creature->loot.items)
    {
        if (item.is_looted || item.is_blocked || item.needs_quest || item.freeforall || item.conditionId)
            continue;

        ItemPrototype const* proto = sObjectMgr.GetItemPrototype(item.itemid);
        if (proto && (proto->Class == ITEM_CLASS_QUEST || proto->StartQuest != 0))
            continue;

        if (!roll_chance_f(dropRate * 100.0f))
        {
            item.is_looted = true;
            if ((!proto || !(proto->Flags & ITEM_FLAG_PARTY_LOOT)) && creature->loot.unlootedCount > 0)
                --creature->loot.unlootedCount;
        }
    }

    if (creature->loot.isLooted())
        creature->RemoveFlag(UNIT_DYNAMIC_FLAGS, UNIT_DYNFLAG_LOOTABLE);
}

// --- AutoBalanceAllMapScript -------------------------------------------------

AutoBalanceAllMapScript::AutoBalanceAllMapScript()
    : AllMapScript("AutoBalanceAllMapScript")
{
}

void AutoBalanceAllMapScript::OnPlayerEnterAll(Map* map, Player* player)
{
    sAutoBalanceMgr.OnPlayerEnter(map, player);
}

void AutoBalanceAllMapScript::OnPlayerLeaveAll(Map* map, Player* player)
{
    sAutoBalanceMgr.OnPlayerLeave(map, player);
}

void AutoBalanceAllMapScript::OnDestroyMap(Map* map)
{
    sAutoBalanceMgr.OnMapDestroy(map);
}

void AutoBalanceAllMapScript::OnMapUpdate(Map* map, uint32 diff)
{
    sAutoBalanceMgr.OnMapUpdate(map, diff);
}

// --- AutoBalanceLootScript ---------------------------------------------------

AutoBalanceLootScript::AutoBalanceLootScript()
    : LootScript("AutoBalanceLootScript")
{
}

void AutoBalanceLootScript::OnBeforeLootItemAdded(LootStoreItem& storeItem, Loot& loot)
{
    if (s_inBonusLootGeneration)
        return;

    if (!sABConfig.IsGlobalEnabled() || !sABConfig.IsPresetsEnabled() || !sABConfig.IsPresetsScaleLoot())
        return;

    if (storeItem.needs_quest || storeItem.mincountOrRef <= 0 || storeItem.maxcount <= storeItem.mincountOrRef)
        return;

    WorldObject const* target = loot.GetLootTarget();
    if (!target || target->GetTypeId() != TYPEID_UNIT)
        return;

    Map* map = target->GetMap();
    if (!map || !map->IsDungeon())
        return;

    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!mapInfo)
        return;

    float dropRate = 1.0f;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!mapInfo->enabled)
            return;
        dropRate = AutoBalanceScaling::GetEffectiveDropRate(*mapInfo);
    }

    if (dropRate < 0.999f)
    {
        uint32 const minC = static_cast<uint32>(storeItem.mincountOrRef);
        uint32 const scaledMax = std::max(minC, static_cast<uint32>(std::round(static_cast<float>(storeItem.maxcount) * dropRate)));
        storeItem.maxcount = static_cast<uint8>(std::min<uint32>(255u, scaledMax));
    }
}

bool AutoBalanceLootScript::OnBeforeLootGenerated(Loot& loot, uint32 /*lootId*/, LootTemplate const& lootTemplate,
    LootStore const& lootStore, Player const* lootOwner, bool /*personal*/,
    bool /*noEmptyError*/, WorldObject const* looted)
{
    if (s_inBonusLootGeneration)
        return false;

    if (!sABConfig.IsGlobalEnabled() || !sABConfig.IsPresetsEnabled() || !sABConfig.IsPresetsScaleLoot())
        return false;

    if (&lootStore != &LootTemplates_Creature)
        return false;

    if (!lootOwner || !looted || looted->GetTypeId() != TYPEID_UNIT)
        return false;

    Creature* creature = const_cast<Creature*>(static_cast<Creature const*>(looted));
    Map* map = creature->GetMap();
    if (!map || !map->IsDungeon())
        return false;

    AutoBalanceManager::MapInfoPtr mapInfo = sAutoBalanceMgr.GetMapInfo(map);
    if (!mapInfo)
        return false;

    AutoBalanceManager::CreatureInfoPtr cInfo = sAutoBalanceMgr.GetCreatureInfo(creature);
    bool isActive = false;
    bool isBoss = false;
    if (cInfo)
    {
        std::lock_guard<std::recursive_mutex> guard(cInfo->stateLock);
        isActive = cInfo->isActive;
        isBoss = cInfo->isBoss;
    }
    else
    {
        isActive = AutoBalanceScaling::IsCreatureRelevant(creature);
        isBoss = AutoBalanceScaling::IsBoss(creature);
    }

    if (!isActive)
        return false;

    float dropRate = 1.0f;
    uint32 extraBossRolls = 0;
    uint32 minBonusQuality = 2;
    {
        std::lock_guard<std::recursive_mutex> guard(mapInfo->stateLock);
        if (!mapInfo->enabled)
            return false;
        dropRate = AutoBalanceScaling::GetEffectiveDropRate(*mapInfo);
        extraBossRolls = isBoss ? AutoBalanceScaling::GetEffectiveExtraBossRolls(*mapInfo) : 0u;
        minBonusQuality = AutoBalanceScaling::GetEffectiveMinBonusQuality(*mapInfo);
    }

    uint32 dropBonusRolls = 0;
    if (dropRate > 1.001f)
    {
        float const extraChance = dropRate - 1.0f;
        dropBonusRolls = static_cast<uint32>(std::floor(extraChance));
        float const rem = extraChance - static_cast<float>(dropBonusRolls);
        if (rem > 0.001f && roll_chance_f(rem * 100.0f))
            ++dropBonusRolls;
    }

    if (dropBonusRolls == 0 && extraBossRolls == 0)
        return false;

    uint32 const maxBonusItems = isBoss ? 6u : 3u;
    uint32 bonusAdded = 0;

    BonusLootGuard guard;

    auto const canAddBonusItem = [&](LootItem const& bItem, uint32 minQualityFilter) -> bool
    {
        if (bItem.needs_quest)
            return false;

        ItemPrototype const* proto = sObjectMgr.GetItemPrototype(bItem.itemid);
        if (!proto || proto->Class == ITEM_CLASS_QUEST || proto->StartQuest != 0)
            return false;

        if (proto->Quality < minQualityFilter)
            return false;

        if (proto->MaxCount == 1)
        {
            for (LootItem const& existing : loot.items)
            {
                if (existing.itemid == bItem.itemid)
                    return false;
            }
        }

        return true;
    };

    auto const pushBonusItem = [&](LootItem const& bItem)
    {
        ItemPrototype const* proto = sObjectMgr.GetItemPrototype(bItem.itemid);
        loot.items.push_back(bItem);
        if (!bItem.conditionId && (!proto || !(proto->Flags & ITEM_FLAG_PARTY_LOOT)))
            ++loot.unlootedCount;
        ++bonusAdded;
    };

    auto const performRoll = [&](uint32 minQualityFilter, uint32 maxItemsForThisRoll, uint32 preferredMinQuality)
    {
        if (bonusAdded >= maxBonusItems || loot.items.size() >= MAX_NR_LOOT_ITEMS || maxItemsForThisRoll == 0)
            return;

        Loot bonusLoot(looted);
        bonusLoot.SetTeam(Team(loot.GetTeam()));
        bonusLoot.ProcessLootTemplate(lootTemplate, lootStore, lootOwner);

        uint32 addedThisRoll = 0;
        if (preferredMinQuality > minQualityFilter)
        {
            for (LootItem const& bItem : bonusLoot.items)
            {
                if (addedThisRoll >= maxItemsForThisRoll || bonusAdded >= maxBonusItems || loot.items.size() >= MAX_NR_LOOT_ITEMS)
                    break;
                if (!canAddBonusItem(bItem, preferredMinQuality))
                    continue;
                pushBonusItem(bItem);
                ++addedThisRoll;
            }
        }

        for (LootItem const& bItem : bonusLoot.items)
        {
            if (addedThisRoll >= maxItemsForThisRoll || bonusAdded >= maxBonusItems || loot.items.size() >= MAX_NR_LOOT_ITEMS)
                break;
            if (!canAddBonusItem(bItem, minQualityFilter))
                continue;
            if (preferredMinQuality > minQualityFilter)
            {
                ItemPrototype const* proto = sObjectMgr.GetItemPrototype(bItem.itemid);
                if (proto && proto->Quality >= preferredMinQuality)
                    continue;
            }
            pushBonusItem(bItem);
            ++addedThisRoll;
        }
    };

    // Each probabilistic dropRate > 1.0 hit yields at most 1 extra drop (preferring minBonusQuality on bosses).
    for (uint32 i = 0; i < dropBonusRolls; ++i)
        performRoll(ITEM_QUALITY_POOR, 1u, isBoss ? minBonusQuality : ITEM_QUALITY_POOR);

    for (uint32 i = 0; i < extraBossRolls; ++i)
        performRoll(minBonusQuality, maxBonusItems, minBonusQuality);

    // Never suppress base loot generation (core or mod-twow-quest-party-loot)
    return false;
}

// --- AutoBalanceServerScript -------------------------------------------------

AutoBalanceServerScript::AutoBalanceServerScript()
    : ServerScript("AutoBalanceServerScript", { SERVERHOOK_CAN_PACKET_RECEIVE })
{
}

bool AutoBalanceServerScript::CanPacketReceive(WorldSession* session, WorldPacket const& packet)
{
    if (packet.GetOpcode() != CMSG_MESSAGECHAT)
        return true;

    if (!session || session->IsHeadless())
        return true;

    if (!sWorld.getConfig(CONFIG_BOOL_ADDON_CHANNEL))
        return true;

    if (packet.size() < sizeof(uint32) * 2)
        return true;

    try
    {
        WorldPacket pkt(packet);
        pkt.rpos(0);

        uint32 type = 0;
        uint32 lang = 0;
        pkt >> type >> lang;

        if (lang != LANG_ADDON)
            return true;

        std::string msg;
        switch (type)
        {
            case CHAT_MSG_CHANNEL:
            {
                std::string channel;
                pkt >> channel;
                pkt >> msg;
                break;
            }
            case CHAT_MSG_PARTY:
            case CHAT_MSG_GUILD:
            case CHAT_MSG_OFFICER:
            case CHAT_MSG_RAID:
            case CHAT_MSG_RAID_LEADER:
            case CHAT_MSG_RAID_WARNING:
            case CHAT_MSG_BATTLEGROUND:
            case CHAT_MSG_BATTLEGROUND_LEADER:
            {
                pkt >> msg;
                break;
            }
            default:
                return true;
        }

        if (msg.rfind("TW_AB\t", 0) != 0)
            return true;

        Player* player = session->GetPlayer();
        if (player && player->IsInWorld())
            sAutoBalanceMgr.HandleAddonMessage(player, msg.substr(6));

        return false;
    }
    catch (...)
    {
        return true;
    }
}
