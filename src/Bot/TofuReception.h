/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#ifndef _PLAYERBOT_TOFURECEPTION_H
#define _PLAYERBOT_TOFURECEPTION_H

#include <optional>
#include <string>

#include "Define.h"
#include "ObjectGuid.h"

class Player;
class WorldPacket;

// Tofu: Reception, whether a bot listens to its master. "reception off" makes it deaf to everything he says and does until "reception on"; its own settings (stance, Follow, Stay) and what it is doing go on. Kept in memory only and only for the master who set it, so every login starts on. Any thread.
namespace TofuReception
{
// The bot takes nothing from its master now.
bool Ignoring(Player* bot);

// Called for every command line that has passed the chat filters and the security check. True: the line ends here, because it is the switch itself or the bot is ignoring its master.
bool Consumes(Player* bot, Player* from, std::string const& line);

// A packet of the master, or one to the bot that a player caused, which an ignoring bot does not answer. Leaving the group always gets through.
bool DropsMasterPacket(Player* bot, WorldPacket const& packet);
bool DropsBotPacket(Player* bot, WorldPacket const& packet);

// What the last switch set, once: for the module that answers the master.
std::optional<bool> TakeAnswer(Player* bot);

// The bot logs out or has no master any more.
void Clear(ObjectGuid bot);
}  // namespace TofuReception

#endif
