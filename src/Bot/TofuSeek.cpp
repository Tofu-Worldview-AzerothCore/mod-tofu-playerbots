/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuSeek.h"

#include "Bag.h"
#include "CharacterCache.h"
#include "Chat.h"
#include "Config.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "Log.h"
#include "Mail.h"
#include "Map.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "ObjectMgr.h"
#include "Opcodes.h"
#include "PathGenerator.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "PlayerbotAIConfig.h"
#include "Playerbots.h"
#include "PlayerbotsDatabase.h"
#include "Random.h"
#include "RandomPlayerbotMgr.h"
#include "ReputationMgr.h"
#include "SpellAuraDefines.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "StringFormat.h"
#include "TofuPopulation.h"
#include "TofuSeekGifts.h"
#include "TofuSeekLines.h"
#include "TofuTemperament.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include "WorldSessionMgr.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <set>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace TofuSeek
{
namespace
{
constexpr uint32 TICK_MS = 500;
constexpr uint32 ROLL_MS = 60 * IN_MILLISECONDS;       // how often a character rolls for a visit
constexpr uint32 RETRY_MS = 10 * IN_MILLISECONDS;      // how often a visit that is due looks for a visitor
constexpr uint32 ARRIVE_MS = 30 * IN_MILLISECONDS;     // for the teleport
constexpr uint32 APPROACH_MS = 240 * IN_MILLISECONDS;  // for the ride
constexpr uint32 WARN_MS = 30 * IN_MILLISECONDS;       // without an answer the bot says it will leave
constexpr uint32 ANSWER_MS = 60 * IN_MILLISECONDS;     // without an answer it leaves
constexpr uint32 AWAY_MS = 30 * IN_MILLISECONDS;       // the character may be gone this long
constexpr uint32 AWAY_STAKE_MS = 120 * IN_MILLISECONDS;  // the same while a stake is down
constexpr uint32 LINE_MS = 5 * IN_MILLISECONDS;        // between two lines
constexpr uint32 ROLL_BACK_MS = 2500;
constexpr uint32 LEAVE_MS = 12 * IN_MILLISECONDS;
constexpr uint32 RUN_MS = 90 * IN_MILLISECONDS;
constexpr uint32 RUN_STEP_MS = 3 * IN_MILLISECONDS;

constexpr float SPOT_MIN = 95.0f;  // where the bot appears, in yards from the character
constexpr float SPOT_MAX = 125.0f;
constexpr float WAIT_DISTANCE = 40.0f;  // while the character fights
constexpr float TALK_DISTANCE = 6.0f;
constexpr float FOLLOW_DISTANCE = 2.5f;
constexpr float LOST_DISTANCE = 200.0f;
constexpr float GOT_AWAY_DISTANCE = 120.0f;
constexpr float WATCHED_DISTANCE = 100.0f;  // a bot with a player this close does not vanish for a visit
constexpr uint32 MOUNT_LEVEL = 20;
constexpr uint32 NO_BRACKET_WINDOW = 5;  // levels, in a zone without a bracket

constexpr uint32 SMALL_GOLD = 10 * SILVER;  // per level of the character: prizes and small debts
constexpr uint32 GUESSES = 3;  // for a riddle

// Shell game. The higher the stake, the more swaps and the faster they come: by thirds of the highest stake.
constexpr std::array<uint32, 3> SWAPS = {3, 4, 5};
constexpr std::array<uint32, 3> SWAP_MS = {3000, 2000, 1500};
constexpr uint32 SHELLS_CHEAT_PCT = 25;  // games in which the pea is gone
constexpr std::array<char const*, 3> CUPS = {"left", "middle", "right"};

constexpr uint32 DRUNK_COLLECTS_PCT = 30;  // asks for the old debt instead of repaying it
constexpr uint32 DRUNK_FINDS_PURSE_PCT = 33;  // and then pays the character back double

// What the real tax collector gives for the war effort: reputation with its city, honor when the character is exalted
// there, and fireworks when it cannot carry more honor.
constexpr float TAX_REPUTATION = 250.0f;
constexpr uint32 TAX_HONOR = 500;
constexpr uint32 TAX_FIREWORKS = 10;
// Blue Firework, Green Firework, Red Firework, Snake Burst Firework, Dalaran Firework.
constexpr std::array<uint32, 5> FIREWORKS = {9312, 9313, 9318, 19026, 41427};
struct City
{
    uint8 race;
    uint32 faction;
    char const* name;
};
constexpr char const* FRAUD_WORDS =
    "fake|fraud|liar|lie|lying|lies|scam|scammer|impostor|imposter|bluff|crook|thief|swindler|cheat|con man";
constexpr std::array<City, 10> CITIES = {{
    {RACE_HUMAN, 72, "Stormwind"},
    {RACE_DWARF, 47, "Ironforge"},
    {RACE_GNOME, 47, "Ironforge"},
    {RACE_NIGHTELF, 69, "Darnassus"},
    {RACE_DRAENEI, 930, "the Exodar"},
    {RACE_ORC, 76, "Orgrimmar"},
    {RACE_TROLL, 76, "Orgrimmar"},
    {RACE_TAUREN, 81, "Thunder Bluff"},
    {RACE_UNDEAD_PLAYER, 68, "Undercity"},
    {RACE_BLOODELF, 911, "Silvermoon"}
}};

constexpr uint32 VETERAN_GEAR_PCT = 50;  // else an elixir or two potions, half each

constexpr uint32 FIRST_ROLL = 100;
constexpr uint32 MIN_PURSE = 10 * SILVER;  // nobody comes to a character with less for a stake

// How a death roller pays when it lost, in percent; the rest runs.
constexpr uint32 PAYS_FULL_PCT = 65;
constexpr uint32 PAYS_PART_PCT = 15;
constexpr uint32 PAYS_ITEM_PCT = 10;
constexpr uint32 PART_PCT = 80;
// Gray items it swears are worth as much: Bent Spoon, Rag Doll, Cracked Egg Shells, Broken I.W.I.N. Button, Broken
// U.L.O.S.E Button, Scruffy Toe Lint, A Steamy Romance Novel: Forbidden Love, Old Boot.
constexpr std::array<uint32, 8> TREASURES = {5370, 5433, 4757, 18230, 43330, 43519, 37467, 45199};

enum class Kind : uint8
{
    BUFFER,
    ROLLER,
    RIDDLER,
    SHELLS,
    DRUNK,
    TAXMAN,
    FRAUD,
    VETERAN,
};

enum class Side : uint8
{
    OWN,  // of the character's faction
    OTHER,
    ANY,
};

// By Kind. `key` is the event's section in the lines file, `command` what .playerbots seek calls it.
struct Event
{
    char const* name;
    char const* command;
    char const* key;
    char const* weightKey;
    Side side;
    uint32 share = 2;  // of its weight, in halves: the two tax collectors have one weight together
};
constexpr std::array EVENTS = {
    Event{"buffer", "buffer", "buffer", "BufferWeight", Side::OWN},
    Event{"death roller", "roller", "death_roller", "RollerWeight", Side::OTHER},
    Event{"riddler", "riddler", "riddler", "RiddlerWeight", Side::ANY},
    Event{"shell game player", "shells", "shell_game", "ShellWeight", Side::ANY},
    Event{"drunk", "drunk", "drunk", "DrunkWeight", Side::OWN},
    Event{"tax collector", "taxman", "tax_collector", "TaxWeight", Side::OWN, 1},
    Event{"fake tax collector", "fraud", "fake_tax_collector", "TaxWeight", Side::OWN, 1},
    Event{"generous veteran", "veteran", "veteran", "VeteranWeight", Side::OWN},
};

enum class Phase : uint8
{
    ARRIVING,     // the teleport
    APPROACHING,  // rides up
    TALKING,      // says its lines
    GREETED,      // waits for any answer
    ASKED,        // roller: explains the rules and waits for yes or no
    STAKE,        // roller: waits for the character to name its stake
    THEIR_ROLL,
    OWN_ROLL,
    RUNNING,  // roller: off with the gold
    GUESS,    // riddler: waits for the answer
    SWAPS,    // shell game: calls out how it moves the cups
    CUP,      // shell game: waits for the character to pick one
    CHOICE,   // its lines asked for a yes or no
    LEAVING,
};

// The first rank of each buff that stays on another player. `shout`: cast on the caster, given to everyone near.
struct Buff
{
    uint8 playerClass;
    uint32 firstRank;
    bool shout;
};
constexpr std::array<Buff, 16> BUFFS = {{
    {CLASS_PRIEST, 1243, false},       // Power Word: Fortitude
    {CLASS_PRIEST, 14752, false},      // Divine Spirit
    {CLASS_PRIEST, 976, false},        // Shadow Protection
    {CLASS_MAGE, 1459, false},         // Arcane Intellect
    {CLASS_DRUID, 1126, false},        // Mark of the Wild
    {CLASS_DRUID, 467, false},         // Thorns
    {CLASS_PALADIN, 19740, false},     // Blessing of Might
    {CLASS_PALADIN, 19742, false},     // Blessing of Wisdom
    {CLASS_PALADIN, 20217, false},     // Blessing of Kings
    {CLASS_WARLOCK, 5697, false},      // Unending Breath
    {CLASS_WARLOCK, 132, false},       // Detect Invisibility
    {CLASS_SHAMAN, 546, false},        // Water Walking
    {CLASS_SHAMAN, 131, false},        // Water Breathing
    {CLASS_WARRIOR, 6673, true},       // Battle Shout
    {CLASS_WARRIOR, 469, true},        // Commanding Shout
    {CLASS_DEATH_KNIGHT, 57330, true}  // Horn of Winter
}};
constexpr uint32 BLESSING_OF_MIGHT = 19740;
constexpr uint32 BLESSING_OF_WISDOM = 19742;

struct Settings
{
    bool enabled = false;
    float hoursPerVisit = 21.0f;
    uint32 maxStake = 100 * GOLD;
    uint32 maxShellStake = 20 * GOLD;
    std::array<uint32, EVENTS.size()> weights{};
};

struct Visit
{
    Kind kind = Kind::BUFFER;
    Phase phase = Phase::ARRIVING;
    ObjectGuid bot;
    ObjectGuid player;
    WorldLocation home;
    std::string botName;
    uint32 playerAccount = 0;
    uint32 inPhase = 0;    // ms; does not run while the character fights
    uint32 sinceStep = 0;  // ms since the last line or running step
    uint32 away = 0;       // ms the character has been out of reach
    bool following = false;
    bool greeted = false;  // it said something: the visit counts
    bool warned = false;   // about the end of its patience, in this phase
    LineBook::Texts lines;
    std::size_t line = 0;
    Buff buff{};
    SpellInfo const* spell = nullptr;
    uint32 stake = 0;  // copper, 0 until it is down
    uint32 range = FIRST_ROLL;
    uint32 gold = 0;     // copper, SMALL_GOLD for the character's level
    LineBook::Texts riddle;  // the riddle, a hint, and the accepted answers
    uint32 guesses = 0;
    uint32 pea = 0;  // the cup it is under, of CUPS
    uint32 swaps = 0;  // still to come
    uint32 pace = 0;
    uint32 asideAt = 0;  // with so many swaps to come it says something else: small talk, or what gives a cheat away
    bool cheats = false;
    bool collects = false;  // the drunk wants gold
    City const* city = nullptr;  // the tax collector's
    std::string item;  // for the lines
    std::string cup;
    std::string otherCup;
};

struct Input
{
    std::string text;
    uint32 rollMin = 0;
    uint32 rollMax = 0;
    uint32 rollResult = 0;
};

Settings g_Settings;  // written once, before any bot exists

// World thread only.
std::vector<Visit> g_Visits;
std::map<uint32, std::optional<Kind>> g_Due;  // characters a visit is due for; a kind only when forced

// Read by map threads.
std::atomic<uint32> g_SeekerCount{0};
std::shared_mutex g_SeekerMutex;
std::unordered_set<uint32> g_Seekers;
std::unordered_set<uint32> g_Visited;

std::mutex g_InputMutex;
std::unordered_map<uint32, Input> g_Input;  // what visited characters did since the last tick

constexpr char const* LINES_FILE = "modules/tofu_bot_lines/visits.yml";  // in the configs folder

// Every entry the visits ask for, see TofuSeekLines.h. A new one also goes into bot-lines/visits.yml in the internal repo.
std::vector<std::string> const LINE_KEYS = {
    "buffer.stories",
    "buffer.goodbyes",
    "riddler.greetings",
    "riddler.refused_greeting",
    "riddler.warn_greeting",
    "riddler.leave_greeting",
    "riddler.riddles",
    "riddler.wrong",
    "riddler.hint",
    "riddler.warn_guess",
    "riddler.leave_guess",
    "riddler.right",
    "riddler.lost",
    "shell_game.greetings",
    "shell_game.refused_greeting",
    "shell_game.warn_greeting",
    "shell_game.leave_greeting",
    "shell_game.rules",
    "shell_game.ask_again",
    "shell_game.refused_game",
    "shell_game.warn_answer",
    "shell_game.leave_answer",
    "shell_game.ask_stake",
    "shell_game.stake_unclear",
    "shell_game.stake_too_high",
    "shell_game.stake_too_poor",
    "shell_game.warn_stake",
    "shell_game.leave_stake",
    "shell_game.show",
    "shell_game.swap",
    "shell_game.chatter",
    "shell_game.tells",
    "shell_game.pick",
    "shell_game.pick_again",
    "shell_game.warn_cup",
    "shell_game.forfeit",
    "shell_game.wins",
    "shell_game.pays",
    "shell_game.caught",
    "shell_game.accused",
    "drunk.repay",
    "drunk.collect",
    "drunk.ask_again",
    "drunk.warn_answer",
    "drunk.leave_answer",
    "drunk.pays",
    "drunk.honest",
    "drunk.too_poor",
    "drunk.thanks",
    "drunk.pays_back",
    "drunk.refused",
    "tax_collector.greetings",
    "tax_collector.ask_again",
    "tax_collector.warn_answer",
    "tax_collector.leave_answer",
    "tax_collector.refused",
    "tax_collector.insulted",
    "tax_collector.too_poor",
    "tax_collector.thanks_reputation",
    "tax_collector.thanks_honor",
    "tax_collector.thanks_fireworks",
    "fake_tax_collector.greetings",
    "fake_tax_collector.ask_again",
    "fake_tax_collector.warn_answer",
    "fake_tax_collector.leave_answer",
    "fake_tax_collector.refused",
    "fake_tax_collector.exposed",
    "fake_tax_collector.too_poor",
    "fake_tax_collector.pays_off",
    "veteran.greetings",
    "veteran.ask_again",
    "veteran.warn_answer",
    "veteran.leave_answer",
    "veteran.refused",
    "veteran.gives_gear",
    "veteran.gives_elixir",
    "veteran.gives_potions",
    "veteran.letters.bags_full.subject",
    "veteran.letters.bags_full.body",
    "death_roller.greetings",
    "death_roller.rules",
    "death_roller.ask_again",
    "death_roller.ask_stake",
    "death_roller.stake_unclear",
    "death_roller.stake_too_high",
    "death_roller.stake_too_poor",
    "death_roller.start",
    "death_roller.your_turn",
    "death_roller.wrong_roll",
    "death_roller.loaded_roll",
    "death_roller.refused_greeting",
    "death_roller.refused_game",
    "death_roller.warn_greeting",
    "death_roller.leave_greeting",
    "death_roller.warn_answer",
    "death_roller.leave_answer",
    "death_roller.warn_stake",
    "death_roller.leave_stake",
    "death_roller.warn_roll",
    "death_roller.forfeit",
    "death_roller.wins",
    "death_roller.pays",
    "death_roller.pays_part",
    "death_roller.pays_item",
    "death_roller.runs",
    "death_roller.letters.called_away.subject",
    "death_roller.letters.called_away.body",
    "death_roller.letters.restart.subject",
    "death_roller.letters.restart.body",
    "death_roller.letters.caught.subject",
    "death_roller.letters.caught.body",
    "death_roller.letters.purse_full.subject",
    "death_roller.letters.purse_full.body",
    "death_roller.letters.bags_full.subject",
    "death_roller.letters.bags_full.body"};

LineBook g_Lines;  // world thread only; empty until a good file was read, and no visit starts before that

std::string Key(Visit const& visit, std::string const& entry)
{
    return std::string(EVENTS[uint8(visit.kind)].key) + "." + entry;
}

// One version of an entry.
LineBook::Texts const& Pick(std::string const& key)
{
    std::vector<LineBook::Texts> const& versions = g_Lines.Versions(key);
    return versions[urand(0, versions.size() - 1)];
}

uint32 Low(Player const* player) { return player->GetGUID().GetCounter(); }

ObjectGuid PlayerGuid(uint32 guid) { return ObjectGuid::Create<HighGuid::Player>(guid); }

bool IsClient(Player* player) { return IsRealPlayer(player) || IsSelfBot(player); }

std::string Money(uint32 copper)
{
    std::string text;
    auto const add = [&text](uint32 amount, char const* unit)
    {
        if (amount)
            text += (text.empty() ? "" : " ") + std::to_string(amount) + unit;
    };
    add(copper / GOLD, "g");
    add(copper % GOLD / SILVER, "s");
    add(copper % SILVER, "c");
    return text.empty() ? "nothing" : text;
}

// Null when the reason is that nothing is wrong.
char const* WhyNotNow(Player* player)
{
    if (!player->IsInWorld() || player->IsBeingTeleported())
        return "you are between places";
    if (!player->IsAlive())
        return "you are dead";
    if (player->IsGameMaster())
        return "GM mode is on";
    if (player->isAFK())
        return "you are AFK";
    if (player->IsInCombat())
        return "you are in combat";
    if (player->IsInFlight() || player->IsFlying() || player->GetVehicle() || player->GetTransport())
        return "you are not on the ground";
    if (player->IsInWater() || !player->IsOutdoors())
        return "you are in the water or indoors";
    if (player->GetTradeData() || player->duel)
        return "you are busy";
    if (player->InBattleground() || player->InBattlefield() || player->GetMap()->Instanceable())
        return "you are not in the open world";
    uint32 const mapId = player->GetMapId();
    if (mapId != 0 && mapId != 1 && mapId != 530 && mapId != 571)
        return "you are not in the open world";
    for (uint32 id : {player->GetZoneId(), player->GetAreaId()})
        if (AreaTableEntry const* area = sAreaTableStore.LookupEntry(id))
            if (area->flags & (AREA_FLAG_CAPITAL | AREA_FLAG_SANCTUARY))
                return "you are in a city or sanctuary";
    if (sPlayerbotAIConfig.IsPvpProhibited(player->GetZoneId(), player->GetAreaId()))
        return "bots keep the peace here";
    return nullptr;
}

// The visitor belongs in the zone: at least its lowest level, at most its highest or the character's own.
bool FitsZone(Player* bot, Player* player)
{
    uint32 const level = bot->GetLevel();
    auto const it = sPlayerbotAIConfig.ZoneBrackets.find(player->GetZoneId());
    if (it == sPlayerbotAIConfig.ZoneBrackets.end())
        return std::abs(int32(level) - int32(player->GetLevel())) <= int32(NO_BRACKET_WINDOW);
    return level >= it->second.first && level <= std::max<uint32>(it->second.second, player->GetLevel());
}

bool IsFree(Player* bot)
{
    PlayerbotAI* botAI = bot ? GET_PLAYERBOT_AI(bot) : nullptr;
    return botAI && bot->IsInWorld() && bot->IsAlive() && !bot->IsBeingTeleported() && !bot->IsInCombat() &&
           !bot->IsInFlight() && !bot->GetGroup() && !bot->GetTransport() && !bot->GetVehicle() && !bot->duel &&
           !bot->GetTradeData() && !bot->InBattleground() && !bot->InBattlegroundQueue() && !bot->InBattlefield() &&
           !bot->IsUsingLfg() && !bot->GetMap()->Instanceable() && !bot->IsRooted() && !botAI->HasGameClientMaster() &&
           !TofuPopulation::ChecksRestart(Low(bot)) && !botAI->HasPlayerNearby(WATCHED_DISTANCE);
}

// The strongest rank the bot knows that lands on the character, or nullptr. A shout is ranked for each receiver later.
SpellInfo const* RankFor(Player* bot, Buff const& buff, Player* player)
{
    SpellInfo const* known = nullptr;
    for (uint32 id = buff.firstRank; id; id = sSpellMgr->GetNextSpellInChain(id))
        if (bot->HasSpell(id))
            known = sSpellMgr->GetSpellInfo(id);
    return known ? known->GetAuraRankForLevel(player->GetLevel()) : nullptr;
}

bool HasBuff(Player* player, uint32 firstRank)
{
    for (uint32 id = firstRank; id; id = sSpellMgr->GetNextSpellInChain(id))
        if (player->HasAura(id))
            return true;
    return false;
}

bool PickBuff(Player* bot, Player* player, Buff& buff, SpellInfo const*& spell)
{
    std::vector<std::pair<Buff, SpellInfo const*>> choices;
    for (Buff const& candidate : BUFFS)
    {
        if (candidate.playerClass != bot->getClass() || HasBuff(player, candidate.firstRank))
            continue;
        // The blessing suits the character.
        bool const usesMana = player->getPowerType() == POWER_MANA;
        bool const fightsWithWeapons = !usesMana || player->getClass() == CLASS_HUNTER ||
                                       player->getClass() == CLASS_PALADIN;
        if ((candidate.firstRank == BLESSING_OF_WISDOM && !usesMana) ||
            (candidate.firstRank == BLESSING_OF_MIGHT && !fightsWithWeapons))
            continue;
        if (SpellInfo const* rank = RankFor(bot, candidate, player))
            choices.push_back({candidate, rank});
    }
    if (choices.empty())
        return false;
    std::tie(buff, spell) = choices[urand(0, choices.size() - 1)];
    return true;
}

// A dry spot on the ground around the character with a walkable way to it.
bool FindSpot(Player* player, float& x, float& y, float& z)
{
    Map* map = player->GetMap();
    float const start = frand(0.0f, 2.0f * float(M_PI));
    for (uint32 i = 0; i < 16; ++i)
    {
        float const angle = start + float(i) * 2.0f * float(M_PI) / 16.0f;
        float const distance = frand(SPOT_MIN, SPOT_MAX);
        x = player->GetPositionX() + std::cos(angle) * distance;
        y = player->GetPositionY() + std::sin(angle) * distance;
        z = map->GetHeight(player->GetPhaseMask(), x, y, player->GetPositionZ() + 40.0f, true, 90.0f);
        if (z <= INVALID_HEIGHT || map->IsInWater(player->GetPhaseMask(), x, y, z, player->GetCollisionHeight()))
            continue;

        PathGenerator path(player);
        if (path.CalculatePath(x, y, z) && path.GetPathType() == PATHFIND_NORMAL &&
            path.getPathLength() < SPOT_MAX * 2.0f)
            return true;
    }
    return false;
}

// The slowest ground mount will do; without one it runs.
void Mount(Player* bot)
{
    if (bot->IsMounted() || bot->GetLevel() < MOUNT_LEVEL || !bot->IsOutdoors() || bot->IsInWater())
        return;

    for (auto const& [id, spell] : bot->GetSpellMap())
    {
        if (spell->State == PLAYERSPELL_REMOVED || !spell->Active)
            continue;
        SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
        if (!info || info->IsPassive() || info->Effects[0].ApplyAuraName != SPELL_AURA_MOUNTED)
            continue;
        if (info->HasAura(SPELL_AURA_MOD_INCREASE_MOUNTED_FLIGHT_SPEED))
            continue;
        bot->CastSpell(bot, id, true);
        return;
    }
}

void Dismount(Player* bot)
{
    if (bot->IsMounted())
        bot->RemoveAurasByType(SPELL_AURA_MOUNTED);
}

uint32 MaxStake(Visit const& visit)
{
    return visit.kind == Kind::SHELLS ? g_Settings.maxShellStake : g_Settings.maxStake;
}

std::string Fill(Visit const& visit, std::string const& text)
{
    auto const riddle = [&visit](std::size_t part) { return part < visit.riddle.size() ? visit.riddle[part] : ""; };
    return FillIn(text, {{"max", Money(MaxStake(visit))},
                         {"stake", Money(visit.stake)},
                         {"roll", std::to_string(visit.range)},
                         {"gold", Money(visit.gold)},
                         {"hint", riddle(1)},
                         {"cup", visit.cup},
                         {"other_cup", visit.otherCup},
                         {"city", visit.city ? visit.city->name : ""},
                         {"item", visit.item},
                         {"answer", FirstAnswer(riddle(2))},
                         {"bot", visit.botName}});
}

// `entry` of the event's own section.
void Say(Visit const& visit, Player* bot, std::string const& entry)
{
    std::string const key = Key(visit, entry);
    for (std::string const& text : Pick(key))
        bot->Say(Fill(visit, text), LANG_UNIVERSAL);
}

void SetPvP(Player* bot, bool on)
{
    if (on)
        bot->SetPlayerFlag(PLAYER_FLAGS_IN_PVP);
    else
        bot->RemovePlayerFlag(PLAYER_FLAGS_IN_PVP);
    bot->UpdatePvP(on, true);
}

// Whoever logs out or crashes with a stake down gets it back at the next start (Load).
void SaveStake(uint32 player, uint32 stake)
{
    PlayerbotsDatabase.DirectExecute(
        Acore::StringFormat("REPLACE INTO playerbots_tofu_seek_stake (guid, stake) VALUES ({}, {})", player, stake));
}

void ClearStake(Visit& visit)
{
    if (!visit.stake)
        return;
    visit.stake = 0;
    PlayerbotsDatabase.DirectExecute(Acore::StringFormat("DELETE FROM playerbots_tofu_seek_stake WHERE guid = {}",
                                                         visit.player.GetCounter()));
}

void SendMail(ObjectGuid to, uint32 fromBot, std::string const& subject, std::string const& body, uint32 money,
              Item* item = nullptr)
{
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    MailDraft draft(subject, body);
    if (money)
        draft.AddMoney(money);
    if (item)
    {
        item->SaveToDB(trans);
        draft.AddItem(item);
    }
    draft.SendMailTo(trans, MailReceiver(ObjectAccessor::FindConnectedPlayer(to), to.GetCounter()),
                     MailSender(MAIL_NORMAL, fromBot));
    CharacterDatabase.CommitTransaction(trans);
}

// `letter`: an entry of death_roller.letters, which all events share; the veteran has a bags_full of its own.
void SendLetter(Visit const& visit, std::string const& letter, uint32 money, Item* item = nullptr)
{
    std::string const key =
        (visit.kind == Kind::VETERAN && letter == "bags_full" ? "veteran.letters." : "death_roller.letters.") + letter;
    SendMail(visit.player, visit.bot.GetCounter(), Fill(visit, Pick(key + ".subject").front()),
             Fill(visit, Pick(key + ".body").front()), money, item);
}

void Refund(Visit& visit)
{
    if (!visit.stake)
        return;
    SendLetter(visit, "called_away", visit.stake);
    ClearStake(visit);
}

// The winner's gold, straight from hand to hand, by mail when the purse is full.
void Pay(Visit const& visit, Player* bot, Player* player, uint32 amount)
{
    bot->ModifyMoney(-int32(std::min(bot->GetMoney(), amount)));
    if (player->ModifyMoney(int32(amount), false))
        ChatHandler(player->GetSession()).PSendSysMessage("{} hands you {}.", visit.botName, Money(amount));
    else
        SendLetter(visit, "purse_full", amount);
}

// New items for the character's bags, or in letters when they are full.
void GiveItems(Visit const& visit, Player* player, uint32 entry, uint32 count, int32 randomProperty = 0, bool bind = false)
{
    ItemPosCountVec dest;
    if (player->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, entry, count) == EQUIP_ERR_OK)
    {
        if (Item* item = player->StoreNewItem(dest, entry, true, randomProperty))
        {
            if (bind && !item->IsSoulBound())
            {
                item->SetBinding(true);
                item->SetState(ITEM_CHANGED, player);
            }
            player->SendNewItem(item, count, true, false);
        }
        return;
    }
    while (count)
    {
        Item* item = Item::CreateItem(entry, count, player, false, randomProperty);
        if (!item)
            return;
        item->SetBinding(bind);
        count -= item->GetCount();
        SendLetter(visit, "bags_full", 0, item);
    }
}

void SetPhase(Visit& visit, Phase phase)
{
    visit.phase = phase;
    visit.inPhase = 0;
    visit.sinceStep = 0;
    visit.warned = false;
}

// It got an answer it has to ask about again: its patience starts over.
void WaitAgain(Visit& visit)
{
    visit.inPhase = 0;
    visit.warned = false;
}

void Follow(Visit& visit, Player* bot, Player* player, bool on)
{
    if (visit.following == on)
        return;
    visit.following = on;
    bot->GetMotionMaster()->Clear();
    if (on)
        bot->GetMotionMaster()->MoveFollow(player, FOLLOW_DISTANCE, 0.0f, MOTION_SLOT_ACTIVE, false, false);
    else
    {
        bot->StopMoving();
        bot->GetMotionMaster()->MoveIdle();
    }
}

// One stretch away from the character, on the ground.
void MoveAway(Player* bot, Player* player, float distance)
{
    float angle = player && player->GetMapId() == bot->GetMapId() ? player->GetAngle(bot) : bot->GetOrientation();
    angle += frand(-0.4f, 0.4f);
    float const x = bot->GetPositionX() + std::cos(angle) * distance;
    float const y = bot->GetPositionY() + std::sin(angle) * distance;
    float z = bot->GetPositionZ();
    bot->UpdateAllowedPositionZ(x, y, z);
    bot->GetMotionMaster()->Clear();
    bot->GetMotionMaster()->MovePoint(0, x, y, z, FORCED_MOVEMENT_RUN);
}

void StartLeaving(Visit& visit, Player* bot, Player* player)
{
    visit.following = false;
    Mount(bot);
    MoveAway(bot, player, 60.0f);
    SetPhase(visit, Phase::LEAVING);
}

// The bot goes back to its own life. `home`: where it came from.
void Release(Visit& visit, Player* bot, bool home)
{
    {
        std::unique_lock lock(g_SeekerMutex);
        g_Seekers.erase(visit.bot.GetCounter());
        g_Visited.erase(visit.player.GetCounter());
        g_SeekerCount = g_Seekers.size();
    }
    {
        std::lock_guard lock(g_InputMutex);
        g_Input.erase(visit.player.GetCounter());
    }
    if (!bot)
        return;

    bot->SetImmuneToNPC(false);
    if (!bot->IsInWorld() || bot->IsBeingTeleported())
        return;
    bot->GetMotionMaster()->Clear();
    if (home && bot->IsAlive() && !bot->GetGroup())
        bot->TeleportTo(visit.home);
    if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(bot))
    {
        botAI->rpgInfo.ChangeToIdle();
        botAI->Reset(true);
    }
}

