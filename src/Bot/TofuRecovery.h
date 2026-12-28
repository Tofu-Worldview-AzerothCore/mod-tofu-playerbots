/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: a random bot with a temperament that fought a player starts no other fight with one before it has its
// full health, and its full mana when it has any. Until then it keeps away from enemies, eats, and drinks. Part of
// TofuTemperament (TofuTemperament.cpp), in a header of its own because hundreds of files include that one.

#ifndef _PLAYERBOT_TOFURECOVERY_H
#define _PLAYERBOT_TOFURECOVERY_H

class Player;

namespace TofuTemperament
{
// Any thread. Full health, and full mana for a character with a mana bar.
bool IsRestored(Player* bot);

// Any thread. The bot fought a player and is not restored yet.
bool IsRecovering(Player* bot);

// Map thread of the bot, from the trigger "tofu recover": whether it has to recover now. Ends the state when it is done.
bool UpdateRecovery(Player* bot);

// Any thread. TofuTemperament::MayStartFight, and the bot is in shape for it. For the moment of the attack; whom a bot hunts
// goes by MayStartFight.
bool MayAttackNow(Player* bot, Player* target);
}  // namespace TofuTemperament

#endif
