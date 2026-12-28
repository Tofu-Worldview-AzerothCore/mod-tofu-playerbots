/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuTemperamentStrategy.h"

#include "Creature.h"
#include "GameGraveyard.h"
#include "Playerbots.h"
#include "TofuEliteFights.h"
#include "TofuRecovery.h"
#include "TofuTemperament.h"
#include "Timer.h"
#include "TravelMgr.h"

#include <algorithm>
#include <cmath>

namespace
{
constexpr float ACTION_RUN = ACTION_DISPEL + 6.0f;  // over attacks and normal heals, under emergency spells
constexpr float RUN_STEP = 30.0f;
constexpr uint32 RUN_STEP_MS = 3500;
constexpr float ENEMY_RANGE = 80.0f;
constexpr float SHELTER_RANGE = 600.0f;  // a farther guard, flight master, or graveyard is no help
constexpr float SHELTER_REACHED = 10.0f;
constexpr float RECOVER_RANGE = 60.0f;               // bots attack enemy players from this far
constexpr uint32 KEEP_AWAY_MS = 20 * IN_MILLISECONDS;  // the longest way away from them before it eats
constexpr uint32 RECOVER_GAP_MS = 30 * IN_MILLISECONDS;  // a longer pause is a new recovery; a meal takes up to 20 s
constexpr float ELITE_ATTACK_RANGE = 40.0f;   // closer than this, with line of sight, the combat engine takes over
constexpr float ELITE_CHASE_RANGE = 200.0f;

// The nearest friendly guard in sight, flight master, or graveyard.
bool FindShelter(Player* bot, GuidVector const& npcs, float& x, float& y)
{
    float best = SHELTER_RANGE;
    bool found = false;
    auto const consider = [&](float px, float py)
    {
        float const distance = bot->GetExactDist2d(px, py);
        if (distance >= best)
            return;
        best = distance;
        x = px;
        y = py;
        found = true;
    };

    for (ObjectGuid const& guid : npcs)
    {
        Creature* npc = ObjectAccessor::GetCreature(*bot, guid);
        if (npc && npc->IsAlive() && npc->IsGuard() && npc->IsFriendlyTo(bot))
            consider(npc->GetPositionX(), npc->GetPositionY());
    }
    if (found)
        return true;

    if (auto const* flightMaster = sTravelMgr.GetNearestFlightMasterInfo(bot))
        consider(flightMaster->pos.GetPositionX(), flightMaster->pos.GetPositionY());
    if (GraveyardStruct const* grave = sGraveyard->GetClosestGraveyard(bot, bot->GetTeamId()))
        if (grave->Map == bot->GetMapId())
            consider(grave->x, grave->y);
    return found;
}
}  // namespace

void TofuTemperamentStrategy::InitTriggers(std::vector<TriggerNode*>& triggers)
{
    triggers.push_back(new TriggerNode(
        "tofu run", {NextAction("tofu slip away", ACTION_RUN + 1.0f), NextAction("tofu run", ACTION_RUN)}));
    triggers.push_back(new TriggerNode("tofu keep distance", {NextAction("tofu run", ACTION_HIGH + 6)}));
    triggers.push_back(new TriggerNode("tofu recover", {NextAction("tofu recover", ACTION_RUN), NextAction("eat", ACTION_RUN - 0.1f), NextAction("drink", ACTION_RUN - 0.2f)}));
    triggers.push_back(new TriggerNode("tofu elite fight", {NextAction("tofu elite fight", ACTION_HIGH + 5)}));
    triggers.push_back(new TriggerNode("tofu greet", {NextAction("tofu greet", ACTION_RUN)}));
}

bool TofuRunTrigger::IsActive() { return TofuTemperament::UpdateRunning(bot); }

bool TofuKeepDistanceTrigger::IsActive()
{
    return bot->IsAlive() && !bot->IsInCombat() && !bot->IsInFlight() && TofuElites::KeepsDistance(bot);
}

bool TofuRecoverTrigger::IsActive() { return TofuTemperament::UpdateRecovery(bot); }

bool TofuGreetTrigger::IsActive() { return !bot->IsInCombat() && TofuTemperament::Applies(bot); }

bool TofuGreetAction::Execute(Event /*event*/) { return TofuTemperament::GreetNearbyPlayer(bot); }

// The enemy of the bot's unit that it can go for now, or nullptr.
static Player* EliteFoe(Player* bot)
{
    if (!bot->IsAlive() || bot->IsInCombat() || bot->IsInFlight())
        return nullptr;

    ObjectGuid const foe = TofuElites::FoeOf(bot);
    Player* enemy = foe ? ObjectAccessor::GetPlayer(*bot, foe) : nullptr;
    if (!enemy || !enemy->IsAlive() || !enemy->IsPvP() || !bot->IsWithinDist(enemy, ELITE_CHASE_RANGE) ||
        !bot->IsValidAttackTarget(enemy))
        return nullptr;
    return enemy;
}

