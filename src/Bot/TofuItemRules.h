/*
 * Tofu Worldview: which gear exists in play, and what happens to gear that does not. The core's data holds thousands of test, deprecated, and unfinished items; this lists the gear with a source once at startup, so bots are only given that, nobody wears a dev item, and one that a character holds is removed at its login.
 */

#ifndef PLAYERBOTS_TOFUITEMRULES_H
#define PLAYERBOTS_TOFUITEMRULES_H

#include "Define.h"

class Item;
class Player;
struct ItemTemplate;

namespace TofuItemRules
{
// Reads Playerbots.TofuItems.* and the sources in the world database. Called before the bots' item caches are built. When the sources look incomplete, everything below answers as if every item were fine.
void Load();

// Gear with a source: loot, a vendor, a quest, an achievement, a craft someone can learn, a starting outfit, or an item that makes it. True for anything that is not gear. Any thread.
bool Obtainable(ItemTemplate const* proto);

// Like Obtainable, but for any item, not only weapons and armor: enchant sources and gems. Any thread.
bool Sourced(ItemTemplate const* proto);

// Stock gear with no source at all that is also flagged hidden or deprecated, or named like a test item, and every item of Playerbots.TofuItems.DevItems. Narrower than !Obtainable, because it is deleted. Any thread.
bool IsDevItem(ItemTemplate const* proto);

// Whether the character may put the item on: anything but a dev item that RemoveDevItems would take. A GM in GM mode may wear them. Any thread.
bool MayEquip(Player* player, Item const* item);

// Removes the dev items the character wears or carries, its bank included, and tells the player, or the bot's master. A random bot loses all of them and gets the slots refilled. Everyone else loses those that bind on pickup, and the tradable ones only with Playerbots.TofuItems.Tradable = 1, because the auction house bot sells some of them. World thread, at login.
void RemoveDevItems(Player* player);
}  // namespace TofuItemRules

#endif
