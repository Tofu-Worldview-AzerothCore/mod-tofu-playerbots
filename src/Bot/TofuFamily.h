/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef _PLAYERBOT_TOFUFAMILY_H
#define _PLAYERBOT_TOFUFAMILY_H

#include "Define.h"
#include "ObjectGuid.h"

#include <functional>
#include <string>

class Player;

// Tofu: which accounts may use each other's characters as bots. Another module keeps the families and registers itself here; with none registered no two accounts share anything.
namespace TofuFamily
{
// Asked from any thread.
using ShareCheck = std::function<bool(uint32 accountId, uint32 otherAccountId)>;
void SetShareCheck(ShareCheck check);
bool Shares(uint32 accountId, uint32 otherAccountId);

// Called when AddPlayerBot refuses a player a character that is not his to use. True when the handler has told him what happens now.
using RefusedHandler = std::function<bool(Player* player, ObjectGuid character)>;
void SetRefusedHandler(RefusedHandler handler);
bool HandleRefused(Player* player, ObjectGuid character);

// Asked last before a character logs in as a bot: why it may not, a sentence for the player, or empty when it may. The
// player is null for a bot nobody added (an autonomous alt). Not asked for a random or class bot nobody added.
using AddCheck = std::function<std::string(Player* player, ObjectGuid character)>;
void SetAddCheck(AddCheck check);
std::string WhyNotAdd(Player* player, ObjectGuid character);

// Whether a bot that looks for a new master may take this player. Random and class bots take anyone; a player's character only those who may control it.
bool MayBecomeMaster(Player* bot, Player* player);
}  // namespace TofuFamily

#endif
