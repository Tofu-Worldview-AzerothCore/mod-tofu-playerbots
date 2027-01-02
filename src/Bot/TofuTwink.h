/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: what tiers 6 to 9 mean below level 80, for a bot a module gears under TofuGearTiers::ScopedTier (battleground class bots): heirlooms, professions, every slot, enchants at any level, and the best obtainable items of any required level. Rolled random bots never get here.

#ifndef _PLAYERBOT_TOFUTWINK_H
#define _PLAYERBOT_TOFUTWINK_H

#include "Define.h"

#include <vector>

class Player;

namespace TofuTwink
{
// A scoped tier of 6 or more below level 80.
bool Applies(Player* bot, uint32 tier);

// Professions at the highest skill the level allows, and from tier 7 the Warsong Gulch reputation at honored. Before gearing, because items ask for them. Any scoped tier of 6 or more, level 80 included.
void Prepare(Player* bot, uint32 tier);

// Whether this slot is gearing from heirlooms this time: never below tier 7, always at tier 9.
bool RollHeirloom(uint32 tier);

// Obtainable heirlooms of these inventory types.
std::vector<uint32> Heirlooms(std::vector<uint32> const& inventoryTypes);

// The percentage of candidates a search passes over, for variety: 25 at tier 6, none at tier 9.
uint32 SkipChance(uint32 tier);

// Whether a player can get this enchant spell: a profession teaches it, or an obtainable item casts it.
bool EnchantObtainable(uint32 spellId);
}  // namespace TofuTwink

#endif
