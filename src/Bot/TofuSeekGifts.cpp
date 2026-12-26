/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuSeekGifts.h"

#include "Item.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Random.h"
#include "RandomItemMgr.h"
#include "StatsWeightCalculator.h"

#include <algorithm>
#include <array>
#include <span>

namespace TofuSeek
{
namespace
{
constexpr uint32 LEVEL_WINDOW = 6;      // an outgrown item needs at most this many levels less than the character has
constexpr std::size_t MAX_LOOKS = 80;   // items weighed per gift
constexpr uint32 FIRST_CUSTOM_ITEM = 57000;  // stock items end before this
// Item levels of green items: Outland's begin and Northrend's begin.
constexpr uint32 OUTLAND_ITEM_LEVEL = 67;
constexpr uint32 NORTHREND_ITEM_LEVEL = 130;

constexpr std::array<InventoryType, 21> TYPES = {
    INVTYPE_HEAD, INVTYPE_NECK, INVTYPE_SHOULDERS, INVTYPE_CHEST, INVTYPE_WAIST, INVTYPE_LEGS, INVTYPE_FEET,
    INVTYPE_WRISTS, INVTYPE_HANDS, INVTYPE_FINGER, INVTYPE_TRINKET, INVTYPE_WEAPON, INVTYPE_SHIELD, INVTYPE_RANGED,
    INVTYPE_CLOAK, INVTYPE_2HWEAPON, INVTYPE_ROBE, INVTYPE_WEAPONMAINHAND, INVTYPE_WEAPONOFFHAND, INVTYPE_HOLDABLE,
    INVTYPE_RANGEDRIGHT};

struct Drink
{
    uint32 level;
    uint32 item;
    uint32 expansion = 0;
};
// The lowest level first.
constexpr std::array<Drink, 8> HEALING = {{
    {1, 118}, {3, 858}, {12, 929}, {21, 1710}, {35, 3928}, {45, 13446}, {55, 22829, 1}, {70, 33447, 2}
}};
constexpr std::array<Drink, 8> MANA = {{
    {5, 2455}, {14, 3385}, {22, 3827}, {31, 6149}, {41, 13443}, {49, 13444}, {55, 22832, 1}, {70, 33448, 2}
}};
// Elixir of Lion's Strength, of Ogre's Strength, of Giants, of Major Strength, of Mighty Strength.
constexpr std::array<Drink, 5> STRENGTH = {{{1, 2454}, {20, 3391}, {38, 9206}, {50, 22824, 1}, {70, 40073, 2}}};
// Elixir of Lion's Strength, of Minor Agility, of Lesser Agility, of Agility, of Greater Agility, of the Mongoose, of Major Agility, of
// Mighty Agility.
constexpr std::array<Drink, 8> AGILITY = {{
    {1, 2454}, {2, 2457}, {18, 3390}, {27, 8949}, {38, 9187}, {46, 13452}, {55, 22831, 1}, {70, 39666, 2}
}};
// Elixir of Minor Defense, of Minor Fortitude, of Wisdom, Arcane Elixir, Greater Arcane Elixir, Adept's Elixir, Spellpower Elixir.
constexpr std::array<Drink, 7> SPELLS = {{
    {1, 5997}, {2, 2458}, {10, 3383}, {37, 9155}, {47, 13454}, {50, 28103, 1}, {70, 40070, 2}
}};
// Elixir of Minor Defense, of Defense, of Greater Defense, of Superior Defense, of Major Defense, of Mighty Defense.
constexpr std::array<Drink, 6> DEFENSE = {{
    {1, 5997}, {16, 3389}, {29, 8951}, {43, 13445}, {55, 22834, 1}, {70, 44328, 2}
}};

uint32 ItemExpansion(ItemTemplate const& item)
{
    return item.ItemLevel >= NORTHREND_ITEM_LEVEL ? 2 : item.ItemLevel >= OUTLAND_ITEM_LEVEL ? 1 : 0;
}

uint32 Best(std::span<Drink const> drinks, Player* player)
{
    uint32 const expansion = ExpansionOf(player);
    uint32 best = 0;
    for (Drink const& drink : drinks)
        if (drink.level <= player->GetLevel() && drink.expansion <= expansion)
            best = drink.item;
    return best;
}

float ScoreWorn(StatsWeightCalculator& calculator, Player* player, uint8 slot)
{
    Item const* item = player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
    return item ? calculator.CalculateItem(item->GetEntry(), item->GetItemRandomPropertyId(), slot) : 0.0f;
}

// What the item would take the place of.
float ScoreReplaced(StatsWeightCalculator& calculator, Player* player, ItemTemplate const& item, uint8 slot)
{
    auto const worn = [&](uint8 at) { return ScoreWorn(calculator, player, at); };
    switch (slot)
    {
        case EQUIPMENT_SLOT_FINGER1:
        case EQUIPMENT_SLOT_FINGER2:
            return std::min(worn(EQUIPMENT_SLOT_FINGER1), worn(EQUIPMENT_SLOT_FINGER2));
        case EQUIPMENT_SLOT_TRINKET1:
        case EQUIPMENT_SLOT_TRINKET2:
            return std::min(worn(EQUIPMENT_SLOT_TRINKET1), worn(EQUIPMENT_SLOT_TRINKET2));
        case EQUIPMENT_SLOT_MAINHAND:
        case EQUIPMENT_SLOT_OFFHAND:
        {
            Item const* mainHand = player->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
            bool const wearsTwoHander = mainHand && mainHand->GetTemplate()->InventoryType == INVTYPE_2HWEAPON;
            if (item.InventoryType == INVTYPE_2HWEAPON || wearsTwoHander)
                return worn(EQUIPMENT_SLOT_MAINHAND) + worn(EQUIPMENT_SLOT_OFFHAND);
            return worn(slot);
        }
        default:
            return worn(slot);
    }
}
}  // namespace

Upgrade FindUpgrade(Player* player)
{
    uint32 const level = player->GetLevel();
    uint32 const expansion = ExpansionOf(player);
    std::vector<ItemTemplate const*> items;
    for (uint32 required = level > LEVEL_WINDOW ? level - LEVEL_WINDOW : 1; required <= level; ++required)
        for (InventoryType type : TYPES)
            for (uint32 entry : sRandomItemMgr.GetEquipmentNew(required, type))
            {
                ItemTemplate const* item = sObjectMgr->GetItemTemplate(entry);
                if (item && item->Quality == ITEM_QUALITY_UNCOMMON && item->Bonding == BIND_WHEN_EQUIPPED &&
                    item->ItemId < FIRST_CUSTOM_ITEM && item->RequiredLevel == required && !item->RequiredSkill &&
                    !item->RequiredReputationFaction && ItemExpansion(*item) <= expansion &&
                    player->CanUseItem(item) == EQUIP_ERR_OK)
                    items.push_back(item);
            }

    StatsWeightCalculator calculator(player);
    calculator.SetItemSetBonus(false);
    calculator.SetOverflowPenalty(false);
    for (std::size_t looks = 0; looks < MAX_LOOKS && !items.empty(); ++looks)
    {
        std::size_t const at = urand(0, items.size() - 1);
        ItemTemplate const* item = items[at];
        items[at] = items.back();
        items.pop_back();

        uint16 position = 0;
        if (player->CanEquipNewItem(NULL_SLOT, position, item->ItemId, true) != EQUIP_ERR_OK)
            continue;
        uint8 const slot = position & 255;
        int32 const property = calculator.PickBestRandomPropertyId(item->ItemId);
        if (calculator.CalculateItem(item->ItemId, property, slot) > ScoreReplaced(calculator, player, *item, slot))
            return {item->ItemId, property};
    }
    return {};
}

uint32 FindElixir(Player* player)
{
    if (PlayerbotAI::IsTank(player, true))
        return Best(DEFENSE, player);
    if (PlayerbotAI::IsHeal(player, true) || PlayerbotAI::IsCaster(player, true))
        return Best(SPELLS, player);
    switch (player->getClass())
    {
        case CLASS_WARRIOR:
        case CLASS_PALADIN:
        case CLASS_DEATH_KNIGHT:
            return Best(STRENGTH, player);
        default:
            return Best(AGILITY, player);
    }
}

std::vector<uint32> FindPotions(Player* player)
{
    uint32 const health = Best(HEALING, player);
    uint32 const mana = player->GetMaxPower(POWER_MANA) ? Best(MANA, player) : 0;
    switch (mana ? urand(0, 2) : 0)
    {
        case 1:
            return {mana, mana};
        case 2:
            return {health, mana};
        default:
            return {health, health};
    }
}
}  // namespace TofuSeek