// Nobody comes for gold the character does not have.
bool CanAfford(Player* player, Kind kind)
{
    switch (kind)
    {
        case Kind::ROLLER:
        case Kind::SHELLS:
            return player->HasEnoughMoney(MIN_PURSE);
        case Kind::TAXMAN:
        case Kind::FRAUD:
            return player->HasEnoughMoney(SMALL_GOLD * player->GetLevel());
        default:
            return true;
    }
}

// Its first lines end with a question to answer with yes or no. The others first wait for any answer.
bool AsksAtOnce(Kind kind) { return kind >= Kind::DRUNK; }

// The entry with what it says first.
char const* OpeningOf(Visit const& visit)
{
    switch (visit.kind)
    {
        case Kind::BUFFER:
            return "stories";
        case Kind::DRUNK:
            return visit.collects ? "collect" : "repay";
        default:
            return "greetings";
    }
}

// Tries to start a visit. Returns why not, or nothing.
std::string Start(Player* player, std::optional<Kind> forced)
{
    if (char const* reason = WhyNotNow(player))
        return reason;

    struct Choice
    {
        Player* bot;
        Buff buff;
        SpellInfo const* spell;
    };
    std::array<std::vector<Choice>, EVENTS.size()> choices;
    for (uint32 guid : sRandomPlayerbotMgr.TofuBotSet())
    {
        if (!TofuPopulation::HasRole(guid, TofuPopulation::Role::NORMAL))
            continue;
        Player* bot = ObjectAccessor::FindPlayer(PlayerGuid(guid));
        if (!bot || IsSeeking(bot) || !FitsZone(bot, player) || !IsFree(bot))
            continue;

        bool const own = bot->GetTeamId() == player->GetTeamId();
        for (std::size_t i = 0; i < EVENTS.size(); ++i)
        {
            if (EVENTS[i].side != Side::ANY && own != (EVENTS[i].side == Side::OWN))
                continue;
            Choice choice{bot, {}, nullptr};
            if (Kind(i) != Kind::BUFFER || PickBuff(bot, player, choice.buff, choice.spell))
                choices[i].push_back(choice);
        }
    }

    uint32 total = 0;
    std::array<uint32, EVENTS.size()> weights{};
    for (std::size_t i = 0; i < EVENTS.size(); ++i)
    {
        if (!choices[i].empty() && CanAfford(player, Kind(i)) && (!forced || *forced == Kind(i)))
            weights[i] = forced ? 1 : g_Settings.weights[i] * EVENTS[i].share;
        total += weights[i];
    }
    if (!total)
        return "no bot that fits this zone is free, or you carry too little gold";
    uint32 kind = 0;
    for (uint32 roll = urand(1, total); roll > weights[kind]; ++kind)
        roll -= weights[kind];

    float x, y, z;
    if (!FindSpot(player, x, y, z))
        return "there is no good way to ride up to you here";

    Choice const& choice = choices[kind][urand(0, choices[kind].size() - 1)];
    Player* bot = choice.bot;

    Visit visit;
    visit.kind = Kind(kind);
    visit.bot = bot->GetGUID();
    visit.player = player->GetGUID();
    visit.playerAccount = player->GetSession()->GetAccountId();
    visit.botName = bot->GetName();
    visit.home = bot->GetWorldLocation();
    visit.buff = choice.buff;
    visit.spell = choice.spell;
    visit.gold = SMALL_GOLD * player->GetLevel();
    visit.collects = visit.kind == Kind::DRUNK && urand(0, 99) < DRUNK_COLLECTS_PCT && player->HasEnoughMoney(visit.gold);
    for (City const& city : CITIES)
        if (city.race == bot->getRace())
            visit.city = &city;
    visit.lines = Pick(Key(visit, OpeningOf(visit)));

    {
        std::unique_lock lock(g_SeekerMutex);
        g_Seekers.insert(visit.bot.GetCounter());
        g_Visited.insert(visit.player.GetCounter());
        g_SeekerCount = g_Seekers.size();
    }
    bot->GetMotionMaster()->Clear();
    bot->StopMoving();
    if (bot->IsNonMeleeSpellCast(false))
        bot->InterruptNonMeleeSpells(false);
    // Buffs and mounts need its own shape; its AI, which would change it, is off.
    if (bot->IsInDisallowedMountForm())
        bot->RemoveAurasByType(SPELL_AURA_MOD_SHAPESHIFT);
    if (!bot->IsStandState())
        bot->SetStandState(UNIT_STAND_STATE_STAND);
    // Nothing on the way may start a fight: no monster or guard sees it, and no player may attack it.
    bot->SetImmuneToNPC(true);
    SetPvP(bot, false);
    if (!bot->TeleportTo(player->GetMapId(), x, y, z, Position(x, y).GetAngle(player->GetPositionX(), player->GetPositionY())))
    {
        Release(visit, bot, false);
        return "the bot could not travel";
    }

    LOG_INFO("playerbots", "TofuSeek: {} (level {}) visits {} (level {}) in zone {} as {}{}.", bot->GetName(),
             bot->GetLevel(), player->GetName(), player->GetLevel(), player->GetZoneId(), EVENTS[kind].name,
             visit.spell ? Acore::StringFormat(" with spell {}", visit.spell->Id) : "");
    g_Visits.push_back(std::move(visit));
    return "";
}

