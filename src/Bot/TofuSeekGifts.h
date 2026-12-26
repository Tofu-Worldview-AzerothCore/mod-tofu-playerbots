/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// What the generous veteran of the visits (TofuSeek) gives a character: things of its level, spec, and expansion. A
// character on Progression gets nothing from an expansion it has not reached. World thread.

#ifndef _PLAYERBOT_TOFUSEEKGIFTS_H
#define _PLAYERBOT_TOFUSEEKGIFTS_H

#include "Define.h"

#include <vector>

class Player;

namespace TofuSeek
{
struct Upgrade
{
    uint32 item = 0;  // 0: nothing found
    int32 randomProperty = 0;
};

// How far the character has come: 0 the original game, 1 The Burning Crusade, 2 Wrath of the Lich King. 2 for every
// character that is not on Progression. In TofuSeekProgression.cpp.
uint32 ExpansionOf(Player* player);

// A green bind on equip item the character can wear now and that is better than what it wears, by the bots' stat weights
// for its talents. The equip hooks of other modules decide too, so a character on a challenge gets only what it may wear.
Upgrade FindUpgrade(Player* player);

// The best elixir of its level for what the character does: strength, agility, spells, or tanking.
uint32 FindElixir(Player* player);

// Two potions, health and mana in any mix; health only without mana.
std::vector<uint32> FindPotions(Player* player);
}  // namespace TofuSeek

#endif
