/*
 * This file is part of the mod-playerbots module for AzerothCore. See AUTHORS file for Copyright
 * information; released under GNU GPL v2 license, redistribute/modify under version 2 of the License,
 * or (at your option) any later version.
 */

// A file of its own: IndividualProgression.h and PlayerbotAI.h cannot be included together (both name an enumerator
// GENERAL).

#include "TofuSeekGifts.h"

#if __has_include("IndividualProgression.h")
#include "IndividualProgression.h"
#define TOFU_SEEK_HAS_PROGRESSION
#endif

namespace TofuSeek
{
uint32 ExpansionOf([[maybe_unused]] Player* player)
{
#ifdef TOFU_SEEK_HAS_PROGRESSION
    if (sIndividualProgression->enabled && sIndividualProgression->isProgressionCharacter(player))
    {
        if (!sIndividualProgression->hasPassedProgression(player, PROGRESSION_PRE_TBC))
            return 0;
        if (!sIndividualProgression->hasPassedProgression(player, PROGRESSION_TBC_TIER_5))
            return 1;
    }
#endif
    return 2;
}
}  // namespace TofuSeek
