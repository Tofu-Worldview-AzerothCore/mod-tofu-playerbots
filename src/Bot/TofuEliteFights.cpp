/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

#include "TofuEliteFights.h"

#include <algorithm>
#include <limits>
#include <map>
#include <shared_mutex>
#include <unordered_map>
#include <unordered_set>

#include "Corpse.h"
#include "DBCStores.h"
#include "GameTime.h"
#include "Group.h"
#include "Log.h"
#include "Map.h"
#include "ObjectAccessor.h"
#include "Player.h"
#include "PlayerbotAI.h"
#include "Playerbots.h"
#include "Random.h"
#include "RandomPlayerbotMgr.h"
#include "TofuAutonomousAlt.h"
#include "TofuEliteJudgement.h"
#include "TofuElites.h"
#include "TofuModes.h"
#include "TofuPopulation.h"
#include "TofuRecovery.h"
#include "TofuTemperament.h"
#include "TravelMgr.h"

namespace TofuElites
{
namespace
{
constexpr uint32 TICK_MS = 1000;
constexpr uint32 HUNT_TICK_SECONDS = 10;
constexpr float FIGHT_RANGE = 80.0f;       // enemies farther from a member are not in its fight
constexpr float TOGETHER_RANGE = 60.0f;    // a gathered unit is this close to its first member
constexpr uint32 RALLY_SECONDS = 240;      // the longest wait for the others
constexpr uint32 REBUFF_SECONDS = 8;       // for buffs, once everyone is restored
constexpr float REBUFFED_HEALTH = 75.0f;   // buffs cost mana, so the unit need not stay at full while it waits
constexpr float REBUFFED_MANA = 50.0f;
constexpr float ODDS_RANGE = 60.0f;  // whoever is this close to a fighter counts
constexpr float FOE_RANGE = 40.0f;   // no target farther than this from a member that fights
constexpr float LOW_HEALTH = 30.0f;  // below this a member leaves a fight that is not going well
constexpr float LOW_MANA = 30.0f;
constexpr float LAST_HEALTH = 15.0f;    // and below this any fight, unless it can finish its enemy first
constexpr float REJOIN_HEALTH = 50.0f;  // from here it goes back to a mate that still fights
constexpr float REJOIN_MANA = 50.0f;
constexpr float REJOIN_ODDS = 0.05f;    // over the odds at which the unit leaves
constexpr uint32 BAD_SECONDS = 2;       // odds below the limit for this long end the fight
constexpr uint32 FOE_HOLD_SECONDS = 4;  // the least time on one target
constexpr uint32 LOOK_MS = 2000;        // how long the odds of a fight that is not on are kept
constexpr float COURSE_WEIGHT = 0.25f;  // of the last second in the running mean of the losses
constexpr float SHADOW_RANGE = 200.0f;
constexpr float SHADOW_TOO_CLOSE = 75.0f;
constexpr uint32 SHADOW_SECONDS = 180;     // the longest wait for better odds against the victim of a hunt
constexpr uint32 DECLINE_SECONDS = 1800;   // then it does not hunt that one again for this long
constexpr uint32 FOE_SECONDS = 300;        // it goes back to an enemy this long after the last blow
constexpr uint32 HEALER_SECONDS = 150;     // the longest a dead member waits for its healer
constexpr uint32 REVIVE_SECONDS = 480;     // later the random-bot manager revives it as any other bot
constexpr float GHOST_SPEED = 8.75f;       // yards per second
constexpr uint32 GHOST_SECONDS = 180;      // the longest way back to the body
constexpr float AT_BODY = 30.0f;
constexpr float MAX_RIDE = 3000.0f;        // no victim farther than this from a flight master (as assassins)
constexpr uint32 START_HUNT_SECONDS = 300;  // a unit that is not ready to leave by then gives the hunt up

struct Mate
{
    bool dead = false;
    uint32 diedAt = 0;       // unix time
    uint32 ghostSince = 0;
    uint32 ghostWay = 0;     // seconds
    std::map<uint32, uint32> deathsTo;  // killer -> count this session
    bool leaving = false;               // out of the fight, until it is fit for it again
    bool away = false;                  // it got out of combat while leaving
    bool fighting = false;              // with players, and not leaving
};

struct Fight
{
    // Read by map threads.
    ObjectGuid foe;
    bool rallied = true;
    bool healerAlive = false;
    bool lost = false;
    std::unordered_set<uint32> doneWith;  // characters it leaves alone for the session
    bool retreat = false;                 // the odds are bad: everyone leaves the fight
    float odds = 1.0f;                    // of the fight that is on

