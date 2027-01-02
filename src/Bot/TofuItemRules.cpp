/*
 * Tofu Worldview: which gear exists in play, and what happens to gear that does not. See TofuItemRules.h.
 */

#include "TofuItemRules.h"

#include "Bag.h"
#include "Chat.h"
#include "ChatHelper.h"
#include "Config.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Item.h"
#include "ItemTemplate.h"
#include "Log.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerbotAIConfig.h"
#include "PlayerbotFactory.h"
#include "Playerbots.h"
#include "RandomPlayerbotMgr.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "Timer.h"
#include "TofuAutonomousAlt.h"
#include "TofuBotReport.h"
#include "TofuGearTiers.h"
#include "WorldSession.h"

#include <cstdlib>
#include <string>
#include <unordered_set>
#include <utility>
#include <vector>

namespace TofuItemRules
{
namespace
{
constexpr uint32 FIRST_CUSTOM_ITEM = 57000;   // stock items end before this; custom ones are never dev items by their flags or name
constexpr std::size_t FEWEST_SOURCED = 15000; // stock data has far more items with a source; fewer means a table could not be read
constexpr uint32 MAX_ROUNDS = 5;              // recipes that make things that teach recipes
constexpr std::size_t MAX_LINK_TEXT = 180;    // a chat line holds 255 characters, links included

// Written once at startup, before any character is in the world.
bool ready = false;
bool removes = true;
bool tradable = false;
std::unordered_set<uint32> obtainable;
std::unordered_set<uint32> devItems;

using Ids = std::unordered_set<uint32>;

Ids ReadIds(std::string const& key, std::string const& fallback)
{
    Ids ids;
    std::string const text = sConfigMgr->GetOption<std::string>(key, fallback);
    std::size_t from = 0;
    while (from < text.size())
    {
        std::size_t const comma = text.find(',', from);
        std::string const part = text.substr(from, comma == std::string::npos ? std::string::npos : comma - from);
        if (uint32 const id = uint32(std::strtoul(part.c_str(), nullptr, 10)))
            ids.insert(id);
        if (comma == std::string::npos)
            break;
        from = comma + 1;
    }
    return ids;
}

// Adds every value of a query to the set. False when it gave no row.
bool AddRows(Ids& ids, std::string const& sql)
{
    QueryResult result = WorldDatabase.Query(sql);
    if (!result)
        return false;
    do
    {
        for (uint32 column = 0; column < result->GetFieldCount(); ++column)
            if (uint32 const id = result->Fetch()[column].Get<uint32>())
                ids.insert(id);
    } while (result->NextRow());
    return true;
}

bool IsGear(ItemTemplate const& proto)
{
    return (proto.Class == ITEM_CLASS_WEAPON || proto.Class == ITEM_CLASS_ARMOR) && proto.InventoryType != INVTYPE_NON_EQUIP;
}

bool LooksInternal(ItemTemplate const& proto)
{
    if (proto.HasFlag(ITEM_FLAG_DEPRECATED) || proto.HasFlag2(ITEM_FLAG2_SHOW_BEFORE_DISCOVERED))
        return true;
    for (char const* mark : {"NPC Equip", "Monster - ", "Deprecated", "Test", "TEST", "(test)", "[PH]", "Unused ", "zzOLD", "(OLD)"})
        if (proto.Name1.find(mark) != std::string::npos)
            return true;
    return false;
}

// What a spell makes, and what it teaches.
void ReadSpell(uint32 spellId, Ids& makes, Ids& teaches)
{
    SpellInfo const* spell = sSpellMgr->GetSpellInfo(spellId);
    if (!spell)
        return;
    for (SpellEffectInfo const& effect : spell->Effects)
    {
        if ((effect.Effect == SPELL_EFFECT_CREATE_ITEM || effect.Effect == SPELL_EFFECT_CREATE_ITEM_2) && effect.ItemType)
            makes.insert(effect.ItemType);
        else if (effect.Effect == SPELL_EFFECT_LEARN_SPELL && effect.TriggerSpell)
            teaches.insert(effect.TriggerSpell);
    }
}

// Items a sourced item or a spell someone can learn makes, until nothing new turns up.
void AddMade(Ids& items, Ids learnable)
{
    Ids readSpells;
    Ids readItems;
    for (uint32 round = 0; round < MAX_ROUNDS; ++round)
    {
        Ids spells = learnable;
        for (uint32 entry : items)
        {
            if (!readItems.insert(entry).second)
                continue;
            if (ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry))
                for (_Spell const& use : proto->Spells)
                    if (use.SpellId > 0)
                        spells.insert(uint32(use.SpellId));
        }

        Ids makes;
        Ids teaches;
        for (uint32 spell : spells)
            if (readSpells.insert(spell).second)
                ReadSpell(spell, makes, teaches);

        // A recipe names the spell it teaches as one of its own spells, so its product is read above.
        std::size_t const before = items.size() + learnable.size();
        items.insert(makes.begin(), makes.end());
        learnable.insert(teaches.begin(), teaches.end());
        if (items.size() + learnable.size() == before)
            break;
    }
}

bool ReadSources(Ids& items)
{
    bool complete = true;
    for (char const* table : {"creature", "gameobject", "item", "reference", "fishing", "skinning", "pickpocketing", "mail", "milling", "prospecting", "spell", "player"})
        if (!AddRows(items, std::string("SELECT DISTINCT Item FROM ") + table + "_loot_template WHERE Reference = 0"))
        {
            LOG_WARN("server.loading", "TofuItemRules: no items in {}_loot_template.", table);
            complete = complete && std::string(table) != "creature" && std::string(table) != "gameobject" && std::string(table) != "reference" && std::string(table) != "item";
        }

    complete = AddRows(items, "SELECT DISTINCT item FROM npc_vendor WHERE item > 0") && complete;
    AddRows(items, "SELECT DISTINCT item FROM game_event_npc_vendor WHERE item > 0");
    complete = AddRows(items, "SELECT StartItem, RewardItem1, RewardItem2, RewardItem3, RewardItem4, RewardChoiceItemID1, RewardChoiceItemID2, RewardChoiceItemID3, RewardChoiceItemID4, RewardChoiceItemID5, RewardChoiceItemID6 FROM quest_template") && complete;
    AddRows(items, "SELECT DISTINCT ItemID FROM achievement_reward WHERE ItemID > 0");
    AddRows(items, "SELECT DISTINCT itemid FROM playercreateinfo_item WHERE amount > 0");
    AddRows(items, "SELECT DISTINCT action_param1 FROM smart_scripts WHERE action_type = 56");  // SMART_ACTION_ADD_ITEM

    for (CharStartOutfitEntry const* outfit : sCharStartOutfitStore)
        for (int32 entry : outfit->ItemId)
            if (entry > 0)
                items.insert(uint32(entry));

    return complete && items.size() >= FEWEST_SOURCED;
}

Ids LearnableSpells()
{
    Ids spells;
    AddRows(spells, "SELECT DISTINCT SpellId FROM trainer_spell");
    AddRows(spells, "SELECT DISTINCT spellId FROM skill_discovery_template");
    AddRows(spells, "SELECT DISTINCT RewardDisplaySpell FROM quest_template WHERE RewardDisplaySpell > 0");
    AddRows(spells, "SELECT DISTINCT RewardSpell FROM quest_template WHERE RewardSpell > 0");
    for (SkillLineAbilityEntry const* ability : sSkillLineAbilityStore)
        if (ability->AcquireMethod)
            spells.insert(ability->Spell);
    return spells;
}

// Every item any spell of the game makes, whether or not someone can learn it: such an item is never deleted.
Ids MadeByAnySpell()
{
    Ids makes;
    Ids teaches;
    for (uint32 spell = 1; spell < sSpellMgr->GetSpellInfoStoreSize(); ++spell)
        ReadSpell(spell, makes, teaches);
    return makes;
}

bool IsRandom(Player* player)
{
    return player->GetSession()->IsHeadless() && sRandomPlayerbotMgr.IsRandomBot(player) && !TofuAutonomousAlt::IsEnabled(player->GetGUID().GetCounter());
}

// A dev item this character may not have. A tradable one can have been bought from the auction house bot.
bool Forbidden(Player* player, ItemTemplate const* proto)
{
    return IsDevItem(proto) && (tradable || proto->Bonding == BIND_WHEN_PICKED_UP || IsRandom(player));
}

// The items a character holds and may not have. Bags themselves are no gear.
std::vector<Item*> Held(Player* player)
{
    std::vector<Item*> held;
    auto look = [player, &held](Item* item)
    {
        if (item && Forbidden(player, item->GetTemplate()))
            held.push_back(item);
    };
    auto lookInBag = [&](uint8 bagSlot)
    {
        if (Bag* bag = player->GetBagByPos(bagSlot))
            for (uint32 slot = 0; slot < bag->GetBagSize(); ++slot)
                look(bag->GetItemByPos(uint8(slot)));
    };

    for (uint8 slot = EQUIPMENT_SLOT_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        look(player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));
    for (uint8 slot = BANK_SLOT_ITEM_START; slot < BANK_SLOT_ITEM_END; ++slot)
        look(player->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));
    for (uint8 slot = INVENTORY_SLOT_BAG_START; slot < INVENTORY_SLOT_BAG_END; ++slot)
        lookInBag(slot);
    for (uint8 slot = BANK_SLOT_BAG_START; slot < BANK_SLOT_BAG_END; ++slot)
        lookInBag(slot);
    return held;
}

