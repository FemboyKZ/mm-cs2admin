#include "util.h"
#include "history.h"

#include "src/admin/manager.h"
#include "src/ban/manager.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/menu/admin.h"
#include "src/player/manager.h"
#include "src/utils/duration.h"
#include "src/chat/print.h"

using namespace cmdutil;
using namespace menuflow;

// Validate an IPv4 address string (e.g. "192.168.1.1").
static bool IsValidIPv4(const char *ip)
{
	if (!ip || !*ip)
	{
		return false;
	}
	int parts = 0;
	int num = 0;
	bool hasDigit = false;
	for (const char *p = ip;; p++)
	{
		if (*p >= '0' && *p <= '9')
		{
			// A leading zero never matches a player's address.
			if (hasDigit && num == 0)
			{
				return false;
			}
			num = num * 10 + (*p - '0');
			if (num > 255)
			{
				return false;
			}
			hasDigit = true;
		}
		else if (*p == '.' || *p == '\0')
		{
			if (!hasDigit)
			{
				return false;
			}
			parts++;
			if (*p == '\0')
			{
				break;
			}
			num = 0;
			hasDigit = false;
		}
		else
		{
			return false;
		}
	}
	return parts == 4;
}

// ParseDurationArg for a ban. False after replying.
static bool ParseBanTime(int slot, const std::string &arg, int &minutes)
{
	if (!ParseDurationArg(slot, arg, minutes))
	{
		return false;
	}
	if (minutes == 0 && !g_CS2ACommandSystem.CanBanPermanently(slot))
	{
		CS2A_ReplyToCommandT(slot, "You do not have permission to ban permanently.\n");
		return false;
	}
	return true;
}

// False after replying.
static bool DatabaseAvailable(int slot)
{
	if (!g_CS2ADatabase.AcceptsWrites())
	{
		CS2A_ReplyToCommandT(slot, "Database not available.\n");
		return false;
	}
	return true;
}

