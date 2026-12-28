/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// Tofu Worldview: what a player decided about single items of his bots, shared between modules. Set by mod-tofubots-adjustments (its bot inventory window), read by mod-autonomous-altbots. Kept out of TofuAutonomousAlt.h, which many files include.

#ifndef _PLAYERBOT_TOFUBOTITEMS_H
#define _PLAYERBOT_TOFUBOTITEMS_H

#include "Define.h"

#include <functional>
#include <optional>
#include <string>

class Item;
class Player;

namespace TofuBotItems
{
// What the player marked this very stack for; a stack has one mark at most. Sell: the multibox sale sells it whatever its usage. Deposit: the guild bank deposit takes it whatever its usage. Trade: it waits in the bags until the player gets it. A sale or deposit leaves stacks with another mark alone. With no check set, nothing is marked. Set once at startup.
enum class Mark : uint8
{
    Sell,
    Trade,
    Deposit
};
using MarkCheck = std::function<bool(Player* bot, Item* item, Mark mark)>;
void SetMarkCheck(MarkCheck check);
bool IsMarked(Player* bot, Item* item, Mark mark);

// While one of these lives, the bot is putting on an item its player chose by hand, so rules about what bots put on by themselves (unbound bind on equip gear stays in the bags) do not apply. Same thread only.
class OrderedEquip
{
public:
    explicit OrderedEquip(Player const* bot);
    ~OrderedEquip();
    OrderedEquip(OrderedEquip const&) = delete;
    OrderedEquip& operator=(OrderedEquip const&) = delete;

private:
    Player const* previous;
};
bool IsOrderedEquip(Player const* bot);

// Puts on an item a player named in chat ("e [item]", an outfit), better or not. asker: who gave the order, may be null. slot: NULL_SLOT lets the core pick. Returns what the bot says, or nothing when stock should put it on (bags). With no order set, stock does it all. Set once at startup, called from map threads.
using EquipOrder = std::function<std::optional<std::string>(Player* asker, Player* bot, Item* item, uint8 slot)>;
void SetEquipOrder(EquipOrder order);
std::optional<std::string> RunEquipOrder(Player* asker, Player* bot, Item* item, uint8 slot);
}  // namespace TofuBotItems

#endif