bool TofuEliteFightTrigger::IsActive()
{
    Player* enemy = EliteFoe(bot);
    if (!enemy || PlayerbotAI::IsHeal(bot))
        return false;

    return TofuElites::MayEngage(bot, enemy);
}

bool TofuEliteFightAction::Execute(Event /*event*/)
{
    Player* enemy = EliteFoe(bot);
    if (!enemy)
        return false;
    if (bot->IsWithinDist(enemy, ELITE_ATTACK_RANGE) && bot->IsWithinLOSInMap(enemy))
        return Attack(enemy);
    return MoveNear(enemy, ELITE_ATTACK_RANGE / 2.0f);
}

bool TofuSlipAwayAction::isUseful()
{
    return TofuElites::IsLeaving(bot) && !bot->HasUnitState(UNIT_STATE_DIED) && !bot->HasStealthAura() &&
           !bot->HasInvisibilityAura();
}

bool TofuSlipAwayAction::Execute(Event /*event*/)
{
    for (char const* name : {"vanish", "shadowmeld", "feign death", "invisibility", "stealth", "prowl"})
        if (botAI->HasSpell(name) && botAI->CanCastSpell(name, bot) && botAI->CastSpell(name, bot))
        {
            bot->AttackStop();
            return true;
        }
    return false;
}

bool TofuRunAction::Execute(Event /*event*/)
{
    // Feigning death ends with the first step.
    if (bot->IsInCombat() && bot->HasUnitState(UNIT_STATE_DIED))
        return true;

    // One step at a time; the trigger decides when to stop. Any other movement is replaced.
    uint32 const now = getMSTime();
    if (now < _stepUntil && bot->isMoving() && !bot->GetVictim())
        return true;

    Player* enemy = TofuTemperament::NearestEnemy(bot, ENEMY_RANGE);
    if (!enemy)
        return false;

    float dx = bot->GetPositionX() - enemy->GetPositionX();
    float dy = bot->GetPositionY() - enemy->GetPositionY();
    float length = std::sqrt(dx * dx + dy * dy);
    if (length < 0.1f)
    {
        dx = std::cos(bot->GetOrientation() + static_cast<float>(M_PI));
        dy = std::sin(bot->GetOrientation() + static_cast<float>(M_PI));
        length = 1.0f;
    }
    dx /= length;
    dy /= length;

    float step = RUN_STEP;
    float shelterX = 0.0f;
    float shelterY = 0.0f;
    if (FindShelter(bot, AI_VALUE(GuidVector, "nearest npcs"), shelterX, shelterY))
    {
        float const sx = shelterX - bot->GetPositionX();
        float const sy = shelterY - bot->GetPositionY();
        float const distance = std::sqrt(sx * sx + sy * sy);
        // Only a shelter that does not lie past the enemy.
        if (distance > SHELTER_REACHED && (sx * dx + sy * dy) / distance > -0.3f)
        {
            dx = sx / distance;
            dy = sy / distance;
            step = std::min(step, distance);
        }
    }

    float const x = bot->GetPositionX() + dx * step;
    float const y = bot->GetPositionY() + dy * step;
    float z = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);

    if (bot->IsNonMeleeSpellCast(false))
        bot->InterruptNonMeleeSpells(false);
    bot->AttackStop();

    if (!MoveTo(bot->GetMapId(), x, y, z, false, false, false, false, MovementPriority::MOVEMENT_FORCED))
        return false;

    _stepUntil = now + RUN_STEP_MS;
    return true;
}

bool TofuRecoverAction::Execute(Event event)
{
    uint32 const now = getMSTime();
    if (!_last || getMSTimeDiff(_last, now) > RECOVER_GAP_MS)
        _keepAwayUntil = now + KEEP_AWAY_MS;
    _last = now;

    if (Pet* pet = bot->GetPet(); pet && pet->GetVictim())
        botAI->PetFollow();
    if (botAI->GetState() == BOT_STATE_COMBAT)
        return botAI->DoSpecificAction("drop target", Event(), true);  // to the other engine

    if (now < _keepAwayUntil && !botAI->HasAura("shadowmeld", bot))
    {
        if (TofuElites::IsLeaving(bot) && !bot->HasStealthAura())
            for (char const* name : {"stealth", "prowl"})
                if (botAI->HasSpell(name) && botAI->CanCastSpell(name, bot) && botAI->CastSpell(name, bot))
                    return true;

        Player* enemy = TofuTemperament::NearestEnemy(bot, RECOVER_RANGE);
        if (enemy && bot->IsWithinLOSInMap(enemy) && TofuRunAction::Execute(event))
            return true;
    }

    // Nobody eats on a mount or in an animal's form.
    if (bot->IsMounted())
        bot->RemoveAurasByType(SPELL_AURA_MOUNTED);
    if (bot->getClass() == CLASS_DRUID && bot->GetShapeshiftForm() != FORM_NONE)
        bot->RemoveAurasByType(SPELL_AURA_MOD_SHAPESHIFT);
    return false;
}
