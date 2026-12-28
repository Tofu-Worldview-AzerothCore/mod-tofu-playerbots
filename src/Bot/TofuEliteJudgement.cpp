/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuEliteJudgement.h"

#include <algorithm>
#include <cmath>

namespace TofuElites
{
namespace
{
constexpr float DAMAGE_AT_80 = 1500.0f;  // per second, with average gear
constexpr float AVERAGE_GEAR = 250.0f;   // GetMixedGearScore at level 80
constexpr float MIN_GEAR = 0.4f;
constexpr float MAX_GEAR = 2.0f;
constexpr float HEALER_DAMAGE = 0.25f;  // of a damage dealer's
constexpr float HEALER_HEALING = 0.6f;
constexpr float TANK_DAMAGE = 0.6f;
constexpr float BUSY_DAMAGE = 0.7f;  // the rest goes to its monsters
constexpr float LOW_MANA = 30.0f;    // below this the output falls with it
constexpr float MIN_MANA_OUTPUT = 0.3f;
constexpr float MIN_DAMAGE_SHARE = 0.25f;  // healing never stops more of the damage than this leaves
constexpr float STEEPNESS = 1.5f;          // how sure a given advantage makes it
constexpr float MIN_LOSS = 0.003f;         // per second; below this a side loses nothing worth counting
constexpr float COURSE_AFTER = 3.0f;       // seconds before the course counts
constexpr float COURSE_FULL = 10.0f;       // and until it counts most
constexpr float COURSE_SHARE = 0.7f;
constexpr float HIT_SECONDS = 1.0f;  // one hit does about this many seconds of damage
constexpr float SURVIVE_SECONDS = 1.5f;
constexpr float FREE_DISTANCE = 10.0f;
}  // namespace

void Add(Side& side, Fighter const& fighter)
{
    float const levels = static_cast<float>(fighter.level) / 80.0f;
    float output = DAMAGE_AT_80 * levels * levels * levels *
                   std::clamp(fighter.gearScore / (AVERAGE_GEAR * std::max(levels, 0.1f)), MIN_GEAR, MAX_GEAR);
    if (fighter.manaPct < LOW_MANA)
        output *= std::max(MIN_MANA_OUTPUT, fighter.manaPct / LOW_MANA);
    if (fighter.fightsMonsters)
        output *= BUSY_DAMAGE;

    side.health += fighter.health;
    side.damage += output * (fighter.healer ? HEALER_DAMAGE : fighter.tank ? TANK_DAMAGE : 1.0f);
    if (fighter.healer)
        side.healing += output * HEALER_HEALING;
    ++side.count;
}

float Odds(Side const& own, Side const& enemies, Course const* course)
{
    if (!enemies.count || enemies.health <= 0.0f)
        return 1.0f;
    if (!own.count || own.health <= 0.0f)
        return 0.0f;

    auto const effective = [](Side const& attacker, Side const& defender)
    { return std::max({attacker.damage - defender.healing, attacker.damage * MIN_DAMAGE_SHARE, 1.0f}); };

    // The logarithm of how much longer the own side lasts than the enemies.
    float advantage = std::log((own.health * effective(own, enemies)) / (enemies.health * effective(enemies, own)));
    if (course && course->seconds > COURSE_AFTER)
    {
        float const seen = std::log(std::max(course->enemyLoss, MIN_LOSS) / std::max(course->ownLoss, MIN_LOSS));
        float const share =
            COURSE_SHARE * std::min(1.0f, (course->seconds - COURSE_AFTER) / (COURSE_FULL - COURSE_AFTER));
        advantage += share * (seen - advantage);
    }
    return 1.0f / (1.0f + std::exp(-STEEPNESS * advantage));
}

Caution CautionOf(bool aggressive, uint32 tenacity, uint32 appetite)
{
    float const care =
        (static_cast<float>(std::min<uint32>(tenacity, 2)) - 1.0f) * 0.05f;  // -0.05 stubborn, 0.05 flighty
    float const hunger = std::clamp(static_cast<float>(appetite) - 2.0f, -1.0f, 1.0f) * 0.02f;

    Caution caution;
    caution.attack += care - hunger;
    caution.leave += care - hunger + (aggressive ? 0.0f : 0.05f);
    return caution;
}

bool CanFinish(float ownHealth, float enemyDamage, float targetHealth, float ownDamage)
{
    return targetHealth <= ownDamage * HIT_SECONDS && ownHealth > enemyDamage * SURVIVE_SECONDS;
}

float TargetCost(float health, float damage, float distance, bool healer, bool present)
{
    float cost = health / std::max(damage, 1.0f);
    if (healer)
        cost *= 0.5f;
    if (present)
        cost *= 0.7f;
    return cost * (1.0f + std::max(0.0f, distance - FREE_DISTANCE) / 20.0f);
}
}  // namespace TofuElites