    // World thread only.
    std::map<uint32, uint32> kills;  // victim -> count this session
    uint32 foeSeen = 0;              // unix time of the last fight with a player
    uint32 rallySince = 0;
    uint32 huntWaitSince = 0;
    bool hunting = false;
    uint32 hunter = 0;  // the leader that carries the hunt's strategies
    bool left = false;  // lost, and already sent to another zone
    std::unordered_set<uint32> unreachable;
    bool allAlive = true;
    uint32 restoredSince = 0;
    uint32 foeSince = 0;
    uint32 badSeconds = 0;
    uint32 shadowSeconds = 0;
    std::unordered_map<uint32, uint32> declined;  // victim -> unix time until which it is not hunted
    std::unordered_map<uint32, float> health;     // fighter of either side -> health at the last tick
    Course course;
};

struct Kill
{
    uint32 killer = 0;
    uint32 killed = 0;
};

struct Look
{
    uint32 at = 0;  // getMSTime()
    float odds = 0.0f;
};

// Mates, and what a Fight shows to map threads, are written under the lock; the world thread reads its own writes without.
std::shared_mutex g_Mutex;
std::unordered_map<uint32, Mate> g_Mates;    // elite -> its death
std::unordered_map<uint32, Fight> g_Fights;  // first member of the unit -> fight
std::vector<Kill> g_NewKills;
std::unordered_map<uint64, Look> g_Looks;  // first member of the unit and target -> odds, for fights that are not on

uint32 Now() { return static_cast<uint32>(GameTime::GetGameTime().count()); }
uint32 Low(Player const* player) { return player->GetGUID().GetCounter(); }
Player* Find(uint32 guid) { return ObjectAccessor::FindConnectedPlayer(ObjectGuid::Create<HighGuid::Player>(guid)); }

bool IsPlayedByHuman(Player* player) { return IsRealPlayer(player) || IsSelfBot(player); }

// In the open world and free to act for its unit.
bool IsOut(Player* bot)
{
    return bot->IsInWorld() && !bot->IsBeingTeleported() && !bot->IsDuringRemoveFromWorld() && !bot->InBattleground() &&
           !bot->InArena() && !bot->InBattlegroundQueue() && !bot->InBattlefield() && !bot->GetMap()->Instanceable() &&
           GET_PLAYERBOT_AI(bot) && !GET_PLAYERBOT_AI(bot)->HasGameClientMaster();
}

bool CanTravel(Player* bot) { return IsOut(bot) && bot->IsAlive() && !bot->IsInCombat() && !bot->IsInFlight(); }

// The character and everyone in its group.
std::vector<uint32> EnemyGroupOf(uint32 guid)
{
    std::vector<uint32> members;
    Player* player = Find(guid);
    if (Group* group = player ? player->GetGroup() : nullptr)
        for (Group::MemberSlot const& slot : group->GetMemberSlots())
            members.push_back(slot.guid.GetCounter());
    if (std::find(members.begin(), members.end(), guid) == members.end())
        members.push_back(guid);
    return members;
}

double DeathToll(std::vector<uint32> const& unit, std::vector<uint32> const& enemies)
{
    std::vector<uint32> counts;
    for (uint32 guid : unit)
    {
        uint32 count = 0;
        if (auto const mate = g_Mates.find(guid); mate != g_Mates.end())
            for (uint32 enemy : enemies)
                if (auto const it = mate->second.deathsTo.find(enemy); it != mate->second.deathsTo.end())
                    count += it->second;
        counts.push_back(count);
    }
    return Toll(counts);
}

double KillToll(Fight const& fight, std::vector<uint32> const& enemies)
{
    std::vector<uint32> counts;
    for (uint32 enemy : enemies)
    {
        auto const it = fight.kills.find(enemy);
        counts.push_back(it != fight.kills.end() ? it->second : 0);
    }
    return Toll(counts);
}

// The kills since the last tick: tenacity and appetite.
void CountKills()
{
    std::vector<Kill> kills;
    {
        std::unique_lock lock(g_Mutex);
        kills.swap(g_NewKills);
    }

    for (Kill const& kill : kills)
    {
        Traits traits;
        if (GetTraits(kill.killed, traits))
        {
            uint32 const lead = LeadOf(kill.killed);
            std::vector<uint32> const enemies = EnemyGroupOf(kill.killer);
            std::unique_lock lock(g_Mutex);
            ++g_Mates[kill.killed].deathsTo[kill.killer];
            auto const unit = Units().find(UnitOf(kill.killed));
            if (unit != Units().end() && DeathToll(unit->second, enemies) >= TenacityLimit(uint32(traits.tenacity)))
            {
                Fight& fight = g_Fights[lead];
                fight.lost = true;
                fight.doneWith.insert(enemies.begin(), enemies.end());
            }
        }
        if (GetTraits(kill.killer, traits))
        {
            std::vector<uint32> const enemies = EnemyGroupOf(kill.killed);
            std::unique_lock lock(g_Mutex);
            Fight& fight = g_Fights[LeadOf(kill.killer)];
            ++fight.kills[kill.killed];
            if (KillToll(fight, enemies) >= traits.appetite)
                fight.doneWith.insert(enemies.begin(), enemies.end());
        }
    }
}

// Players the bot fights now.
void AddEnemies(Player* bot, std::vector<Player*>& enemies)
{
    for (auto const& [guid, ref] : bot->GetCombatManager().GetPvPCombatRefs())
    {
        Unit* other = ref->GetOther(bot);
        Player* enemy = other ? other->GetCharmerOrOwnerPlayerOrPlayerItself() : nullptr;
        if (bot->duel && bot->duel->Opponent == enemy)
            continue;
        if (enemy && enemy != bot && enemy->IsInWorld() && enemy->IsAlive() && bot->IsWithinDistInMap(enemy, FIGHT_RANGE))
            if (std::find(enemies.begin(), enemies.end(), enemy) == enemies.end())
                enemies.push_back(enemy);
    }
}

bool LivesByMana(Player* player) { return PlayerbotAI::IsCaster(player) || PlayerbotAI::IsHeal(player); }

float ManaPct(Player* player) { return LivesByMana(player) ? player->GetPowerPct(POWER_MANA) : 100.0f; }

bool CanRejoin(Player* bot) { return bot->GetHealthPct() >= REJOIN_HEALTH && ManaPct(bot) >= REJOIN_MANA; }

void AddPlayer(Side& side, Player* player)
{
    Fighter fighter;
    fighter.level = player->GetLevel();
    fighter.health = static_cast<float>(player->GetHealth());
    fighter.gearScore = static_cast<float>(PlayerbotAI::GetMixedGearScore(player, false, false));
    fighter.manaPct = ManaPct(player);
    fighter.healer = PlayerbotAI::IsHeal(player);
    fighter.tank = PlayerbotAI::IsTank(player);
    fighter.fightsMonsters = player->GetCombatManager().HasPvECombat();
    Add(side, fighter);
}

Side SideOf(std::vector<Player*> const& players)
{
    Side side;
    for (Player* player : players)
        AddPlayer(side, player);
    return side;
}

// `enemies`, and who would join them: their groups, and flagged characters of their faction that a human plays. All of
// them are on the bot's map.
std::vector<Player*> WithHelpers(Player* bot, std::vector<Player*> const& enemies)
{
    std::vector<Player*> all = enemies;
    for (auto const& ref : bot->GetMap()->GetPlayers())
    {
        Player* other = ref.GetSource();
        if (!other || !other->IsInWorld() || !other->IsAlive() || other->IsGameMaster() || other->IsInFlight() ||
            UnitOf(Low(other)) == UnitOf(Low(bot)) || std::find(enemies.begin(), enemies.end(), other) != enemies.end())
            continue;

        for (Player* enemy : enemies)
        {
            bool const sameGroup = enemy->GetGroup() && enemy->GetGroup() == other->GetGroup();
            bool const helps = other->GetTeamId() == enemy->GetTeamId() && other->IsPvP() && IsPlayedByHuman(other) &&
                               other->GetTeamId() != bot->GetTeamId();
            if ((sameGroup || helps) && enemy->IsWithinDist(other, ODDS_RANGE))
            {
                all.push_back(other);
                break;
            }
        }
    }
    return all;
}

// The unit's living members that are close to the bot, itself included.
std::vector<Player*> MatesNear(Player* bot)
{
    std::vector<Player*> mates = {bot};
    if (Group* group = bot->GetGroup())
        for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* mate = ref->GetSource();
            if (mate && mate != bot && mate->GetMap() == bot->GetMap() && mate->IsAlive() &&
                UnitOf(Low(mate)) == UnitOf(Low(bot)) && bot->IsWithinDist(mate, ODDS_RANGE))
                mates.push_back(mate);
        }
    return mates;
}

Caution CautionOfUnit(uint32 guid)
{
    Traits traits;
    if (!GetTraits(guid, traits))
        return Caution();
    return CautionOf(traits.aggressive, static_cast<uint32>(traits.tenacity), traits.appetite);
}

// The odds against a target the unit does not fight yet, kept for LOOK_MS.
float OddsAgainst(Player* bot, Player* target)
{
    if (!target->IsInWorld() || target->GetMap() != bot->GetMap())
        return 0.0f;

    uint32 const now = getMSTime();
    uint64 const key = (uint64(LeadOf(Low(bot))) << 32) | Low(target);
    {
        std::shared_lock lock(g_Mutex);
        auto const it = g_Looks.find(key);
        if (it != g_Looks.end() && getMSTimeDiff(it->second.at, now) < LOOK_MS)
            return it->second.odds;
    }

    float const odds = Odds(SideOf(MatesNear(bot)), SideOf(WithHelpers(bot, {target})));
    std::unique_lock lock(g_Mutex);
    g_Looks[key] = {now, odds};
    return odds;
}

// The share of its health at the last tick that a side has lost since. Who was not there then does not count.
float LossOf(std::vector<Player*> const& players, std::unordered_map<uint32, float> const& before)
{
    float had = 0.0f;
    float has = 0.0f;
    for (Player* player : players)
        if (auto const it = before.find(Low(player)); it != before.end())
        {
            had += it->second;
            has += static_cast<float>(player->GetHealth());
        }
    return had > 0.0f ? (had - has) / had : 0.0f;
}

void Watch(Fight& fight, std::vector<Player*> const& own, std::vector<Player*> const& enemies)
{
    Course& course = fight.course;
    if (!fight.health.empty())
    {
        course.ownLoss += COURSE_WEIGHT * (LossOf(own, fight.health) - course.ownLoss);
        course.enemyLoss += COURSE_WEIGHT * (LossOf(enemies, fight.health) - course.enemyLoss);
        course.seconds += 1.0f;
    }
    fight.health.clear();
    for (std::vector<Player*> const* side : {&own, &enemies})
        for (Player* player : *side)
            fight.health[Low(player)] = static_cast<float>(player->GetHealth());
}

// The enemy that costs the least to kill for the members that fight. Nobody the unit may not attack, and nobody far
// away.
Player* PickFoe(std::vector<Player*> const& fighters, std::vector<Player*> const& attackers,
                std::vector<Player*> const& enemies, float damage, ObjectGuid present)
{
    Player* best = nullptr;
    float bestCost = 0.0f;
    for (Player* enemy : enemies)
    {
        bool const attacks = std::find(attackers.begin(), attackers.end(), enemy) != attackers.end();
        float distance = FOE_RANGE;
        bool valid = false;
        for (Player* bot : fighters)
            if (bot->IsWithinDist(enemy, distance) && bot->IsValidAttackTarget(enemy) && bot->IsWithinLOSInMap(enemy) &&
                (attacks || (enemy->IsPvP() && TofuTemperament::IsPrey(bot, enemy))))
            {
                distance = bot->GetDistance(enemy);
                valid = true;
            }
        if (!valid)
            continue;

        float const cost = TargetCost(static_cast<float>(enemy->GetHealth()), damage, distance,
                                      PlayerbotAI::IsHeal(enemy), enemy->GetGUID() == present);
        if (!best || cost < bestCost)
        {
            best = enemy;
            bestCost = cost;
        }
    }
    return best;
}

bool CanFinishFoe(Player* bot, Player* foe, float enemyDamage)
{
    if (!foe || !bot->IsWithinLOSInMap(foe))
        return false;
    bool const inReach = PlayerbotAI::IsRanged(bot) ? bot->IsWithinDist(foe, 30.0f) : bot->IsWithinMeleeRange(foe);
    Side own;
    AddPlayer(own, bot);
    return inReach && CanFinish(own.health, enemyDamage, static_cast<float>(foe->GetHealth()), own.damage);
}

// A fight with players that is on: its odds, the target, and who leaves it. `fight` keeps what only the world thread
// reads; the rest is written under the lock here.
void Judge(uint32 lead, Fight& fight, std::vector<Player*> const& online, std::vector<Player*> const& attackers,
           uint32 now)
{
    std::vector<Player*> own;       // in the fight, or close to someone who is
    std::vector<Player*> fighters;  // in it now
    std::unordered_map<uint32, Mate> mates;
    {
        std::shared_lock lock(g_Mutex);
        for (Player* bot : online)
            mates[Low(bot)] = g_Mates[Low(bot)];
    }

    Player* first = nullptr;
    for (Player* bot : online)
    {
        std::vector<Player*> enemies;
        if (bot->IsAlive())
            AddEnemies(bot, enemies);
        Mate& mate = mates[Low(bot)];
        mate.fighting = !enemies.empty() && !mate.leaving;
        if (enemies.empty())
            continue;
        if (!first)
            first = bot;
        if (mate.fighting)
            fighters.push_back(bot);
    }
    if (!first)
        return;

    for (Player* bot : online)
        if (bot->IsAlive() && bot->GetMap() == first->GetMap() && bot->IsWithinDist(first, ODDS_RANGE))
            own.push_back(bot);

    std::vector<Player*> present;
    for (Player* enemy : attackers)
        if (enemy->GetMap() == first->GetMap())
            present.push_back(enemy);
    std::vector<Player*> const enemies = WithHelpers(first, present);
    Side const ownSide = SideOf(own);
    Side const enemySide = SideOf(enemies);
    bool const isNew = fight.health.empty();
    Watch(fight, own, enemies);
    float const odds = Odds(ownSide, enemySide, &fight.course);
    Caution const caution = CautionOfUnit(lead);

    Player* foe = fight.foe ? ObjectAccessor::FindConnectedPlayer(fight.foe) : nullptr;
    if (foe && (!foe->IsAlive() || std::find(enemies.begin(), enemies.end(), foe) == enemies.end()))
        foe = nullptr;
    if (!foe || now >= fight.foeSince + FOE_HOLD_SECONDS)
        if (Player* best =
                PickFoe(fighters, attackers, enemies, ownSide.damage, foe ? foe->GetGUID() : ObjectGuid::Empty);
            best && best != foe)
        {
            foe = best;
            fight.foeSince = now;
        }
    if (!foe)
        foe = attackers.front();

    fight.badSeconds = odds < caution.leave ? fight.badSeconds + 1 : 0;
    bool const retreat = fight.retreat || fight.badSeconds >= BAD_SECONDS;
    bool const mateFights =
        std::any_of(fighters.begin(), fighters.end(), [&](Player* bot) { return !mates[Low(bot)].leaving; });
    uint32 const percent = static_cast<uint32>(odds * 100.0f);
    if (isNew)
        LOG_INFO("playerbots", "TofuElites: {} fights {}, odds {}% ({} against {}).", first->GetName(), foe->GetName(),
                 percent, ownSide.count, enemySide.count);
    if (retreat && !fight.retreat)
        LOG_INFO("playerbots", "TofuElites: the unit of {} leaves the fight with {}, odds {}% ({} against {}).",
                 first->GetName(), foe->GetName(), percent, ownSide.count, enemySide.count);

    for (Player* bot : online)
    {
        Mate& mate = mates[Low(bot)];
        if (!bot->IsAlive())
            continue;

        bool const inCombat = bot->GetCombatManager().HasPvPCombat();
        if (!mate.leaving)
        {
            bool const low = bot->GetHealthPct() < LOW_HEALTH || ManaPct(bot) < LOW_MANA;
            bool const leaves =
                retreat || (low && odds < caution.attack) || (inCombat && bot->GetHealthPct() < LAST_HEALTH);
            if (!leaves || CanFinishFoe(bot, foe, enemySide.damage))
                continue;
            mate.leaving = true;
            mate.away = !inCombat;
            if (!retreat)
                LOG_INFO("playerbots", "TofuElites: {} leaves the fight with {} at {}% health, odds {}%.",
                         bot->GetName(), foe->GetName(), static_cast<uint32>(bot->GetHealthPct()), percent);
            continue;
        }

        // Back to a mate, or caught by an enemy it can beat after it had got away.
        bool const good = !retreat && odds >= caution.leave + REJOIN_ODDS;
        if (good && ((mateFights && CanRejoin(bot)) || (mate.away && inCombat && odds >= caution.attack)))
            mate.leaving = false;
        else
            mate.away = !inCombat;
    }

    std::unique_lock lock(g_Mutex);
    fight.odds = odds;
    fight.retreat = retreat;
    fight.foe = foe->GetGUID();
    for (Player* bot : online)
    {
        Mate const& judged = mates[Low(bot)];
        Mate& mate = g_Mates[Low(bot)];
        mate.leaving = judged.leaving;
        mate.away = judged.away;
        mate.fighting = judged.fighting && !judged.leaving;
    }
}

// No fight with players is on: whoever left one is fit again once it is restored.
void EndJudging(Fight& fight, std::vector<Player*> const& online)
{
    fight.health.clear();
    fight.course = Course();
    fight.badSeconds = 0;

    std::unique_lock lock(g_Mutex);
    fight.retreat = false;
    for (Player* bot : online)
    {
        Mate& mate = g_Mates[Low(bot)];
        mate.fighting = false;
        mate.away = mate.leaving;
        if (mate.leaving && (!bot->IsAlive() || TofuTemperament::IsRestored(bot)))
            mate.leaving = false;
    }
}

// The way of a dead member back to its body, where it revives when the core's delay is over, at half health as every
// player. Nobody alive sees a ghost, so it does not walk: it arrives when it would have.
void BringGhostToBody(Player* bot, Mate& mate, uint32 now)
{
    if (!bot->HasPlayerFlag(PLAYER_FLAGS_GHOST) || !bot->HasCorpse())
        return;
    WorldLocation const body = bot->GetCorpseLocation();
    if (body.GetMapId() == bot->GetMapId() && bot->GetExactDist(&body) <= AT_BODY)
    {
        if (!bot->HasCorpseReclaimDelay())
        {
            bot->ResurrectPlayer(0.5f);
            bot->SpawnCorpseBones();
        }
        return;
    }

    if (!mate.ghostSince)
    {
        mate.ghostSince = now;
        mate.ghostWay = body.GetMapId() == bot->GetMapId()
                            ? std::min<uint32>(GHOST_SECONDS, uint32(bot->GetExactDist(&body) / GHOST_SPEED))
                            : GHOST_SECONDS;
        return;
    }
    if (now < mate.ghostSince + mate.ghostWay)
        return;

    mate.ghostSince = 0;
    bot->TeleportTo(body);
}

void EndHunt(uint32 lead, Fight& fight, char const* why)
{
    Player* leader = Find(fight.hunter);
    fight.hunter = 0;
    fight.hunting = false;
    fight.huntWaitSince = 0;
    fight.unreachable.clear();
    TofuAutonomousAlt::SetHunting(lead, false);  // releases the victim
    if (!leader)
        return;

    LOG_INFO("server.loading", "TofuElites: {} ends its hunt: {}.", leader->GetName(), why);
    TofuModes::OnHuntEnded(Low(leader));
    if (PlayerbotAI* botAI = GET_PLAYERBOT_AI(leader))
        botAI->ResetStrategies();
}

// Everyone to the flight master nearest the victim that the unit's faction can use, unless it is about as close already.
bool TravelTo(Player* victim, Player* leader, std::vector<Player*> const& online, bool onlyIfCloser)
{
    WorldPosition const position(victim);
    float const own = leader->GetMapId() == victim->GetMapId() ? leader->GetExactDist2d(victim)
                                                               : std::numeric_limits<float>::max();
    TravelMgr::FlightMasterInfo const* master =
        sTravelMgr.GetNearestRideableFlightMaster(leader->GetTeamId(), position);
    float const fromMaster = master ? position.GetExactDist2d(master->pos) : std::numeric_limits<float>::max();
    if (onlyIfCloser && own <= std::min(fromMaster, MAX_RIDE))
        return true;
    if (fromMaster > MAX_RIDE)
        return false;

    if (!leader->TeleportTo(master->pos))
        return false;
    for (Player* bot : online)
        if (bot != leader)
            bot->TeleportTo(master->pos);
    return true;
}

bool ClaimVictim(Fight& fight, Player* leader, std::vector<Player*> const& online)
{
    std::vector<Player*> victims;
    {
        std::shared_lock lock(*HashMapHolder<Player>::GetLock());
        for (auto const& [guid, player] : ObjectAccessor::GetPlayers())
            if (player && player->IsInWorld() && IsPlayedByHuman(player))
                victims.push_back(player);
    }
    std::erase_if(victims,
                  [&](Player* victim)
                  {
                      auto const declined = fight.declined.find(Low(victim));
                      return fight.unreachable.contains(Low(victim)) ||
                             (declined != fight.declined.end() && Now() < declined->second) ||
                             !TofuAutonomousAlt::IsGankVictim(leader, victim, false) ||
                             TofuAutonomousAlt::IsGankTargetTaken(leader, victim);
                  });
    std::shuffle(victims.begin(), victims.end(), RandomEngine::Instance());

    for (Player* victim : victims)
    {
        if (!TofuAutonomousAlt::ClaimGankTarget(leader, victim))
            continue;
        if (!TravelTo(victim, leader, online, true))
        {
            TofuAutonomousAlt::ReleaseGankTarget(Low(leader));
            fight.unreachable.insert(Low(victim));
            continue;
        }

        AreaTableEntry const* zone = sAreaTableStore.LookupEntry(victim->GetZoneId());
        LOG_INFO("server.loading", "TofuElites: {} and {} other(s) hunt {} in {}.", leader->GetName(), online.size() - 1,
                 victim->GetName(), zone ? zone->area_name[0] : "an unknown zone");
        return true;
    }
    return false;
}

void ApplyHuntStrategies(Player* leader)
{
    PlayerbotAI* botAI = GET_PLAYERBOT_AI(leader);
    for (char const* name : {"quest", "grind", "new rpg", "follow", "stay"})
        if (botAI->HasStrategy(name, BOT_STATE_NON_COMBAT))
            botAI->ChangeStrategy(std::string("-") + name, BOT_STATE_NON_COMBAT);
    for (BotState state : {BOT_STATE_COMBAT, BOT_STATE_NON_COMBAT})
        if (!botAI->HasStrategy("tofu gank", state))
            botAI->ChangeStrategy("+tofu gank", state);
}

void UpdateHunt(uint32 lead, Fight& fight, std::vector<Player*> const& online, uint32 now)
{
    // The party's leader keeps the unit's modes; a solo leads itself.
    Player* leader = nullptr;
    for (Player* bot : online)
        if (!bot->GetGroup() || bot->GetGroup()->IsLeader(bot->GetGUID()))
        {
            leader = bot;
            break;
        }
    if (!leader || !TofuAutonomousAlt::IsGanker(leader) || (fight.hunting && Low(leader) != fight.hunter))
    {
        if (fight.hunting)
            EndHunt(lead, fight, "its leader is gone");
        return;
    }

    if (!TofuModes::MayHunt(Low(leader)))
    {
        if (fight.hunting)
            EndHunt(lead, fight, "its hunting time is over");
        fight.huntWaitSince = 0;
        return;
    }

    bool const ready = std::all_of(online.begin(), online.end(), [](Player* bot) { return CanTravel(bot); });
    if (!fight.hunting)
    {
        if (!fight.huntWaitSince)
            fight.huntWaitSince = now;
        if (fight.lost || now >= fight.huntWaitSince + START_HUNT_SECONDS)
        {
            fight.huntWaitSince = 0;
            TofuModes::OnHuntEnded(Low(leader));
            return;
        }
        if (!ready || !fight.rallied)
            return;
        if (!ClaimVictim(fight, leader, online))
        {
            fight.huntWaitSince = 0;
            fight.unreachable.clear();
            TofuModes::OnHuntEnded(Low(leader));
            return;
        }
        fight.hunting = true;
        fight.hunter = Low(leader);
        fight.shadowSeconds = 0;
        TofuAutonomousAlt::SetHunting(lead, true);
        TofuModes::OnHuntStarted(Low(leader));
    }
    else
    {
        TofuAutonomousAlt::GankClaim const claim = TofuAutonomousAlt::GetGankClaim(lead);
        Player* victim = claim.victim ? ObjectAccessor::FindConnectedPlayer(claim.victim) : nullptr;
        if (fight.lost)
            return EndHunt(lead, fight, "it lost");
        if (claim.victim && fight.doneWith.contains(claim.victim.GetCounter()))
            return EndHunt(lead, fight, "it has had enough of its target");

        // The odds are bad: it stays in the distance for a while and waits for a better moment.
        if (victim && fight.rallied && ready && leader->GetMap() == victim->GetMap() &&
            leader->IsWithinDist(victim, SHADOW_RANGE) && TofuAutonomousAlt::IsGankVictim(leader, victim, false) &&
            OddsAgainst(leader, victim) < CautionOfUnit(lead).attack)
        {
            if (!fight.shadowSeconds)
                LOG_INFO("playerbots", "TofuElites: {} shadows {}, odds {}%.", leader->GetName(), victim->GetName(),
                         static_cast<uint32>(OddsAgainst(leader, victim) * 100.0f));
            fight.shadowSeconds += HUNT_TICK_SECONDS;
            if (fight.shadowSeconds >= SHADOW_SECONDS)
            {
                fight.shadowSeconds = 0;
                fight.declined[Low(victim)] = now + DECLINE_SECONDS;
                TofuAutonomousAlt::ReleaseGankTarget(lead);
                if (!ClaimVictim(fight, leader, online))
                    return EndHunt(lead, fight, "the odds stayed bad");
                return;
            }
        }

        if (!victim || !TofuAutonomousAlt::IsGankPrey(leader, victim))
        {
            TofuAutonomousAlt::ReleaseGankTarget(lead);
            if (ready && !ClaimVictim(fight, leader, online))
                return EndHunt(lead, fight, "no targets left");
        }
        else if (ready && TofuAutonomousAlt::CanReachGankVictim(victim))
        {
            bool const tooFar =
                leader->GetMapId() != victim->GetMapId() || leader->GetExactDist2d(victim) > MAX_RIDE;
            if ((tooFar || claim.stuck) && TravelTo(victim, leader, online, false))
                TofuAutonomousAlt::SetGankRideStuck(lead, false);
        }
    }

    ApplyHuntStrategies(leader);
    sRandomPlayerbotMgr.TofuPostponeRandomizeAndTeleport(Low(leader), HUNT_TICK_SECONDS * 3 + MINUTE);
}

bool IsTogether(Player* bot, Player* first)
{
    return bot == first || (bot->GetMapId() == first->GetMapId() && bot->IsWithinDistInMap(first, TOGETHER_RANGE));
}

void UpdateUnit(std::vector<uint32> const& members, uint32 now, bool huntTick)
{
    uint32 const lead = members.front();
    std::vector<Player*> online;
    bool anyone = false;
    bool moving = false;  // a member is between two places: the hunt waits for it
    for (uint32 guid : members)
        if (Player* bot = Find(guid))
        {
            anyone = true;
            if (IsOut(bot))
                online.push_back(bot);
            else if (bot->IsBeingTeleported())
                moving = true;
        }

    if (!anyone)
    {
        // Its session is over: everything it counted starts anew.
        auto const it = g_Fights.find(lead);
        if (it == g_Fights.end())
            return;
        TofuAutonomousAlt::SetHunting(lead, false);
        std::unique_lock lock(g_Mutex);
        g_Fights.erase(it);
        for (uint32 guid : members)
            g_Mates.erase(guid);
        return;
    }
    if (online.empty())
    {
        auto const it = g_Fights.find(lead);
        if (huntTick && !moving && it != g_Fights.end() && it->second.hunting)
            EndHunt(lead, it->second, "it is busy elsewhere");
        return;
    }

    // What map threads read is changed on copies and written back at the end.
    Fight& fight = g_Fights.try_emplace(lead).first->second;
    ObjectGuid foe = fight.foe;
    bool rallied = fight.rallied;
    bool lost = fight.lost;
    bool healerAlive = false;

    std::vector<Player*> enemies;
    bool allAlive = true;
    for (Player* bot : online)
    {
        if (bot->IsAlive())
        {
            AddEnemies(bot, enemies);
            healerAlive |= JobOf(Low(bot)) == Job::HEALER;
        }
        else
            allAlive = false;

        std::unique_lock lock(g_Mutex);
        Mate& mate = g_Mates[Low(bot)];
        if (bot->IsAlive())
        {
            mate.dead = false;
            mate.ghostSince = 0;
            continue;
        }
        if (!mate.dead)  // its death was not seen, for example before a restart
        {
            mate.dead = true;
            mate.diedAt = now;
        }
    }

    // One enemy at a time for everyone; the last one stays the target for a while after the fight.
    if (!enemies.empty())
    {
        Judge(lead, fight, online, enemies, now);
        foe = fight.foe;
        fight.foeSeen = now;
        fight.shadowSeconds = 0;
    }
    else
        EndJudging(fight, online);
    if (enemies.empty() && foe)
    {
        Player* enemy = ObjectAccessor::FindConnectedPlayer(foe);
        if (lost || !enemy || now >= fight.foeSeen + FOE_SECONDS || fight.doneWith.contains(foe.GetCounter()) ||
            !enemy->IsAlive() || TofuTemperament::IsHardcore(enemy))
            foe.Clear();
    }

    // After a fight or a death the unit gathers, heals to full, and buffs itself. It goes on without a member that does
    // not come back in time.
    Player* first = online.front();
    if (!enemies.empty() || (fight.allAlive && !allAlive))
    {
        rallied = false;
        fight.rallySince = now;
        fight.restoredSince = 0;
    }
    else if (!rallied)
    {
        bool const together = allAlive && std::all_of(online.begin(), online.end(),
                                                      [first](Player* bot) { return IsTogether(bot, first); });
        bool const restored =
            std::all_of(online.begin(), online.end(),
                        [&fight](Player* bot)
                        {
                            if (!bot->IsAlive())
                                return true;
                            if (!fight.restoredSince)
                                return TofuTemperament::IsRestored(bot);
                            return bot->GetHealthPct() >= REBUFFED_HEALTH && ManaPct(bot) >= REBUFFED_MANA;
                        });
        if (!restored || (!together && now < fight.rallySince + RALLY_SECONDS))
            fight.restoredSince = 0;
        else if (!fight.restoredSince)
            fight.restoredSince = now;
        else if (now >= fight.restoredSince + REBUFF_SECONDS)
            rallied = true;
    }
    fight.allAlive = allAlive;

    // Lost: when nobody fights any more, everyone goes to another zone, the dead revived.
    if (lost && !fight.left && enemies.empty())
    {
        fight.left = true;
        for (Player* bot : online)
            TofuTemperament::Leave(Low(bot), bot->GetZoneId());
        LOG_INFO("server.loading", "TofuElites: the unit of {} has lost and leaves the zone.", first->GetName());
    }
    else if (lost && fight.left && allAlive)
    {
        lost = false;
        fight.left = false;
        rallied = true;
    }

    {
        std::unique_lock lock(g_Mutex);
        fight.foe = foe;
        fight.rallied = rallied;
        fight.lost = lost;
        fight.healerAlive = healerAlive;
    }

    for (Player* bot : online)
    {
        if (bot->IsAlive())
            continue;
        if (lost)
            continue;
        if (bot->isResurrectRequested())
        {
            if (!bot->HasCorpseReclaimDelay())
                bot->ResurectUsingRequestData();
            continue;
        }
        Mate mate;
        {
            std::shared_lock lock(g_Mutex);
            mate = g_Mates[Low(bot)];
        }
        BringGhostToBody(bot, mate, now);
        std::unique_lock lock(g_Mutex);
        g_Mates[Low(bot)] = mate;
    }

    if (huntTick && !moving && (allAlive || fight.hunting))
        UpdateHunt(lead, fight, online, now);
}
}  // namespace

