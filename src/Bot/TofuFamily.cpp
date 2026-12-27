/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuFamily.h"

#include "Player.h"
#include "PlayerbotAIConfig.h"
#include "TofuAutonomousAlt.h"
#include "WorldSession.h"

namespace
{
// Set once at startup, before any bot or player is online.
TofuFamily::ShareCheck shareCheck;
TofuFamily::RefusedHandler refusedHandler;
TofuFamily::AddCheck addCheck;
}  // namespace

namespace TofuFamily
{
void SetShareCheck(ShareCheck check) { shareCheck = std::move(check); }

bool Shares(uint32 accountId, uint32 otherAccountId)
{
    return shareCheck && accountId && otherAccountId && shareCheck(accountId, otherAccountId);
}

void SetRefusedHandler(RefusedHandler handler) { refusedHandler = std::move(handler); }

bool HandleRefused(Player* player, ObjectGuid character)
{
    return refusedHandler && player && refusedHandler(player, character);
}

void SetAddCheck(AddCheck check) { addCheck = std::move(check); }

std::string WhyNotAdd(Player* player, ObjectGuid character)
{
    return addCheck ? addCheck(player, character) : std::string();
}

bool MayBecomeMaster(Player* bot, Player* player)
{
    if (!bot || !player || !bot->GetSession() || !player->GetSession())
        return false;

    if (sPlayerbotAIConfig.IsInRandomAccountList(bot->GetSession()->GetAccountId()))
        return true;

    if (player->GetSession()->GetSecurity() >= SEC_GAMEMASTER)
        return true;

    return TofuAutonomousAlt::IsActive(bot) ? TofuAutonomousAlt::CanInvite(bot, player)
                                            : TofuAutonomousAlt::CanControl(bot, player);
}
}  // namespace TofuFamily
