/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef _PLAYERBOT_TOFUGROUPS_H
#define _PLAYERBOT_TOFUGROUPS_H

#include "Group.h"
#include "Player.h"

// Tofu: in a battleground or Wintergrasp the core puts a player in that place's raid (GetGroup) and keeps his own
// party or raid as the original group. Players of one party enter and leave one by one, so their GetGroup differs for
// a while although nobody left the party.
namespace TofuGroups
{
// The player's own party or raid, also while he is in the raid of a battleground or battlefield.
inline Group* OwnGroupOf(Player* player)
{
    if (Group* original = player->GetOriginalGroup())
        return original;
    Group* group = player->GetGroup();
    return group && !group->isBGGroup() && !group->isBFGroup() ? group : nullptr;
}

// Both are in the same raid now, or belong to the same party or raid.
inline bool Together(Player* first, Player* second)
{
    if (first->GetGroup() && first->GetGroup() == second->GetGroup())
        return true;
    Group* own = OwnGroupOf(first);
    return own && own == OwnGroupOf(second);
}
}  // namespace TofuGroups

#endif