Input TakeInput(ObjectGuid player)
{
    std::lock_guard lock(g_InputMutex);
    auto const it = g_Input.find(player.GetCounter());
    if (it == g_Input.end())
        return {};
    Input input = std::move(it->second);
    g_Input.erase(it);
    return input;
}

enum class Answer : uint8
{
    NONE,
    YES,
    NO,
    UNCLEAR,
};

Answer Read(std::string const& text)
{
    if (text.empty())
        return Answer::NONE;

    static std::set<std::string> const YES = {"yes", "y", "yea", "yeah", "yep", "yup", "sure", "ok", "okay", "aye", "deal", "ye"};
    static std::set<std::string> const NO = {"no", "n", "nah", "nope", "never", "nay", "pass"};
    std::string word;
    for (char c : text + " ")
    {
        if (std::isalpha(static_cast<unsigned char>(c)))
        {
            word += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            continue;
        }
        if (YES.contains(word))
            return Answer::YES;
        if (NO.contains(word))
            return Answer::NO;
        word.clear();
    }
    return Answer::UNCLEAR;
}

void CastBuff(Visit const& visit, Player* bot, Player* player)
{
    // It knows the spell; only the cost, the reagent, and a cooldown must not stop it.
    constexpr TriggerCastFlags FLAGS = TriggerCastFlags(TRIGGERED_IGNORE_POWER_AND_REAGENT_COST |
                                                        TRIGGERED_IGNORE_SPELL_AND_CATEGORY_CD | TRIGGERED_IGNORE_GCD);
    if (!visit.buff.shout)
    {
        bot->CastSpell(player, visit.spell, FLAGS);
        return;
    }

    SpellInfo const* known = nullptr;
    for (uint32 id = visit.buff.firstRank; id; id = sSpellMgr->GetNextSpellInChain(id))
        if (bot->HasSpell(id))
            known = sSpellMgr->GetSpellInfo(id);
    if (!known)
        return;
    bot->CastSpell(bot, known, FLAGS);

    // A shout only reaches its own party, so everyone friendly in its range gets the buff from here.
    float const range = std::max(30.0f, known->Effects[0].CalcRadius(bot));
    for (auto const& ref : bot->GetMap()->GetPlayers())
    {
        Player* other = ref.GetSource();
        if (!other || other == bot || !other->IsInWorld() || !other->IsAlive() || !bot->IsWithinDistInMap(other, range) ||
            !other->InSamePhase(bot) || !bot->IsFriendlyTo(other))
            continue;
        SpellInfo const* rank = known->GetAuraRankForLevel(other->GetLevel());
        if (rank && !other->HasAura(rank->Id))
            bot->AddAura(rank->Id, other);
    }
}

