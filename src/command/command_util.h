#ifndef _INCLUDE_CS2A_COMMAND_UTIL_H_
#define _INCLUDE_CS2A_COMMAND_UTIL_H_

#include "interfaces/cs2admin/ics2admin.h"
#include "src/command/command_system.h"
#include "src/command/target.h"

#include <string>

void RegisterBanCommands(CS2ACommandSystem &commands);
void RegisterCommCommands(CS2ACommandSystem &commands);
void RegisterPlayerCommands(CS2ACommandSystem &commands);
void RegisterServerCommands(CS2ACommandSystem &commands);
void RegisterSelfCommands(CS2ACommandSystem &commands);

namespace cmdutil
{
	inline const mmu::ArgSpec kTargetKey {{{"player", "target"}}, "player"};
	inline const mmu::ArgSpec kBlockKeys {{{"player", "target"}, {"time"}, {"reason"}}, "player"};

	// The first character of CommandPrefix, which may list several.
	std::string CommandPrefix();

	// True when the action is allowed. Console, self, root and non-admin targets always pass. False after replying.
	bool CheckImmunity(int callerSlot, int targetSlot);
	void ReplyImmune(int callerSlot);

	// True after replying. Only the console checks sv_cheats by itself.
	bool RefuseCheat(int slot, const char *name, bool isCheat);

	// Minutes from a time argument, 0 for permanent. False after replying.
	bool ParseDurationArg(int slot, const std::string &arg, int &minutes);

	// A SteamID in any format also covers offline players, anything else is an online target. False after replying.
	bool ResolveHistoryTarget(int slot, const std::string &arg, std::string &authid);

	// Clamps `page` and gives the [start, end) index range for a listing of `count` entries.
	// Returns the total page count.
	int PageRange(int &page, int count, int &start, int &end);

	std::string PlayerName(int slot);
} // namespace cmdutil

#endif // _INCLUDE_CS2A_COMMAND_UTIL_H_