void UpdateFights(uint32 diff)
{
    static uint32 passed = 0;
    static uint32 seconds = 0;
    passed += diff;
    if (passed < TICK_MS)
        return;
    passed = 0;
    if (!TofuTemperament::Enabled() || Units().empty())
        return;

    CountKills();
    bool const huntTick = ++seconds % HUNT_TICK_SECONDS == 0 && TofuModes::Enabled();
    uint32 const now = Now();
    for (auto const& [unit, members] : Units())
        UpdateUnit(members, now, huntTick);

    if (seconds % MINUTE == 0)
    {
        uint32 const nowMs = getMSTime();
        std::unique_lock lock(g_Mutex);
        std::erase_if(g_Looks, [nowMs](auto const& look) { return getMSTimeDiff(look.second.at, nowMs) >= LOOK_MS; });
    }
}

void RecordKill(uint32 killer, uint32 killed)
{
    if (!IsElite(killer) && !IsElite(killed))
        return;
    std::unique_lock lock(g_Mutex);
    g_NewKills.push_back({killer, killed});
}

void RecordDeath(uint32 guid)
{
    std::unique_lock lock(g_Mutex);
    Mate& mate = g_Mates[guid];
    mate.dead = true;
    mate.diedAt = Now();
    mate.ghostSince = 0;
}

