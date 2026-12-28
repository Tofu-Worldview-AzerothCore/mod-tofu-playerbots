/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "ResetAiAction.h"
#include "Event.h"
#include "Group.h"
#include "ObjectGuid.h"
#include "PlayerbotRepository.h"
#include "Playerbots.h"
#include "TofuGroups.h"
#include "WorldPacket.h"

bool ResetAiAction::Execute(Event event)
{
    // Tofu: a player's own bot stays his while they are together, also when only one of them is in a Wintergrasp raid.
    Player* const owner = botAI->GetMaster();
    bool const keepsOwner = owner && IsRealPlayer(owner) && !sRandomPlayerbotMgr.IsRandomBot(bot) &&
                            TofuGroups::Together(bot, owner);

    if (!event.getPacket().empty())
    {
        WorldPacket packet = event.getPacket();
        if (packet.GetOpcode() == SMSG_GROUP_LIST)
        {
            uint8 groupType;
            Group::MemberSlot slot;
            packet >> groupType;
            packet >> slot.group;
            packet >> slot.flags;
            packet >> slot.roles;
            if (groupType & GROUPTYPE_LFG)
            {
                uint8 status;
                uint32 dungeon;
                packet >> status;
                packet >> dungeon;
            }
            ObjectGuid guid;
            uint32 counter;
            uint32 membersCount;
            packet >> guid;
            packet >> counter;
            packet >> membersCount;
            if (membersCount != 0)
            {
                return false;
            }
            // Tofu: the core also sends an empty list to a bot that leaves only the Wintergrasp raid. After a
            // battleground the reset still has to clear the battleground strategies.
            if (keepsOwner && !botAI->HasStrategy("battleground", BOT_STATE_NON_COMBAT) &&
                !botAI->HasStrategy("arena", BOT_STATE_NON_COMBAT))
                return false;
        }
        // Tofu: a new group leader does not change whose bot this is, so a player's bot keeps its strategies.
        else if (packet.GetOpcode() == SMSG_GROUP_SET_LEADER)
        {
            if (keepsOwner)
                return false;
            Player* master = botAI->GetMaster();
            if (master && IsRealPlayer(master) && bot->GetGroup() && master->GetGroup() == bot->GetGroup())
                return false;
        }
    }
    if (Player* master = botAI->GetMaster())
    {
        Group* botGroup = bot->GetGroup();
        Group* masterGroup = master->GetGroup();
        if (!keepsOwner && botGroup && (!masterGroup || masterGroup != botGroup))
            botAI->SetMaster(nullptr);
    }
    if (sRandomPlayerbotMgr.IsRandomBot(bot) && !bot->InBattleground())
    {
        if (bot->GetGroup() && (!botAI->GetMaster() || GET_PLAYERBOT_AI(botAI->GetMaster())))
        {
            if (Player* newMaster = botAI->FindNewMaster())
                botAI->SetMaster(newMaster);
        }
    }
    PlayerbotRepository::instance().Reset(botAI);
    botAI->ResetStrategies(false);
    botAI->TellMaster("AI was reset to defaults");
    return true;
}