// The character's gold, saved at once: it must not come back with a crash.
void TakeGold(Visit const& visit, Player* bot, Player* player, uint32 gold)
{
    player->ModifyMoney(-int32(gold));
    bot->ModifyMoney(int32(gold), false);
    CharacterDatabaseTransaction trans = CharacterDatabase.BeginTransaction();
    player->SaveInventoryAndGoldToDB(trans);
    CharacterDatabase.CommitTransaction(trans);
    ChatHandler(player->GetSession()).PSendSysMessage("You hand {} {}.", visit.botName, Money(gold));
}

// The character named its stake. True when the gold changed hands. No trade window: the 3.3.5a client closes one with the
// other faction at once, whatever the server allows.
bool TakeStake(Visit& visit, Player* bot, Player* player, std::string const& text)
{
    uint32 const gold = ReadMoney(text);
    if (!gold || gold > MaxStake(visit) || !player->HasEnoughMoney(gold))
    {
        Say(visit, bot, !gold ? "stake_unclear"
                              : gold > MaxStake(visit) ? "stake_too_high" : "stake_too_poor");
        return false;
    }

    TakeGold(visit, bot, player, gold);
    visit.stake = gold;
    SaveStake(visit.player.GetCounter(), gold);
    return true;
}

// What the bot rolls is shown to the character only.
uint32 RollFor(Player* bot, Player* player, uint32 range)
{
    uint32 const result = urand(1, range);
    WorldPacket packet(MSG_RANDOM_ROLL, 4 + 4 + 4 + 8);
    packet << uint32(1) << range << result << bot->GetGUID();
    player->SendDirectMessage(&packet);
    return result;
}