bool IsDoneWith(uint32 guid, uint32 target)
{
    uint32 const lead = LeadOf(guid);
    std::shared_lock lock(g_Mutex);
    auto const it = g_Fights.find(lead);
    return it != g_Fights.end() && it->second.doneWith.contains(target);
}

bool KeepsLying(Player* bot)
{
    if (!bot || !IsElite(Low(bot)))
        return false;

    uint32 const lead = LeadOf(Low(bot));
    std::shared_lock lock(g_Mutex);
    auto const fight = g_Fights.find(lead);
    auto const mate = g_Mates.find(Low(bot));
    if (fight == g_Fights.end() || mate == g_Mates.end() || !mate->second.dead)
        return false;
    return fight->second.lost || (fight->second.healerAlive && Now() < mate->second.diedAt + HEALER_SECONDS);
}

bool RevivesItself(Player* bot)
{
    if (!bot || !IsElite(Low(bot)) || !TofuTemperament::Enabled() || !IsOut(bot))
        return false;

    std::shared_lock lock(g_Mutex);
    auto const mate = g_Mates.find(Low(bot));
    return mate == g_Mates.end() || !mate->second.dead || Now() < mate->second.diedAt + REVIVE_SECONDS;
}

bool WaitsToAccept(Player* bot)
{
    return bot && IsElite(Low(bot)) && TofuTemperament::Enabled() && IsOut(bot) && bot->HasCorpseReclaimDelay();
}

