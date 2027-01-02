/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuTwink.h"

#include "DBCStores.h"
#include "ItemTemplate.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Random.h"
#include "RandomItemMgr.h"
#include "ReputationMgr.h"
#include "SharedDefines.h"
#include "TofuGearTiers.h"
#include "TofuItemRules.h"

#include <algorithm>
#include <unordered_set>
#include <utility>

namespace
{
constexpr uint32 FIRST_TIER = 6;
constexpr uint32 CAP_LEVEL = 80;
constexpr uint32 REPUTATION_HONORED = 9000;
constexpr uint32 FACTION_WARSONG_OUTRIDERS = 889;
constexpr uint32 FACTION_SILVERWING_SENTINELS = 890;

// The highest profession rank a character of this level can have.
uint16 SkillCap(uint32 level)
{
    if (level >= 65)
        return 450;
    if (level >= 50)
        return 375;
    if (level >= 35)
        return 300;
    if (level >= 20)
        return 225;
    if (level >= 10)
        return 150;
    return 75;
}

// Low levels: engineering has the gear and enchanting the enchants. High levels: the pair that improves the class's own gear.
std::pair<uint32, uint32> Professions(Player* bot)
{
    if (bot->GetLevel() < 65)
        return {SKILL_ENGINEERING, SKILL_ENCHANTING};

    switch (bot->getClass())
    {
        case CLASS_WARRIOR:
        case CLASS_PALADIN:
        case CLASS_DEATH_KNIGHT:
            return {SKILL_BLACKSMITHING, SKILL_JEWELCRAFTING};
        case CLASS_ROGUE:
        case CLASS_HUNTER:
        case CLASS_SHAMAN:
        case CLASS_DRUID:
            return {SKILL_LEATHERWORKING, SKILL_JEWELCRAFTING};
        default:
            return {SKILL_TAILORING, SKILL_ENCHANTING};
    }
}
}  // namespace

namespace TofuTwink
{
bool Applies(Player* bot, uint32 tier) { return tier >= FIRST_TIER && bot->GetLevel() < CAP_LEVEL && TofuGearTiers::Scoped(bot); }

void Prepare(Player* bot, uint32 tier)
{
    if (tier < FIRST_TIER || !TofuGearTiers::Scoped(bot))
        return;

    uint16 const cap = SkillCap(bot->GetLevel());
    std::pair<uint32, uint32> const primary = Professions(bot);
    for (uint32 skill : {primary.first, primary.second, uint32(SKILL_FISHING), uint32(SKILL_FIRST_AID), uint32(SKILL_COOKING)})
        bot->SetSkill(skill, cap / 75, cap, cap);

    if (tier < FIRST_TIER + 1)
        return;

    uint32 const factionId = bot->GetTeamId() == TEAM_ALLIANCE ? FACTION_SILVERWING_SENTINELS : FACTION_WARSONG_OUTRIDERS;
    if (FactionEntry const* faction = sFactionStore.LookupEntry(factionId))
        if (bot->GetReputationMgr().GetReputation(faction) < int32(REPUTATION_HONORED))
            bot->GetReputationMgr().SetReputation(faction, REPUTATION_HONORED);
}

bool RollHeirloom(uint32 tier)
{
    uint32 const chance = tier >= 9 ? 100 : tier == 8 ? 70 : tier == 7 ? 35 : 0;
    return chance && urand(1, 100) <= chance;
}

std::vector<uint32> Heirlooms(std::vector<uint32> const& inventoryTypes)
{
    // Read once: the item templates do not change while the server runs.
    static std::vector<ItemTemplate const*> const all = []
    {
        std::vector<ItemTemplate const*> found;
        for (auto const& entry : *sObjectMgr->GetItemTemplateStore())
        {
            ItemTemplate const* proto = &entry.second;
            if (proto->Quality == ITEM_QUALITY_HEIRLOOM && !sRandomItemMgr.IsInternalItem(proto) && TofuItemRules::Obtainable(proto))
                found.push_back(proto);
        }
        return found;
    }();

    std::vector<uint32> out;
    for (ItemTemplate const* proto : all)
        if (std::find(inventoryTypes.begin(), inventoryTypes.end(), proto->InventoryType) != inventoryTypes.end())
            out.push_back(proto->ItemId);
    return out;
}

uint32 SkipChance(uint32 tier) { return tier >= 9 ? 0 : tier == 8 ? 10 : tier == 7 ? 15 : 25; }

bool EnchantObtainable(uint32 spellId)
{
    static std::unordered_set<uint32> const obtainable = []
    {
        std::unordered_set<uint32> spells;
        for (uint32 id = 0; id < sSkillLineAbilityStore.GetNumRows(); ++id)
            if (SkillLineAbilityEntry const* ability = sSkillLineAbilityStore.LookupEntry(id))
                spells.insert(ability->Spell);
        for (auto const& entry : *sObjectMgr->GetItemTemplateStore())
        {
            ItemTemplate const& proto = entry.second;
            if (sRandomItemMgr.IsInternalItem(&proto) || !TofuItemRules::Sourced(&proto))
                continue;
            for (uint8 i = 0; i < MAX_ITEM_PROTO_SPELLS; ++i)
                if (proto.Spells[i].SpellId > 0)
                    spells.insert(uint32(proto.Spells[i].SpellId));
        }
        return spells;
    }();
    return obtainable.contains(spellId);
}
}  // namespace TofuTwink
