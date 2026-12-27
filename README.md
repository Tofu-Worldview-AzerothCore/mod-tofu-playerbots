# mod-playerbots

Fork of [mod-playerbots](https://github.com/mod-playerbots/mod-playerbots) by the mod-playerbots team, which fills an AzerothCore server with computer-controlled players (bots). This fork makes a small server feel lived in.

<!-- screenshot: Bots following a mounted player in a wide formation (docs/mod-playerbots.png) -->

- A fixed bot population: each bot keeps a role and level range, and bots log in and out in shifts.
- Formations for a player's own bots, each in a close and a wide spacing.
- Gear tiers, so random bots of one level are not all equipped alike.
- Hooks used by other Tofu Worldview modules: autonomous alts, a bot chat channel, and bot reports.

## Install

Clone into your AzerothCore source: `git clone https://github.com/Tofu-Worldview-AzerothCore/mod-tofu-playerbots modules/mod-playerbots`, re-run CMake, and rebuild. Copy `conf/playerbots.conf.dist` to `playerbots.conf`.

Requires the [Playerbot branch of AzerothCore](https://github.com/mod-playerbots/azerothcore-wotlk/tree/Playerbot).

License: GPL-2.0. Maintained for [Tofu Worldview](https://github.com/Tofu-Worldview-AzerothCore).