bool IsRallied(Player* bot)
{
    if (!bot || !IsElite(Low(bot)))
        return true;

    uint32 const lead = LeadOf(Low(bot));
    std::shared_lock lock(g_Mutex);
    auto const it = g_Fights.find(lead);
    return it == g_Fights.end() || it->second.rallied;
}

bool IsLeaving(Player* bot)
{
    if (!bot || !IsElite(Low(bot)))
        return false;

    std::shared_lock lock(g_Mutex);
    auto const mate = g_Mates.find(Low(bot));
    return mate != g_Mates.end() && mate->second.leaving;
}

bool IsFitForMate(Player* bot)
{
    if (!bot || !IsElite(Low(bot)) || !CanRejoin(bot))
        return false;

    std::vector<Player*> const mates = MatesNear(bot);
    std::shared_lock lock(g_Mutex);
    auto const fight = g_Fights.find(LeadOf(Low(bot)));
    if (fight == g_Fights.end() || fight->second.retreat)
        return false;
    return std::any_of(mates.begin(), mates.end(),
                       [bot](Player* mate)
                       {
                           auto const it = g_Mates.find(Low(mate));
                           return mate != bot && it != g_Mates.end() && it->second.fighting;
                       });
}

bool MayEngage(Player* bot, Player* target)
{
    if (!bot || !target || !IsElite(Low(bot)) || !TofuTemperament::Enabled())
        return true;

    Caution const caution = CautionOfUnit(Low(bot));
    if (IsFitForMate(bot))
    {
        std::shared_lock lock(g_Mutex);
        auto const fight = g_Fights.find(LeadOf(Low(bot)));
        return fight != g_Fights.end() && fight->second.odds >= caution.leave + REJOIN_ODDS;
    }

    return !IsLeaving(bot) && IsRallied(bot) && OddsAgainst(bot, target) >= caution.attack;
}

bool KeepsDistance(Player* bot)
{
    if (!bot || !IsElite(Low(bot)) || !TofuAutonomousAlt::IsHunting(bot))
        return false;

    ObjectGuid const claimed = TofuAutonomousAlt::GetGankClaim(Low(bot)).victim;
    Player* victim = claimed ? ObjectAccessor::GetPlayer(*bot, claimed) : nullptr;
    return victim && bot->IsWithinDist(victim, SHADOW_TOO_CLOSE) &&
           TofuAutonomousAlt::IsGankVictim(bot, victim, false) && !MayEngage(bot, victim);
}

ObjectGuid FoeOf(Player* bot)
{
    if (!bot || !IsElite(Low(bot)))
        return ObjectGuid::Empty;

    uint32 const lead = LeadOf(Low(bot));
    std::shared_lock lock(g_Mutex);
    auto const it = g_Fights.find(lead);
    return it != g_Fights.end() ? it->second.foe : ObjectGuid::Empty;
}
}  // namespace TofuElites