// Keeps a copy that `.item restore` can bring back, whatever the ItemDelete.* settings are.
void SaveCopy(Player* player, Item const* item)
{
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(CHAR_INS_RECOVERY_ITEM);
    stmt->SetData(0, player->GetGUID().GetCounter());
    stmt->SetData(1, item->GetEntry());
    stmt->SetData(2, item->GetGUID().GetCounter());
    stmt->SetData(3, item->GetCount());
    stmt->SetData(4, uint8(0));  // RECOVERY_ITEM_SOURCE_DESTROYED
    stmt->SetData(5, uint32(0));
    stmt->SetData(6, item->GetItemRandomPropertyId());
    stmt->SetData(7, item->GetEnchantmentsString());
    stmt->SetData(8, item->GetGuidValue(ITEM_FIELD_CREATOR).GetCounter());
    stmt->SetData(9, uint8(item->IsSoulBound()));
    trans->Append(stmt);
    CharacterDatabase.DirectCommitTransaction(trans);
}

// Item links joined with commas, split so each part fits a chat line.
std::vector<std::string> LinkLines(std::vector<ItemTemplate const*> const& removed)
{
    std::vector<std::string> lines;
    for (ItemTemplate const* proto : removed)
    {
        std::string const link = ChatHelper::FormatItem(proto);
        if (lines.empty() || lines.back().size() + 2 + link.size() > MAX_LINK_TEXT)
            lines.push_back(link);
        else
            lines.back() += ", " + link;
    }
    return lines;
}