void Log(Visit const& visit, char const* outcome)
{
    LOG_INFO("playerbots", "TofuSeek: {} and character {}: {}{}.", visit.botName, visit.player.GetCounter(), outcome,
             visit.stake ? ", stake " + Money(visit.stake) : "");
}

void BotLost(Visit& visit, Player* bot, Player* player)
{
    uint32 roll = urand(0, 99);
    if (roll < PAYS_FULL_PCT)
    {
        Log(visit, "lost and pays");
        Say(visit, bot, "pays");
        Pay(visit, bot, player, visit.stake * 2);
    }
    else if ((roll -= PAYS_FULL_PCT) < PAYS_PART_PCT)
    {
        Log(visit, "lost and pays a part");
        Say(visit, bot, "pays_part");
        Pay(visit, bot, player, std::max<uint32>(1, visit.stake * 2 / 100 * PART_PCT + visit.stake * 2 % 100 * PART_PCT / 100));
    }
    else if ((roll -= PAYS_PART_PCT) < PAYS_ITEM_PCT)
    {
        Log(visit, "lost and pays with a treasure");
        Say(visit, bot, "pays_item");
        GiveItems(visit, player, TREASURES[urand(0, TREASURES.size() - 1)], 1);
    }
    else
    {
        Log(visit, "lost and runs");
        Say(visit, bot, "runs");
        Follow(visit, bot, player, false);
        SetPvP(bot, true);
        SetPhase(visit, Phase::RUNNING);
        visit.sinceStep = RUN_STEP_MS;
        return;
    }
    ClearStake(visit);
    StartLeaving(visit, bot, player);
}

void PlayerLost(Visit& visit, Player* bot, Player* player, std::string const& entry)
{
    Log(visit, "won the stake");
    Say(visit, bot, entry);
    ClearStake(visit);
    StartLeaving(visit, bot, player);
}

// The visit ends with these words.
void Decline(Visit& visit, Player* bot, Player* player, std::string const& entry, char const* why)
{
    Log(visit, why);
    Say(visit, bot, entry);
    StartLeaving(visit, bot, player);
}

// It waits for the character. True when its patience is at an end and it left.
bool LosesPatience(Visit& visit, Player* bot, Player* player)
{
    std::string wait;
    switch (visit.phase)
    {
        case Phase::GREETED:
            wait = "greeting";
            break;
        case Phase::ASKED:
        case Phase::CHOICE:
            wait = "answer";
            break;
        case Phase::STAKE:
            wait = "stake";
            break;
        case Phase::THEIR_ROLL:
            wait = "roll";
            break;
        case Phase::GUESS:
            wait = "guess";
            break;
        case Phase::CUP:
            wait = "cup";
            break;
        default:
            return false;
    }
    if (visit.inPhase >= ANSWER_MS)
    {
        if (visit.stake)
            PlayerLost(visit, bot, player, "forfeit");
        else
            Decline(visit, bot, player, "leave_" + wait, "leaves, no answer");
        return true;
    }
    if (visit.inPhase >= WARN_MS && !visit.warned)
    {
        visit.warned = true;
        Say(visit, bot, "warn_" + wait);
    }
    return false;
}

// The character won against the shells, by its eyes or by its tongue.
void ShellsLost(Visit& visit, Player* bot, Player* player, std::string const& entry)
{
    Log(visit, "lost and pays");
    Say(visit, bot, entry);
    Pay(visit, bot, player, visit.stake * 2);
    ClearStake(visit);
    StartLeaving(visit, bot, player);
}

void CallCheat(Visit& visit, Player* bot, Player* player)
{
    if (visit.cheats)
        ShellsLost(visit, bot, player, "caught");
    else
        PlayerLost(visit, bot, player, "accused");
}

