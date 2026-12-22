#include "src/common.h"
#include "src/forwards/forwards.h"
#include "utils/chat_command.h"
#include "utils/log.h"
#include "src/player/manager.h"
#include "src/comm/manager.h"
#include "src/command/system.h"
#include "src/cs2admin.h"

#include <cstdlib>

// Console commands (server-side)
// Note: most mm_ commands are auto-registered by CS2ACommandSystem::RegisterConsoleCommands() as mirrors of chat commands.
// Only console-only commands are defined here.

CON_COMMAND_F(mm_admin_reload, "Reload CS2Admin config and admins", FCVAR_NONE)
{
	g_ThisPlugin.ReloadAll(true);
}

// The web panel sends it after an admin edit.
CON_COMMAND_F(sm_rehash, "Same as mm_rehash", FCVAR_NONE)
{
	g_CS2ACommandSystem.Dispatch("reloadadmins", mmu::Args(), -1);
}

// SourceMod's name for mm_reloadadmins.
CON_COMMAND_F(mm_rehash, "Rebuild admin cache from database and flat files", FCVAR_NONE)
{
	g_CS2ACommandSystem.Dispatch("reloadadmins", mmu::Args(), -1);
}

CON_COMMAND_F(mm_admin_version, "Display CS2Admin version", FCVAR_NONE)
{
	MMU_LOG_INFO("Plugin version %s, interfaces %s and %s.\n", PLUGIN_FULL_VERSION, CS2ADMIN_INTERFACE, CS2ADMIN_FORWARDS_INTERFACE);
}

// SourceBans++ web panel commands, sent over RCON.
// The panel already wrote the DB row, so these only update the game.

// Human player slot for a SteamID in any format, or -1 after logging.
static int FindWebTarget(const char *cmd, const std::string &steamid)
{
	uint64_t steamid64 = ParseSteamID64(steamid);
	const int slot = steamid64 != 0 ? g_CS2APlayerManager.FindSlotBySteamID64(steamid64) : -1;
	if (slot < 0)
	{
		MMU_LOG_INFO("%s: Player %s not on this server.\n", cmd, steamid.c_str());
	}
	return slot;
}

CON_COMMAND_F(sc_fw_block, "Web panel: mute/gag/silence a player (RCON)", FCVAR_NONE)
{
	// type 1 = mute, 2 = gag, 3 = silence. length in seconds, 0 = permanent, negative = session.
	std::vector<std::string> raw = mmu::SplitArgs(args.ArgS());
	if (raw.size() < 3)
	{
		META_CONPRINTF("Usage: sc_fw_block <type> <length> <steamid>\n");
		return;
	}

	int type = atoi(raw[0].c_str());
	int seconds = atoi(raw[1].c_str());
	const std::string &steamid = raw[2];

	if (type < 1 || type > 3)
	{
		MMU_LOG_WARN("sc_fw_block: invalid type %d.\n", type);
		return;
	}

	int targetSlot = FindWebTarget("sc_fw_block", steamid);
	if (targetSlot < 0)
	{
		return;
	}

	// Rounded up, so a sub-minute block does not become 0 (permanent).
	int minutes = seconds < 0 ? -1 : seconds / 60 + (seconds % 60 != 0);
	if (g_CS2ACommManager.BlockPlayer(targetSlot, type, minutes, "Blocked from web panel", -1, false))
	{
		MMU_LOG_INFO("sc_fw_block: Applied type=%d to %s for %d sec.\n", type, steamid.c_str(), seconds);
	}
	else
	{
		MMU_LOG_INFO("sc_fw_block: %s is already blocked, or a plugin refused it.\n", steamid.c_str());
	}
	// The panel's row has the issuer and the reason. A block sent by hand has none.
	if (g_CS2ACommManager.ActiveBlocks(targetSlot) & type)
	{
		g_CS2ACommManager.VerifyComms(targetSlot, g_CS2APlayerManager.Get(targetSlot)->steamid64);
	}
}

static void WebUnblock(const char *cmd, const CCommand &args, int type)
{
	std::vector<std::string> raw = mmu::SplitArgs(args.ArgS());
	if (raw.empty())
	{
		META_CONPRINTF("Usage: %s <steamid>\n", cmd);
		return;
	}

	int targetSlot = FindWebTarget(cmd, raw[0]);
	if (targetSlot >= 0)
	{
		const bool lifted = g_CS2ACommManager.UnblockPlayer(targetSlot, type, -1, false) != 0;
		MMU_LOG_INFO("%s: %s %s.\n", cmd, lifted ? "Lifted for" : "Nothing to lift for", raw[0].c_str());
	}
}

CON_COMMAND_F(sc_fw_ungag, "Web panel: ungag a player (RCON)", FCVAR_NONE)
{
	WebUnblock("sc_fw_ungag", args, COMM_GAG);
}

CON_COMMAND_F(sc_fw_unmute, "Web panel: unmute a player (RCON)", FCVAR_NONE)
{
	WebUnblock("sc_fw_unmute", args, COMM_MUTE);
}
