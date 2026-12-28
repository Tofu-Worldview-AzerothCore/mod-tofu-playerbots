/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: how an elite unit judges a fight with players, as plain functions that compile and run alone. The
// fight itself is TofuEliteFights. Odds are 0 to 1. They compare how long each side lasts against the other; more
// fighters add damage and health both, so numbers count twice. They are an estimate, not a measured chance to win.

#ifndef _PLAYERBOT_TOFUELITEJUDGEMENT_H
#define _PLAYERBOT_TOFUELITEJUDGEMENT_H

#include "Define.h"

namespace TofuElites
{
struct Fighter
{
    uint32 level = 80;
    float health = 0.0f;     // points
    float gearScore = 0.0f;  // PlayerbotAI::GetMixedGearScore
    float manaPct = 100.0f;  // 100 for a class that does not live by its mana
    bool healer = false;
    bool tank = false;
    bool fightsMonsters = false;
};

struct Side
{
    float health = 0.0f;
    float damage = 0.0f;   // per second
    float healing = 0.0f;  // per second
    uint32 count = 0;
};

void Add(Side& side, Fighter const& fighter);

// What happens in the fight: the share of each side's present health that it loses per second, and for how long it is
// watched.
struct Course
{
    float ownLoss = 0.0f;
    float enemyLoss = 0.0f;
    float seconds = 0.0f;
};

// The odds of `own` before a fight, or in one when `course` is given.
float Odds(Side const& own, Side const& enemies, Course const* course = nullptr);

// From which odds a unit attacks, and below which it leaves. `tenacity`: 0 stubborn, 1 steady, 2 flighty; `appetite`:
// the kills it wants, 2 on average.
struct Caution
{
    float attack = 0.55f;
    float leave = 0.35f;
};
Caution CautionOf(bool aggressive, uint32 tenacity, uint32 appetite);

// Whether a member lands the kill before it is killed itself: one hit is enough, and it outlives that hit.
bool CanFinish(float ownHealth, float enemyDamage, float targetHealth, float ownDamage);

// The lower, the better a target: seconds to kill it, less for a healer and for the present target, more with distance.
float TargetCost(float health, float damage, float distance, bool healer, bool present);
}  // namespace TofuElites

#endif
