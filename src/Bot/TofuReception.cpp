/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuReception.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <mutex>
#include <shared_mutex>
#include <unordered_map>

#include "Opcodes.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "RandomPlayerbotMgr.h"
#include "WorldPacket.h"

namespace
{
struct Entry
{
    ObjectGuid master;
    bool off = false;
    bool answer = false;  // the switch was used and nobody has told the master yet
};

std::shared_mutex entryLock;
std::unordered_map<ObjectGuid, Entry> entries;
std::atomic<uint32> entryCount{0};  // the common case, no entry at all, takes no lock

std::string Lower(std::string text)
{
    std::transform(text.begin(), text.end(), text.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return text;
}
}  // namespace

namespace TofuReception
{
bool Ignoring(Player* bot)
{
    if (!entryCount.load(std::memory_order_relaxed) || !bot)
        return false;
    PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
    Player* master = botAI ? botAI->GetMaster() : nullptr;
    if (!master)
        return false;
    std::shared_lock<std::shared_mutex> guard(entryLock);
    auto it = entries.find(bot->GetGUID());
    return it != entries.end() && it->second.off && it->second.master == master->GetGUID();
}

bool Consumes(Player* bot, Player* from, std::string const& line)
{
    if (!bot || !from)
        return false;
    PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot);
    if (!botAI || botAI->GetMaster() != from)
        return false;

    std::string const text = Lower(line);
    if (text == "reception on" || text == "reception off")
    {
        if (IsRealPlayer(from) && !sRandomPlayerbotMgr.IsRandomBot(bot))
        {
            std::unique_lock<std::shared_mutex> guard(entryLock);
            entries[bot->GetGUID()] = {from->GetGUID(), text == "reception off", true};
            entryCount = static_cast<uint32>(entries.size());
        }
        return true;
    }
    // Logging a bot out is no order to it.
    if (text == "logout" || text == "logout cancel")
        return false;
    return Ignoring(bot);
}

bool DropsMasterPacket(Player* bot, WorldPacket const& packet)
{
    switch (packet.GetOpcode())
    {
        case CMSG_GROUP_UNINVITE:
        case CMSG_GROUP_UNINVITE_GUID:
        case SMSG_PARTY_COMMAND_RESULT:
            return false;
        default:
            return Ignoring(bot);
    }
}

bool DropsBotPacket(Player* bot, WorldPacket const& packet)
{
    switch (packet.GetOpcode())
    {
        case SMSG_EMOTE:
        case SMSG_TEXT_EMOTE:
        case SMSG_QUESTGIVER_QUEST_DETAILS:  // a shared quest
        case SMSG_QUEST_CONFIRM_ACCEPT:      // an escort quest he started
            return Ignoring(bot);
        default:
            return false;
    }
}

std::optional<bool> TakeAnswer(Player* bot)
{
    if (!entryCount.load(std::memory_order_relaxed) || !bot)
        return std::nullopt;
    std::unique_lock<std::shared_mutex> guard(entryLock);
    auto it = entries.find(bot->GetGUID());
    if (it == entries.end() || !it->second.answer)
        return std::nullopt;
    bool const on = !it->second.off;
    if (on)
        entries.erase(it);
    else
        it->second.answer = false;
    entryCount = static_cast<uint32>(entries.size());
    return on;
}

void Clear(ObjectGuid bot)
{
    if (!entryCount.load(std::memory_order_relaxed))
        return;
    std::unique_lock<std::shared_mutex> guard(entryLock);
    entries.erase(bot);
    entryCount = static_cast<uint32>(entries.size());
}
}  // namespace TofuReception