void StartShells(Visit& visit, Player* bot)
{
    uint32 const third = std::max<uint32>(1, g_Settings.maxShellStake / 3);
    visit.pace = std::min<uint32>(2, (visit.stake - 1) / third);
    visit.swaps = SWAPS[visit.pace];
    visit.asideAt = urand(1, visit.swaps - 1);
    visit.cheats = urand(0, 99) < SHELLS_CHEAT_PCT;
    visit.pea = urand(0, CUPS.size() - 1);
    visit.cup = CUPS[visit.pea];
    Say(visit, bot, "show");
    SetPhase(visit, Phase::SWAPS);
}

// The next swap, or a word between two of them, or the end of it.
void NextSwap(Visit& visit, Player* bot)
{
    visit.sinceStep = 0;
    if (!visit.swaps)
    {
        Say(visit, bot, "pick");
        SetPhase(visit, Phase::CUP);
        return;
    }
    if (visit.swaps == visit.asideAt)
    {
        visit.asideAt = 0;
        Say(visit, bot, visit.cheats ? "tells" : "chatter");
        return;
    }

    --visit.swaps;
    uint32 const one = urand(0, CUPS.size() - 1);
    uint32 const other = (one + urand(1, CUPS.size() - 1)) % CUPS.size();
    if (visit.pea == one)
        visit.pea = other;
    else if (visit.pea == other)
        visit.pea = one;
    visit.cup = CUPS[one];
    visit.otherCup = CUPS[other];
    Say(visit, bot, "swap");
}

void PickCup(Visit& visit, Player* bot, Player* player, std::string const& text)
{
    std::optional<uint32> picked;
    for (uint32 i = 0; i < CUPS.size(); ++i)
    {
        if (!IsAnswer(text, i == 1 ? "middle|center|centre|mid" : CUPS[i]))
            continue;
        if (picked)
        {
            picked.reset();
            break;
        }
        picked = i;
    }
    if (!picked)
    {
        Say(visit, bot, "pick_again");
        WaitAgain(visit);
        return;
    }
    if (*picked == visit.pea && !visit.cheats)
    {
        visit.cup = CUPS[visit.pea];
        ShellsLost(visit, bot, player, "pays");
        return;
    }
    // A cheat never shows the cup that was picked.
    visit.cup = CUPS[visit.cheats ? (*picked + urand(1, CUPS.size() - 1)) % CUPS.size() : visit.pea];
    PlayerLost(visit, bot, player, "wins");
}

// The drunk's old friend answered.
void AnswerDrunk(Visit& visit, Player* bot, Player* player, bool yes)
{
    if (!visit.collects)
    {
        // Honesty is worth half.
        Pay(visit, bot, player, yes ? visit.gold : visit.gold / 2);
        Decline(visit, bot, player, yes ? "pays" : "honest", yes ? "repays the debt" : "pays for honesty");
    }
    else if (!yes)
    {
        bot->HandleEmoteCommand(EMOTE_ONESHOT_CRY);
        Decline(visit, bot, player, "refused", "leaves without its gold");
    }
    else if (!player->HasEnoughMoney(visit.gold))
        Decline(visit, bot, player, "too_poor", "leaves, the character cannot pay");
    else
    {
        TakeGold(visit, bot, player, visit.gold);
        bool const paysBack = urand(0, 99) < DRUNK_FINDS_PURSE_PCT;
        if (paysBack)
            Pay(visit, bot, player, visit.gold * 2);
        Decline(visit, bot, player, paysBack ? "pays_back" : "thanks", paysBack ? "pays the debt back double" : "keeps the gold");
    }
}

void RewardTaxpayer(Visit& visit, Player* bot, Player* player)
{
    FactionEntry const* faction = visit.city ? sFactionStore.LookupEntry(visit.city->faction) : nullptr;
    uint32 const honorCap = sWorld->getIntConfig(CONFIG_MAX_HONOR_POINTS);
    if (faction && player->GetReputationRank(faction->ID) < REP_EXALTED)
    {
        player->GetReputationMgr().ModifyReputation(faction, TAX_REPUTATION, true);
        Decline(visit, bot, player, "thanks_reputation", "takes the tax and gives reputation");
    }
    else if (player->GetHonorPoints() < honorCap)
    {
        uint32 const honor = std::min(TAX_HONOR, honorCap - player->GetHonorPoints());
        player->UpdateHonorFields();  // first, so that honor after midnight counts for the new day
        player->ModifyHonorPoints(int32(honor));
        player->ApplyModUInt32Value(PLAYER_FIELD_TODAY_CONTRIBUTION, int32(honor), true);  // ModifyHonorPoints leaves today's honor out
        ChatHandler(player->GetSession()).PSendSysMessage("You receive {} honor points.", honor);
        Decline(visit, bot, player, "thanks_honor", "takes the tax and gives honor");
    }
    else
    {
        GiveItems(visit, player, FIREWORKS[urand(0, FIREWORKS.size() - 1)], TAX_FIREWORKS);
        Decline(visit, bot, player, "thanks_fireworks", "takes the tax and gives fireworks");
    }
}

void AnswerTaxman(Visit& visit, Player* bot, Player* player, bool yes)
{
    if (!yes)
        Decline(visit, bot, player, "refused", "leaves without the tax");
    else if (!player->HasEnoughMoney(visit.gold))
        Decline(visit, bot, player, "too_poor", "leaves, the character cannot pay");
    else
    {
        TakeGold(visit, bot, player, visit.gold);
        if (visit.kind == Kind::TAXMAN)
            RewardTaxpayer(visit, bot, player);
        else
            Decline(visit, bot, player, "pays_off", "got away with the gold");
    }
}

// The character says that this is no tax collector.
void CallFraud(Visit& visit, Player* bot, Player* player)
{
    if (visit.kind == Kind::TAXMAN)
    {
        Decline(visit, bot, player, "insulted", "leaves insulted");
        return;
    }
    Pay(visit, bot, player, visit.gold);
    Decline(visit, bot, player, "exposed", "was exposed and pays");
}

std::string ItemLink(uint32 entry)
{
    ItemTemplate const* item = sObjectMgr->GetItemTemplate(entry);
    return item ? Acore::StringFormat("|c{:08x}|Hitem:{}:0:0:0:0:0:0:0:0|h[{}]|h|r", ItemQualityColors[item->Quality], entry,
                                      item->Name1)
                : "";
}

void AnswerVeteran(Visit& visit, Player* bot, Player* player, bool yes)
{
    if (!yes)
    {
        Decline(visit, bot, player, "refused", "keeps its gift");
        return;
    }

    if (urand(0, 99) < VETERAN_GEAR_PCT)
        if (Upgrade const upgrade = FindUpgrade(player); upgrade.item)
        {
            visit.item = ItemLink(upgrade.item);
            // Bound, so that it is worn and not sold.
            GiveItems(visit, player, upgrade.item, 1, upgrade.randomProperty, true);
            Decline(visit, bot, player, "gives_gear", "gives gear");
            return;
        }
    if (urand(0, 1))
    {
        uint32 const elixir = FindElixir(player);
        visit.item = ItemLink(elixir);
        GiveItems(visit, player, elixir, 1);
        Decline(visit, bot, player, "gives_elixir", "gives an elixir");
        return;
    }
    std::vector<uint32> const potions = FindPotions(player);
    visit.item = potions[0] == potions[1] ? "2 " + ItemLink(potions[0]) : ItemLink(potions[0]) + " and " + ItemLink(potions[1]);
    for (uint32 potion : potions)
        GiveItems(visit, player, potion, 1);
    Decline(visit, bot, player, "gives_potions", "gives potions");
}

