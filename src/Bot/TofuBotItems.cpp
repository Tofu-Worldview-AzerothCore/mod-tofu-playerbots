/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuBotItems.h"

#include <utility>

namespace TofuBotItems
{
namespace
{
MarkCheck g_MarkCheck;
EquipOrder g_EquipOrder;
thread_local Player const* t_OrderedBot = nullptr;
}  // namespace

void SetMarkCheck(MarkCheck check) { g_MarkCheck = std::move(check); }

bool IsMarked(Player* bot, Item* item, Mark mark) { return g_MarkCheck && bot && item && g_MarkCheck(bot, item, mark); }

OrderedEquip::OrderedEquip(Player const* bot) : previous(t_OrderedBot) { t_OrderedBot = bot; }

OrderedEquip::~OrderedEquip() { t_OrderedBot = previous; }

bool IsOrderedEquip(Player const* bot) { return bot && t_OrderedBot == bot; }

void SetEquipOrder(EquipOrder order) { g_EquipOrder = std::move(order); }

std::optional<std::string> RunEquipOrder(Player* asker, Player* bot, Item* item, uint8 slot)
{
    if (!g_EquipOrder || !bot || !item)
        return std::nullopt;
    return g_EquipOrder(asker, bot, item, slot);
}
}  // namespace TofuBotItems
