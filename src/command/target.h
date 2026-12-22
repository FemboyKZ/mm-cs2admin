#ifndef _INCLUDE_CS2A_TARGET_H_
#define _INCLUDE_CS2A_TARGET_H_

#include <string>
#include <vector>

// Target result: a list of matched player slots.
struct TargetResult
{
	std::vector<int> slots;
	std::string error;          // Nonempty if targeting failed
	bool isMultiTarget = false; // True if @all, @t, @ct etc.
};

// Player(s) by pattern, see mmu::FindTargets.
TargetResult CS2A_FindTargets(int callerSlot, const char *pattern);

// Single target function. Returns slot or -1.
int CS2A_FindTarget(int callerSlot, const char *pattern);
// CS2A_FindTarget without the error reply.
int CS2A_ResolveTarget(const char *pattern);
void CS2A_ReplyTargetError(int callerSlot, const std::string &error);

#endif // _INCLUDE_CS2A_TARGET_H_