// One tick with both of them there and the character out of combat.
void Talk(Visit& visit, Player* bot, Player* player)
{
    Input const input = TakeInput(visit.player);
    switch (visit.phase)
    {
        case Phase::TALKING:
            if (visit.inPhase > TICK_MS && visit.sinceStep < LINE_MS)
                return;
            visit.sinceStep = 0;
            if (visit.line < visit.lines.size())
            {
                visit.greeted = true;
                bot->Say(Fill(visit, visit.lines[visit.line++]), LANG_UNIVERSAL);
                if (visit.kind != Kind::BUFFER && visit.line == visit.lines.size())
                    SetPhase(visit, AsksAtOnce(visit.kind) ? Phase::CHOICE : Phase::GREETED);
            }
            else if (visit.line == visit.lines.size())
            {
                ++visit.line;
                visit.sinceStep = LINE_MS / 2;
                CastBuff(visit, bot, player);
            }
            else
            {
                Say(visit, bot, "goodbyes");
                StartLeaving(visit, bot, player);
            }
            return;

        case Phase::GREETED:
            if (Read(input.text) == Answer::NO)
                Decline(visit, bot, player, "refused_greeting", "leaves, not interested");
            else if (!input.text.empty() && visit.kind == Kind::RIDDLER)
            {
                visit.riddle = Pick(Key(visit, "riddles"));
                bot->Say(visit.riddle.front(), LANG_UNIVERSAL);
                SetPhase(visit, Phase::GUESS);
            }
            else if (!input.text.empty())
            {
                visit.lines = Pick(Key(visit, "rules"));
                visit.line = 0;
                SetPhase(visit, Phase::ASKED);
                visit.sinceStep = LINE_MS;
            }
            return;

        case Phase::ASKED:
        {
            // Whoever knows the game may answer before it is done explaining.
            Answer const answer = Read(input.text);
            if (answer == Answer::YES)
            {
                Say(visit, bot, "ask_stake");
                SetPhase(visit, Phase::STAKE);
            }
            else if (answer == Answer::NO)
                Decline(visit, bot, player, "refused_game", "leaves, no game");
            else if (visit.line < visit.lines.size())
            {
                if (visit.sinceStep < LINE_MS)
                    return;
                visit.sinceStep = 0;
                WaitAgain(visit);
                bot->Say(Fill(visit, visit.lines[visit.line++]), LANG_UNIVERSAL);
            }
            else if (answer == Answer::UNCLEAR)
            {
                Say(visit, bot, "ask_again");
                WaitAgain(visit);
            }
            return;
        }

        case Phase::STAKE:
            if (input.text.empty())
                return;
            if (Read(input.text) == Answer::NO)
                Decline(visit, bot, player, "refused_game", "leaves, no stake");
            else if (TakeStake(visit, bot, player, input.text))
            {
                if (visit.kind == Kind::SHELLS)
                {
                    StartShells(visit, bot);
                    return;
                }
                visit.range = FIRST_ROLL;
                Say(visit, bot, "start");
                SetPhase(visit, Phase::THEIR_ROLL);
            }
            else
                WaitAgain(visit);
            return;

        case Phase::GUESS:
            if (input.text.empty())
                return;
            if (IsAnswer(input.text, visit.riddle[2]))
            {
                Say(visit, bot, "right");
                Pay(visit, bot, player, visit.gold);
                Log(visit, "was beaten and pays the prize");
                StartLeaving(visit, bot, player);
            }
            else if (++visit.guesses >= GUESSES)
                Decline(visit, bot, player, "lost", "leaves, the riddle was not solved");
            else
            {
                Say(visit, bot, visit.guesses + 1 == GUESSES ? "hint" : "wrong");
                WaitAgain(visit);
            }
            return;

        case Phase::CHOICE:
        {
            if (input.text.empty())
                return;
            if ((visit.kind == Kind::TAXMAN || visit.kind == Kind::FRAUD) && IsAnswer(input.text, FRAUD_WORDS))
            {
                CallFraud(visit, bot, player);
                return;
            }
            Answer answer = Read(input.text);
            // "You have the wrong person", "I am not Bertram".
            if (visit.kind == Kind::DRUNK && IsAnswer(input.text, "not|wrong|mistake|mistaken|who"))
                answer = Answer::NO;
            if (answer == Answer::UNCLEAR)
            {
                Say(visit, bot, "ask_again");
                WaitAgain(visit);
            }
            else if (visit.kind == Kind::DRUNK)
                AnswerDrunk(visit, bot, player, answer == Answer::YES);
            else if (visit.kind == Kind::VETERAN)
                AnswerVeteran(visit, bot, player, answer == Answer::YES);
            else
                AnswerTaxman(visit, bot, player, answer == Answer::YES);
            return;
        }

        case Phase::SWAPS:
        case Phase::CUP:
            if (IsAnswer(input.text, "cheat|cheats|cheater|cheating|cheated"))
                CallCheat(visit, bot, player);
            else if (visit.phase == Phase::SWAPS && visit.sinceStep >= SWAP_MS[visit.pace])
                NextSwap(visit, bot);
            else if (visit.phase == Phase::CUP && !input.text.empty())
                PickCup(visit, bot, player, input.text);
            return;

        case Phase::THEIR_ROLL:
            if (!input.rollMax)
                return;
            // "/roll 50-100" cannot lose.
            if (input.rollMin != 1)
            {
                Say(visit, bot, "loaded_roll");
                WaitAgain(visit);
                return;
            }
            if (input.rollMax != visit.range)
            {
                Say(visit, bot, "wrong_roll");
                WaitAgain(visit);
                return;
            }
            if (input.rollResult == 1)
            {
                PlayerLost(visit, bot, player, "wins");
                return;
            }
            visit.range = input.rollResult;
            SetPhase(visit, Phase::OWN_ROLL);
            return;

        case Phase::OWN_ROLL:
        {
            if (visit.inPhase < ROLL_BACK_MS)
                return;
            uint32 const result = RollFor(bot, player, visit.range);
            if (result == 1)
            {
                BotLost(visit, bot, player);
                return;
            }
            visit.range = result;
            Say(visit, bot, "your_turn");
            SetPhase(visit, Phase::THEIR_ROLL);
            return;
        }

        default:
            return;
    }
}

// One tick of a visit. False when it is over.
bool Tick(Visit& visit)
{
    Player* bot = ObjectAccessor::FindConnectedPlayer(visit.bot);
    Player* player = ObjectAccessor::FindConnectedPlayer(visit.player);
    if (!bot)
    {
        Refund(visit);
        Release(visit, nullptr, false);
        return false;
    }

    visit.inPhase += TICK_MS;
    visit.sinceStep += TICK_MS;

    if (bot->IsBeingTeleported() || !bot->IsInWorld())
    {
        if (visit.phase == Phase::ARRIVING && visit.inPhase < ARRIVE_MS)
            return true;
        if (visit.phase == Phase::LEAVING && visit.inPhase < LEAVE_MS + ARRIVE_MS)
            return true;
        Refund(visit);
        Release(visit, bot, false);
        return false;
    }

    if (visit.phase == Phase::RUNNING)
    {
        if (!bot->IsAlive())
        {
            SendLetter(visit, "caught", visit.stake * 2);
            Log(visit, "was caught and mails the winnings");
            ClearStake(visit);
            Release(visit, bot, false);
            return false;
        }
        bool const inReach = player && player->IsInWorld() && player->GetMapId() == bot->GetMapId() &&
                          bot->IsWithinDistInMap(player, GOT_AWAY_DISTANCE);
        if (!inReach || visit.inPhase >= RUN_MS)
        {
            Log(visit, "got away");
            ClearStake(visit);
            Release(visit, bot, true);
            return false;
        }
        if (visit.sinceStep >= RUN_STEP_MS)
        {
            visit.sinceStep = 0;
            MoveAway(bot, player, 30.0f);
        }
        return true;
    }

    // A PvP realm or enemy land would flag it again, and a hit would end the visit.
    if (bot->IsPvP())
        SetPvP(bot, false);

    // Another module took it (a group, a battleground), or somebody killed it after all.
    if (!bot->IsAlive() || bot->GetGroup() || bot->InBattleground() || bot->IsInCombat())
    {
        Refund(visit);
        Release(visit, bot, false);
        return false;
    }

    if (visit.phase == Phase::LEAVING)
    {
        if (visit.inPhase < LEAVE_MS)
            return true;
        Release(visit, bot, true);
        return false;
    }

    bool const reachable = player && player->IsInWorld() && !player->IsBeingTeleported() && player->IsAlive() &&
                           player->GetMapId() == bot->GetMapId() && !player->IsInFlight() &&
                           bot->IsWithinDistInMap(player, LOST_DISTANCE);
    if (visit.phase == Phase::ARRIVING)
    {
        SetPhase(visit, Phase::APPROACHING);
        Mount(bot);
    }

    if (!reachable)
    {
        Follow(visit, bot, player, false);
        visit.away += TICK_MS;
        visit.inPhase -= std::min(visit.inPhase, TICK_MS);
        if (visit.away < (visit.stake ? AWAY_STAKE_MS : AWAY_MS))
            return true;
        if (visit.stake)
        {
            // The rules of the game: who leaves the table forfeits.
            Log(visit, "won, the character left");
            ClearStake(visit);
        }
        else if (!visit.greeted && player)
            g_Due.try_emplace(visit.player.GetCounter(), std::nullopt);  // nobody noticed it: the visit is still due
        StartLeaving(visit, bot, nullptr);
        return true;
    }
    visit.away = 0;

    // It keeps out of the character's fights, and the clock stands still.
    if (player->IsInCombat())
    {
        visit.inPhase -= std::min(visit.inPhase, TICK_MS);
        visit.sinceStep -= std::min(visit.sinceStep, TICK_MS);
        if (visit.phase == Phase::APPROACHING)
            Follow(visit, bot, player, !bot->IsWithinDistInMap(player, WAIT_DISTANCE));
        else
            Follow(visit, bot, player, false);
        return true;
    }

    Follow(visit, bot, player, true);
    if (visit.phase == Phase::APPROACHING)
    {
        if (bot->IsWithinDistInMap(player, TALK_DISTANCE))
        {
            Dismount(bot);
            bot->SetFacingToObject(player);
            SetPhase(visit, Phase::TALKING);
        }
        else if (visit.inPhase >= APPROACH_MS)
        {
            g_Due.try_emplace(visit.player.GetCounter(), std::nullopt);
            StartLeaving(visit, bot, player);
        }
        return true;
    }

    if (!LosesPatience(visit, bot, player))
        Talk(visit, bot, player);
    return true;
}

