#include "command_util.h"

#include "src/admin/admin_manager.h"
#include "src/config/config.h"
#include "src/player/player_manager.h"
#include "src/utils/duration.h"
#include "src/utils/print_utils.h"

#include <tier0/icvar.h>

#include <algorithm>

namespace cmdutil
{
	bool CheckImmunity(int callerSlot, int targetSlot)
	{
		if (!g_CS2AAdminManager.CanTargetSlot(callerSlot, targetSlot))
		{
			ReplyImmune(callerSlot);
			return false;
		}
		return true;
	}

	void ReplyImmune(int callerSlot)
	{
		CS2A_ReplyToCommandT(callerSlot, "Cannot target this player (higher immunity).\n");
	}

	bool RefuseCheat(int slot, const char *name, bool isCheat)
	{
		ConVarRefAbstract cheats("sv_cheats");
		if (!isCheat || (cheats.IsConVarDataValid() && cheats.GetBool()))
		{
			return false;
		}
		CS2A_ReplyToCommandT(slot, "%s is cheat-protected and sv_cheats is off.\n", name);
		return true;
	}

	std::string CommandPrefix()
	{
		const std::string &prefixes = g_CS2AConfig.general.commandPrefix;
		return prefixes.empty() ? "!" : prefixes.substr(0, 1);
	}

	bool ParseDurationArg(int slot, const std::string &arg, int &minutes)
	{
		minutes = CS2A_ParseDuration(arg.c_str());
		if (minutes < 0)
		{
			CS2A_ReplyToCommandT(slot, "Invalid time. Use minutes (e.g. 30) or suffixes: h(ours), d(ays), w(eeks), mo(nths). 0 = permanent.\n");
			return false;
		}
		return true;
	}

	bool ResolveHistoryTarget(int slot, const std::string &arg, std::string &authid)
	{
		authid = NormalizeAuthId(arg);
		if (!authid.empty())
		{
			return true;
		}
		int target = CS2A_FindTarget(slot, arg.c_str());
		PlayerInfo *player = g_CS2APlayerManager.Get(target);
		if (!player)
		{
			return false;
		}
		authid = player->authid;
		return true;
	}

	int PageRange(int &page, int count, int &start, int &end)
	{
		const int perPage = 8;
		int totalPages = (count + perPage - 1) / perPage;
		page = std::max(1, std::min(page, totalPages));
		start = (page - 1) * perPage;
		end = std::min(start + perPage, count);
		return totalPages;
	}

	std::string PlayerName(int slot)
	{
		PlayerInfo *player = g_CS2APlayerManager.Get(slot);
		return player ? player->name : "Unknown";
	}
} // namespace cmdutil
