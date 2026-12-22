#include "target.h"

#include "game/target.h"
#include "src/lang/translations.h"
#include "src/player/player_manager.h"
#include "src/utils/print_utils.h"

static TargetResult FindTargets(int callerSlot, const char *pattern, mmu::TargetMode mode)
{
	mmu::TargetResult found = mmu::FindTargets(
		callerSlot, pattern ? pattern : "",
		[](int slot, mmu::TargetCandidate &who)
		{
			PlayerInfo *p = g_CS2APlayerManager.Get(slot);
			if (!p)
			{
				return false;
			}
			who = {p->steamid64, p->fakePlayer};
			return true;
		},
		mode);
	TargetResult result;
	result.slots = std::move(found.slots);
	result.error = std::move(found.error);
	result.isMultiTarget = found.group;
	return result;
}

TargetResult CS2A_FindTargets(int callerSlot, const char *pattern)
{
	return FindTargets(callerSlot, pattern, mmu::TargetMode::Many);
}

int CS2A_FindTarget(int callerSlot, const char *pattern)
{
	TargetResult result = FindTargets(callerSlot, pattern, mmu::TargetMode::One);
	if (!result.error.empty())
	{
		CS2A_ReplyTargetError(callerSlot, result.error);
		return -1;
	}
	return result.slots[0];
}

void CS2A_ReplyTargetError(int callerSlot, const std::string &error)
{
	CS2A_ReplyToCommand(callerSlot, "%s\n", CS2A_Translate(callerSlot, error.c_str()).c_str());
}

int CS2A_ResolveTarget(const char *pattern)
{
	TargetResult result = FindTargets(-1, pattern, mmu::TargetMode::One);
	return result.error.empty() ? result.slots[0] : -1;
}