// Fills the emptied slots as a level-up does: a worn item is only replaced by a clearly better one.
void Refill(Player* bot)
{
    PlayerbotFactory factory(bot, bot->GetLevel());
    factory.InitEquipment(true);
    uint32 const tier = TofuGearTiers::TierOf(bot);
    if (bot->GetLevel() >= sPlayerbotAIConfig.MinEnchantingBotLevel && (!tier || TofuGearTiers::AllowsEnchants(tier)))
        factory.ApplyEnchantAndGemsNew();
}
}  // namespace

void Load()
{
    if (ready)
        return;

    uint32 const start = getMSTime();
    removes = sConfigMgr->GetOption<bool>("Playerbots.TofuItems.Remove", true);
    tradable = sConfigMgr->GetOption<bool>("Playerbots.TofuItems.Tradable", false);
    Ids const allowed = ReadIds("Playerbots.TofuItems.Allow", "");
    Ids const listed = ReadIds("Playerbots.TofuItems.DevItems", "49686");

    Ids sourced;
    if (!ReadSources(sourced))
    {
        LOG_ERROR("server.loading", "TofuItemRules: off, the item sources look incomplete ({} items). No item is blocked or removed.", sourced.size());
        return;
    }

    Ids const madeByAny = MadeByAnySpell();
    AddMade(sourced, LearnableSpells());
    sourced.insert(allowed.begin(), allowed.end());

    uint32 gear = 0;
    uint32 without = 0;
    for (auto const& [entry, proto] : *sObjectMgr->GetItemTemplateStore())
    {
        if (!IsGear(proto))
            continue;
        ++gear;
        if (listed.contains(entry) && !allowed.contains(entry))
        {
            sourced.erase(entry);
            devItems.insert(entry);
        }
        if (sourced.contains(entry))
            continue;
        ++without;
        if (entry < FIRST_CUSTOM_ITEM && !madeByAny.contains(entry) && LooksInternal(proto))
            devItems.insert(entry);
    }

    obtainable = std::move(sourced);
    ready = true;
    LOG_INFO("server.loading", "TofuItemRules: {} of {} weapons and armor have no source, so bots are not given them; {} of those are dev items (removed at login {}, tradable ones from players too {}), in {} ms.", without, gear, devItems.size(), removes ? 1 : 0, tradable ? 1 : 0, GetMSTimeDiffToNow(start));
}

bool Obtainable(ItemTemplate const* proto)
{
    return !ready || !proto || !IsGear(*proto) || obtainable.contains(proto->ItemId);
}

bool Sourced(ItemTemplate const* proto) { return !ready || !proto || obtainable.contains(proto->ItemId); }

bool IsDevItem(ItemTemplate const* proto) { return ready && proto && devItems.contains(proto->ItemId); }

bool MayEquip(Player* player, Item const* item)
{
    return !item || !player || !player->GetSession() || player->IsGameMaster() || !Forbidden(player, item->GetTemplate());
}

void RemoveDevItems(Player* player)
{
    if (!ready || !removes || !player || player->IsGameMaster())
        return;

    std::vector<Item*> const held = Held(player);
    if (held.empty())
        return;

    bool const bot = player->GetSession()->IsHeadless();
    bool const randomBot = IsRandom(player);

    std::vector<ItemTemplate const*> removed;
    std::string names;
    for (Item* item : held)
    {
        ItemTemplate const* proto = item->GetTemplate();
        if (!randomBot)
            SaveCopy(player, item);
        removed.push_back(proto);
        names += (names.empty() ? "" : ", ") + proto->Name1 + " (" + std::to_string(proto->ItemId) + ")";
        player->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);
    }

    LOG_INFO("playerbots", "TofuItemRules: removed from {} {} (level {}): {}.", randomBot ? "random bot" : bot ? "bot" : "player", player->GetName(), player->GetLevel(), names);

    if (randomBot)
    {
        Refill(player);
        return;
    }

    for (std::string const& links : LinkLines(removed))
    {
        if (bot)
            TofuBotReport::Say(player, "Removed test items that are not part of the game", links);
        else
            ChatHandler(player->GetSession()).SendSysMessage("|cffff8000Removed from you, test items that are not part of the game:|r " + links);
    }
}
}  // namespace TofuItemRules