// Every character a human plays that is in the world.
std::vector<Player*> Clients()
{
    std::vector<Player*> clients;
    for (auto const& [id, session] : sWorldSessionMgr->GetAllSessions())
        if (Player* player = session ? session->GetPlayer() : nullptr)
            if (player->IsInWorld() && IsClient(player))
                clients.push_back(player);
    return clients;
}

// The stakes that were down when the server stopped.
void RefundOldStakes()
{
    QueryResult result = PlayerbotsDatabase.Query("SELECT guid, stake FROM playerbots_tofu_seek_stake");
    if (!result)
        return;
    do
    {
        Field* fields = result->Fetch();
        ObjectGuid const player = PlayerGuid(fields[0].Get<uint32>());
        uint32 const stake = fields[1].Get<uint32>();
        std::string name;
        if (sCharacterCache->GetCharacterNameByGuid(player, name))
        {
            // From the character itself: the bot it played against is not known any more.
            SendMail(player, player.GetCounter(), Pick("death_roller.letters.restart.subject").front(),
                     Pick("death_roller.letters.restart.body").front(), stake);
            LOG_INFO("server.loading", "TofuSeek: mailed {} its stake of {} from before the restart.", name, Money(stake));
        }
    } while (result->NextRow());
    PlayerbotsDatabase.DirectExecute("DELETE FROM playerbots_tofu_seek_stake");
}

// A mistake in the file leaves the lines as they are.
void LoadLines()
{
    std::string const path = std::string(sConfigMgr->GetConfigPath()) + LINES_FILE;
    std::string error;
    LineBook lines;
    std::ifstream in(path, std::ios::binary);
    if (!in)
        error = "cannot be opened";
    if (in && lines.Parse(in, LINE_KEYS, error))
        for (LineBook::Texts const& riddle : lines.Versions("riddler.riddles"))
            if (riddle.size() != 3)
                error = "a riddle needs three lines, the riddle, a hint, and the answers: " + riddle.front();
    if (error.empty())
    {
        g_Lines = std::move(lines);
        LOG_INFO("server.loading", "TofuSeek: {} texts read from {}.", g_Lines.Count(), path);
    }
    else
        LOG_ERROR("server.loading", "TofuSeek: {}: {}. {}", path, error,
                  g_Lines.Empty() ? "No bot visits anyone until it is right." : "The lines stay as they were.");
}
}  // namespace

void Load()
{
    static bool loaded = false;
    if (loaded)
        return;
    loaded = true;

    Settings& settings = g_Settings;
    settings.enabled = sConfigMgr->GetOption<bool>("Playerbots.TofuSeek.Enable", false);
    if (settings.enabled && !TofuPopulation::Enabled())
    {
        LOG_ERROR("server.loading", "TofuSeek: needs Playerbots.TofuPopulation.Enable = 1; it stays off.");
        settings.enabled = false;
    }
    settings.hoursPerVisit = std::clamp(sConfigMgr->GetOption<float>("Playerbots.TofuSeek.HoursPerVisit", 21.0f), 0.1f, 10000.0f);
    settings.maxStake =
        std::clamp<uint32>(sConfigMgr->GetOption<uint32>("Playerbots.TofuSeek.MaxStakeGold", 100), 1, 10000) * GOLD;
    settings.maxShellStake =
        std::clamp<uint32>(sConfigMgr->GetOption<uint32>("Playerbots.TofuSeek.MaxShellStakeGold", 20), 1, 10000) * GOLD;
    for (std::size_t i = 0; i < EVENTS.size(); ++i)
        settings.weights[i] = std::min<uint32>(
            1000, sConfigMgr->GetOption<uint32>(std::string("Playerbots.TofuSeek.") + EVENTS[i].weightKey, 1));
    if (settings.enabled)
        LOG_INFO("server.loading", "TofuSeek: enabled, one visit per {} hours played by a character.", settings.hoursPerVisit);
    else
        LOG_INFO("server.loading", "TofuSeek: disabled.");
    LoadLines();
}

void Reload() { LoadLines(); }

bool IsSeeking(Player* bot)
{
    if (!bot || !g_SeekerCount)
        return false;
    std::shared_lock lock(g_SeekerMutex);
    return g_Seekers.contains(bot->GetGUID().GetCounter());
}

void Update(uint32 diff)
{
    // Also while visits are off, or a stake from before would be lost.
    static bool refunded = false;
    if (!refunded && !g_Lines.Empty())
    {
        refunded = true;
        RefundOldStakes();
    }
    if (!g_Settings.enabled || g_Lines.Empty())
        return;

    static uint32 sinceTick = 0;
    static uint32 sinceRoll = 0;
    static uint32 sinceTry = 0;
    sinceTick += diff;
    sinceRoll += diff;
    sinceTry += diff;
    if (sinceTick < TICK_MS)
        return;
    sinceTick = 0;

    std::erase_if(g_Visits, [](Visit& visit) { return !Tick(visit); });

    if (sinceRoll >= ROLL_MS)
    {
        sinceRoll = 0;
        for (Player* player : Clients())
            if (!player->isAFK() && !player->IsGameMaster() && frand(0.0f, 1.0f) < 1.0f / (g_Settings.hoursPerVisit * 60.0f))
                g_Due.try_emplace(Low(player), std::nullopt);
    }

    if (sinceTry >= RETRY_MS && !g_Due.empty())
    {
        sinceTry = 0;
        std::erase_if(g_Due,
                      [](auto const& due)
                      {
                          Player* player = ObjectAccessor::FindConnectedPlayer(PlayerGuid(due.first));
                          if (!player)
                              return true;
                          // One visitor at a time.
                          for (Visit const& visit : g_Visits)
                              if (visit.player == player->GetGUID())
                                  return false;
                          return Start(player, due.second).empty();
                      });
    }
}

void OnPacketReceived(WorldSession* session, WorldPacket const& packet)
{
    if (!g_SeekerCount || packet.GetOpcode() != CMSG_MESSAGECHAT)
        return;
    Player* player = session->GetPlayer();
    if (!player || !player->IsInWorld())
        return;
    {
        std::shared_lock lock(g_SeekerMutex);
        if (!g_Visited.contains(Low(player)))
            return;
    }

    WorldPacket copy(packet);
    copy.rpos(0);
    uint32 type = 0;
    uint32 language = 0;
    std::string to;
    std::string text;
    if (copy.size() < 9)
        return;
    copy >> type >> language;
    if (language == uint32(LANG_ADDON))
        return;
    if (type == CHAT_MSG_WHISPER)
        copy >> to >> text;
    else if (type == CHAT_MSG_SAY || type == CHAT_MSG_YELL)
        copy >> text;
    if (text.empty())
        return;
    if (!to.empty())
    {
        Player* bot = ObjectAccessor::FindPlayerByName(to, false);
        if (!bot || !IsSeeking(bot))
            return;
    }

    std::lock_guard lock(g_InputMutex);
    g_Input[Low(player)].text = text;
}

void OnPacketSent(WorldSession* session, WorldPacket const& packet)
{
    if (!g_SeekerCount || packet.GetOpcode() != MSG_RANDOM_ROLL || packet.size() < 20)
        return;
    Player* player = session->GetPlayer();
    if (!player)
        return;

    WorldPacket copy(packet);
    copy.rpos(0);
    uint32 minimum = 0;
    uint32 maximum = 0;
    uint32 result = 0;
    ObjectGuid roller;
    copy >> minimum >> maximum >> result >> roller;
    if (roller != player->GetGUID())
        return;
    {
        std::shared_lock lock(g_SeekerMutex);
        if (!g_Visited.contains(Low(player)))
            return;
    }

    // The first roll of a turn counts.
    std::lock_guard lock(g_InputMutex);
    Input& input = g_Input[Low(player)];
    if (input.rollMax)
        return;
    input.rollMin = minimum;
    input.rollMax = maximum;
    input.rollResult = result;
}

std::string Force(Player* player, std::string const& event)
{
    if (!g_Settings.enabled)
        return "Visits are off (Playerbots.TofuSeek.Enable = 0).";
    if (g_Lines.Empty())
        return "Nobody knows what to say: Server.log names the mistake in " + std::string(LINES_FILE) + ".";

    std::optional<Kind> kind;
    std::string names;
    for (std::size_t i = 0; i < EVENTS.size(); ++i)
    {
        if (event == EVENTS[i].command)
            kind = Kind(i);
        names += (names.empty() ? "" : ", ") + std::string(EVENTS[i].command);
    }
    if (!event.empty() && !kind)
        return "The events are " + names + ".";

    for (Visit const& visit : g_Visits)
        if (visit.player == player->GetGUID())
            return "Someone is already on the way: " + visit.botName + ".";

    std::string const reason = Start(player, kind);
    return reason.empty() ? "On the way: " + g_Visits.back().botName + "." : "No visit now: " + reason + ".";
}
}  // namespace TofuSeek