void RegisterBanCommands(CS2ACommandSystem &commands)
{
	// !ban <target> time=<time> [reason=]
	commands.RegisterCommand("ban", "basebans", CS2ADMIN_FLAG_BAN, kBlockKeys,
							 "Usage: !ban <target> time=<time> [reason=<text>] (time: minutes, or 1h/2d/1w/1mo)\n",
							 [](int slot, const mmu::Args &args)
							 {
								 if (args.Empty() && MenuPickerAvailable(slot))
								 {
									 StartPunishFlow(slot, "ban", "Ban");
									 return;
								 }

								 if (!args.Has("player") || !args.Has("time"))
								 {
									 g_CS2ACommandSystem.ReplyUsage(slot, "ban");
									 return;
								 }

								 int target = CS2A_FindTarget(slot, args.Get("player")->c_str());
								 if (target < 0)
								 {
									 return;
								 }

								 if (target == slot)
								 {
									 CS2A_ReplyToCommandT(slot, "You cannot ban yourself.\n");
									 return;
								 }

								 PlayerInfo *targetPlayer = g_CS2APlayerManager.Get(target);
								 if (targetPlayer && targetPlayer->fakePlayer)
								 {
									 CS2A_ReplyToCommandT(slot, "Bots cannot be banned.\n");
									 return;
								 }

								 if (!CheckImmunity(slot, target))
								 {
									 return;
								 }

								 int time = 0;
								 if (!ParseBanTime(slot, *args.Get("time"), time))
								 {
									 return;
								 }

								 if (!DatabaseAvailable(slot))
								 {
									 return;
								 }

								 if (!g_CS2ABanManager.BanPlayer(target, time, args.GetOr("reason", "").c_str(), slot))
								 {
									 CS2A_ReplyToCommandT(slot, "Could not add the ban.\n");
								 }
							 });

	// !unban <steamid>
	commands.RegisterCommand("unban", "basebans", CS2ADMIN_FLAG_UNBAN, {{{"steamid", "ip"}}, "steamid"},
							 "Usage: !unban <steamid|ip> (STEAM_0:X:Y, SteamID64, [U:1:X] or an IPv4 address)\n",
							 [](int slot, const mmu::Args &args)
							 {
								 if (!g_CS2AConfig.general.unban)
								 {
									 CS2A_ReplyToCommandT(slot, "This command is disabled on this server. Use the web panel instead.\n");
									 return;
								 }

								 const std::string arg = args.GetOr("steamid", "");
								 const bool ip = IsValidIPv4(arg.c_str());
								 // The unban query matches on the suffix, and a LIKE wildcard would match every row.
								 const std::string target = ip ? arg : NormalizeAuthId(arg);
								 if (target.empty())
								 {
									 g_CS2ACommandSystem.ReplyUsage(slot, "unban");
									 return;
								 }

								 PlayerInfo *caller = g_CS2APlayerManager.Get(slot);
								 auto reply = [slot, callerId = caller ? caller->steamid64 : 0, target, ip](CS2ABanManager::UnbanResult result)
								 {
									 if (slot >= 0 && !g_CS2APlayerManager.GetHeldBy(slot, callerId))
									 {
										 return;
									 }
									 switch (result)
									 {
										 case CS2ABanManager::UnbanResult::NoDatabase:
											 CS2A_ReplyToCommandT(slot, "Database not available.\n");
											 break;
										 case CS2ABanManager::UnbanResult::NotBanned:
											 CS2A_ReplyToCommandT(slot, "No active ban found for %s.\n", target.c_str());
											 break;
										 case CS2ABanManager::UnbanResult::Unbanned:
											 CS2A_ReplyToCommandT(slot, ip ? "IP %s is unbanned.\n" : "%s is unbanned.\n", target.c_str());
											 break;
										 case CS2ABanManager::UnbanResult::Queued:
											 CS2A_ReplyToCommandT(slot, "The database is unreachable, the unban of %s is sent once it is back.\n",
																  target.c_str());
											 break;
									 }
								 };
								 if (ip)
								 {
									 g_CS2ABanManager.UnbanIP(target, slot, reply);
								 }
								 else
								 {
									 g_CS2ABanManager.Unban(target, slot, reply);
								 }
							 });

	// !addban <steamid> time=<time> [reason=] - offline ban by SteamID
	commands.RegisterCommand("addban", "basebans", CS2ADMIN_FLAG_RCON, {{{"steamid"}, {"time"}, {"reason"}}, "steamid"},
							 "Usage: !addban <steamid> time=<time> [reason=<text>] (time: minutes, or 1h/2d/1w/1mo)\n",
							 [](int slot, const mmu::Args &args)
							 {
								 if (!g_CS2AConfig.general.addban)
								 {
									 CS2A_ReplyToCommandT(slot, "This command is disabled on this server. Use the web panel instead.\n");
									 return;
								 }

								 if (args.Empty() && MenuPickerAvailable(slot))
								 {
									 StartOfflineBanFlow(slot);
									 return;
								 }

								 std::string authid = args.Has("steamid") ? NormalizeAuthId(*args.Get("steamid")) : "";
								 if (authid.empty() || !args.Has("time"))
								 {
									 g_CS2ACommandSystem.ReplyUsage(slot, "addban");
									 return;
								 }

								 int time = 0;
								 if (!ParseBanTime(slot, *args.Get("time"), time))
								 {
									 return;
								 }

								 if (!DatabaseAvailable(slot))
								 {
									 return;
								 }
								 const std::string reason = args.GetOr("reason", "");

								 // Online: the full ban path, kick and announcement included. Not via !ban, the caller may lack its flag.
								 int online = g_CS2APlayerManager.FindSlotBySteamID64(ParseSteamID64(authid));
								 if (online >= 0)
								 {
									 if (online == slot)
									 {
										 CS2A_ReplyToCommandT(slot, "You cannot ban yourself.\n");
									 }
									 else if (CheckImmunity(slot, online) && !g_CS2ABanManager.BanPlayer(online, time, reason.c_str(), slot))
									 {
										 CS2A_ReplyToCommandT(slot, "Could not add the ban.\n");
									 }
									 return;
								 }

								 // An offline target still has an admin record to respect.
								 AdminEntry target;
								 if (g_CS2AAdminManager.LookupAdmin(authid.c_str(), target) && !g_CS2AAdminManager.CanTarget(slot, target.immunity))
								 {
									 ReplyImmune(slot);
									 return;
								 }

								 std::string name;
								 std::string ip;
								 for (const DisconnectedPlayer &dc : g_CS2APlayerManager.GetDisconnectedPlayers())
								 {
									 if (dc.steamid64 == ParseSteamID64(authid))
									 {
										 name = dc.name;
										 ip = dc.ip;
									 }
								 }

								 if (!g_CS2ABanManager.AddBan(authid.c_str(), name.c_str(), ip.c_str(), time, reason.c_str(), slot))
								 {
									 CS2A_ReplyToCommandT(slot, "Could not add the ban.\n");
									 return;
								 }
								 CS2A_ReplyToCommandT(slot, "Ban added for %s.\n", authid.c_str());
							 });

	// !banip <ip> time=<time> [reason=]
	commands.RegisterCommand("banip", "basebans", CS2ADMIN_FLAG_BAN, {{{"ip"}, {"time"}, {"reason"}}, "ip"},
							 "Usage: !banip <ip> time=<time> [reason=<text>] (time: minutes, or 1h/2d/1w/1mo)\n",
							 [](int slot, const mmu::Args &args)
							 {
								 if (!args.Has("ip") || !args.Has("time"))
								 {
									 g_CS2ACommandSystem.ReplyUsage(slot, "banip");
									 return;
								 }

								 const char *ip = args.Get("ip")->c_str();
								 if (!IsValidIPv4(ip))
								 {
									 CS2A_ReplyToCommandT(slot, "Invalid IP address format.\n");
									 return;
								 }

								 int time = 0;
								 if (!ParseBanTime(slot, *args.Get("time"), time))
								 {
									 return;
								 }
								 if (!DatabaseAvailable(slot))
								 {
									 return;
								 }
								 const std::string reason = args.GetOr("reason", "");

								 // The reconnect ban check runs before admin rights are assigned, so an IP ban locks a higher-immunity admin out
								 // permanently. One protected player on that address refuses the whole command.
								 for (int i = 0; i < MAXPLAYERS; i++)
								 {
									 PlayerInfo *player = g_CS2APlayerManager.Get(i);
									 if (!player || player->fakePlayer || player->ip != ip)
									 {
										 continue;
									 }
									 if (i == slot)
									 {
										 CS2A_ReplyToCommandT(slot, "You cannot ban yourself.\n");
										 return;
									 }
									 if (!CheckImmunity(slot, i))
									 {
										 return;
									 }
								 }

								 if (!g_CS2ABanManager.BanIP(ip, time, reason.c_str(), slot))
								 {
									 CS2A_ReplyToCommandT(slot, "Could not add the ban.\n");
									 return;
								 }
								 CS2A_ReplyToCommandT(slot, "IP %s banned.\n", ip);
							 });

	// !kick <target> [reason=]
	commands.RegisterCommand("kick", "basecommands", CS2ADMIN_FLAG_KICK, {{{"player", "target"}, {"reason"}}, "player"},
							 "Usage: !kick <target> [reason=<text>]\n",
							 [](int slot, const mmu::Args &args)
							 {
								 if (!args.Has("player"))
								 {
									 if (args.Empty() && MenuPickerAvailable(slot))
									 {
										 StartPunishFlow(slot, "kick", "Kick", false);
										 return;
									 }
									 g_CS2ACommandSystem.ReplyUsage(slot, "kick");
									 return;
								 }

								 int target = CS2A_FindTarget(slot, args.Get("player")->c_str());
								 if (target < 0)
								 {
									 return;
								 }

								 if (target == slot)
								 {
									 CS2A_ReplyToCommandT(slot, "You cannot kick yourself.\n");
									 return;
								 }

								 if (!CheckImmunity(slot, target))
								 {
									 return;
								 }

								 if (!g_CS2ABanManager.KickPlayer(target, slot, args.GetOr("reason", "").c_str()))
								 {
									 CS2A_ReplyToCommandT(slot, "Could not kick %s.\n", PlayerName(target).c_str());
								 }
							 });

	// !listbans <target>
	commands.RegisterCommand("listbans", "basebans", CS2ADMIN_FLAG_BAN, kTargetKey, "Usage: !listbans <target|steamid|ip>\n",
							 [](int slot, const mmu::Args &args)
							 {
								 if (args.Empty())
								 {
									 if (MenuPickerAvailable(slot))
									 {
										 StartTargetOnlyFlow(slot, "listbans", "List Bans", false, false);
										 return;
									 }
									 g_CS2ACommandSystem.ReplyUsage(slot, "listbans");
									 return;
								 }

								 const std::string &who = *args.Get("player");
								 if (IsValidIPv4(who.c_str()))
								 {
									 CS2A_ListBans(slot, "", who);
									 return;
								 }
								 std::string authid;
								 if (ResolveHistoryTarget(slot, who, authid))
								 {
									 const PlayerInfo *online =
										 g_CS2APlayerManager.Get(g_CS2APlayerManager.FindSlotBySteamID64(ParseSteamID64(authid)));
									 CS2A_ListBans(slot, authid, online ? online->ip : "");
								 }
							 });

	// !listdc - Show recently disconnected players
	commands.RegisterCommand(
		"listdc", "basecommands", CS2ADMIN_FLAG_BAN, {}, "",
		[](int slot, const mmu::Args &args)
		{
			const auto &disconnected = g_CS2APlayerManager.GetDisconnectedPlayers();

			if (disconnected.empty())
			{
				CS2A_ReplyToCommandT(slot, "No recently disconnected players.\n");
				return;
			}

			double curtime = Plat_FloatTime();

			CS2A_ReplyToCommandT(slot, "Recently Disconnected Players:\n");

			// Show most recent first
			for (int i = (int)disconnected.size() - 1; i >= 0; i--)
			{
				const DisconnectedPlayer &dc = disconnected[i];

				std::string authid = SteamID64ToAuthId(dc.steamid64);
				std::string timeAgo = CS2A_FormatAgo(slot, curtime > 0.0 && dc.disconnectTime > 0.0 ? curtime - dc.disconnectTime : 0.0);

				CS2A_ReplyToCommandT(slot, "  %s (%s) [%s] - %s\n", dc.name.c_str(), authid.c_str(), dc.ip.c_str(), timeAgo.c_str());
			}

			CS2A_ReplyToCommandT(slot, "%d player(s) recently disconnected\n", (int)disconnected.size());
		});
}
