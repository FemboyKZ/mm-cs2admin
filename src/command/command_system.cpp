#include "command_system.h"
#include "rcon.h"
#include "weapons.h"
#include "utils/chat_command.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/compat/foreign_plugins.h"
#include "src/map/map_manager.h"
#include "src/menu/admin_menu.h"
#include "src/menu/menu_bridge.h"
#include "src/player/player_manager.h"
#include "src/tags/tag_manager.h"
#include "src/ban/ban_manager.h"
#include "src/comm/comm_manager.h"
#include "src/admin/admin_manager.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/forwards/forwards.h"
#include "src/lang/translations.h"
#include "src/utils/duration.h"
#include "src/utils/print_utils.h"
#include "src/utils/discord_notify.h"
#include "sdk/entity/ccsplayercontroller.h"
#include "sdk/entity/ccsplayerpawn.h"

#include <algorithm>
#include <ctime>
#include <cctype>
#include <cstdlib>
#include <fstream>
#include <functional>

using namespace menuflow;

// Strip characters that could be interpreted as command separators by the engine.
static std::string SanitizeForServerCommand(const std::string &input)
{
	std::string result;
	result.reserve(input.size());
	for (char c : input)
	{
		if (c != ';' && c != '\n' && c != '\r')
		{
			result += c;
		}
	}
	return result;
}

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

// Checks against an admin record rather than a live slot, for a target who is not connected.
static bool CheckImmunityAgainst(int callerSlot, int targetImmunity)
{
	if (!g_CS2AAdminManager.CanTarget(callerSlot, targetImmunity))
	{
		CS2A_ReplyToCommandT(callerSlot, "Cannot target this player (higher immunity).\n");
		return false;
	}
	return true;
}

// True when the action is allowed. Console, self, root and non-admin targets always pass.
static bool CheckImmunity(int callerSlot, int targetSlot)
{
	if (!g_CS2AAdminManager.CanTargetSlot(callerSlot, targetSlot))
	{
		CS2A_ReplyToCommandT(callerSlot, "Cannot target this player (higher immunity).\n");
		return false;
	}
	return true;
}

// CommandPrefix may list several characters.
static std::string CommandPrefix()
{
	const std::string &prefixes = g_CS2AConfig.general.commandPrefix;
	return prefixes.empty() ? "!" : prefixes.substr(0, 1);
}

// Minutes from a time argument, 0 for permanent. False after replying.
static bool ParseDurationArg(int slot, const std::string &arg, int &minutes)
{
	minutes = CS2A_ParseDuration(arg.c_str());
	if (minutes < 0)
	{
		CS2A_ReplyToCommandT(slot, "Invalid time. Use minutes (e.g. 30) or suffixes: h(ours), d(ays), w(eeks), m(onths). 0 = permanent.\n");
		return false;
	}
	return true;
}

// Names what a silence or unsilence actually did, given the COMM_MUTE/COMM_GAG bits it returned. Null when it did nothing.
static const char *CommActionName(int applied, const char *both, const char *mute, const char *gag)
{
	if (applied == (COMM_MUTE | COMM_GAG))
	{
		return both;
	}
	if (applied == COMM_MUTE)
	{
		return mute;
	}
	if (applied == COMM_GAG)
	{
		return gag;
	}
	return nullptr;
}

// A block command's time= and reason=. No time uses DefaultMinutes.
// minutes is 0 for permanent, -1 for session. False after replying.
static bool ParseBlockArgs(int slot, const mmu::Args &args, const char *defaultReason, int &minutes, std::string &reason)
{
	if (const std::string *time = args.Get("time"))
	{
		if (!ParseDurationArg(slot, *time, minutes))
		{
			return false;
		}
	}
	else
	{
		int defaultTime = g_CS2AConfig.comms.defaultMinutes;
		minutes = defaultTime < 0 ? -1 : (defaultTime == 0 ? 30 : defaultTime);
	}

	if (minutes >= 0 && !g_CS2ACommManager.IsAllowedLength(slot, minutes))
	{
		CS2A_ReplyToCommandT(slot, "You cannot issue blocks longer than %s.\n", CS2A_FormatDuration(slot, g_CS2AConfig.comms.maxMinutes).c_str());
		return false;
	}

	reason = args.GetOr("reason", defaultReason);
	return true;
}

// A SteamID in any format also covers offline players, anything else is an online target. False after replying.
static bool ResolveHistoryTarget(int slot, const std::string &arg, std::string &authid)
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

// One !who row.
static void ReplyAdminLine(int slot, const PlayerInfo &player, const AdminEntry &admin)
{
	std::string group;
	for (const std::string &groupName : admin.groups)
	{
		group += (group.empty() ? "" : ", ") + groupName;
	}
	CS2A_ReplyToCommandT(slot, "  %s [%s] flags: %s imm: %d\n", player.name.c_str(),
						 group.empty() ? CS2A_Translate(slot, "(no group)").c_str() : group.c_str(),
						 CS2AAdminManager::FlagsToString(admin.flags).c_str(), admin.immunity);
}

// Clamps `page` and gives the [start, end) index range for a listing of `count` entries.
// Returns the total page count.
static int PageRange(int &page, int count, int &start, int &end)
{
	const int perPage = 8;
	int totalPages = (count + perPage - 1) / perPage;
	page = std::max(1, std::min(page, totalPages));
	start = (page - 1) * perPage;
	end = std::min(start + perPage, count);
	return totalPages;
}

// False after replying when the caller may not lift an active block of `types` (COMM_MUTE/COMM_GAG bits).
static bool CheckCanLift(int slot, int target, int types)
{
	if (((types & COMM_MUTE) && !g_CS2ACommManager.CanLiftBlock(slot, target, COMM_MUTE))
		|| ((types & COMM_GAG) && !g_CS2ACommManager.CanLiftBlock(slot, target, COMM_GAG)))
	{
		CS2A_ReplyToCommandT(slot, "You cannot lift a block placed by an admin with higher immunity.\n");
		return false;
	}
	return true;
}

// Runs `apply` on each connected target the caller may act on, for the commands that take @all, @t and the like.
// Returns how many `apply` accepted, or -1 after replying to a pattern that matched nobody.
template<typename Fn>
static int ForEachTarget(int slot, const std::string &pattern, TargetResult &targets, Fn apply)
{
	targets = CS2A_FindTargets(slot, pattern.c_str());
	if (!targets.error.empty())
	{
		CS2A_ReplyToCommandT(slot, "%s\n", CS2A_Translate(slot, targets.error.c_str()).c_str());
		return -1;
	}
	int applied = 0;
	for (int targetSlot : targets.slots)
	{
		if (CheckImmunity(slot, targetSlot) && g_CS2APlayerManager.Get(targetSlot) && apply(targetSlot))
		{
			applied++;
		}
	}
	return applied;
}

static CCSPlayerPawn *AlivePawn(int slot)
{
	CCSPlayerController *controller = CCSPlayerController::FromSlot(slot);
	return controller && controller->m_bPawnIsAlive() ? controller->GetPlayerPawn() : nullptr;
}

static std::string PlayerName(int slot)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	return player ? player->name : "Unknown";
}

static void SubmitAdminPassword(int slot, const std::string &password)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player)
	{
		return;
	}

	// Rights are only assigned after that, and the try would count as a wrong one.
	if (!player->authenticated)
	{
		CS2A_ReplyToCommandT(slot, "Steam has not confirmed your account yet. Try again in a moment.\n");
		return;
	}

	if (!g_CS2AAdminManager.SubmitPassword(slot, password))
	{
		CS2A_ReplyToCommandT(slot, "No admin rights were unlocked.\n");
		return;
	}

	// Tag eligibility reads the admin entry.
	g_CS2ATagManager.LoadPlayerPref(slot, player->steamid64);
	g_CS2ATagManager.UpdateClanTag(slot);
	CS2A_ReplyToCommandT(slot, "Admin rights unlocked.\n");
}

CS2ACommandSystem g_CS2ACommandSystem;

void CS2ACommandSystem::RegisterCommand(const char *name, const char *group, uint32_t defaultFlag, mmu::ArgSpec keys, const char *usage,
										ChatCommandCallback callback)
{
	std::string lower = str::ToLower(name);
	m_commands[lower] = {group, defaultFlag, std::move(keys), usage, std::move(callback)};
}

bool CS2ACommandSystem::CanUse(int slot, const std::string &name, const Command &command) const
{
	return g_CS2AAdminManager.CanPlayerUseCommand(slot, name.c_str(), command.group, command.defaultFlag);
}

bool CS2ACommandSystem::CanRun(int slot, const char *name) const
{
	auto it = m_commands.find(name);
	return it != m_commands.end() && CanUse(slot, it->first, it->second);
}

void CS2ACommandSystem::Run(const std::string &name, const Command &command, int slot, const mmu::Args &args, bool silent)
{
	if (!CanUse(slot, name, command))
	{
		CS2A_ReplyToCommandT(slot, "You do not have permission to use this command.\n");
		return;
	}
	command.callback(slot, args, silent);
}

void CS2ACommandSystem::ParseAndRun(const std::string &name, const Command &command, int slot, const std::string &line, bool silent)
{
	mmu::Args args;
	std::string what;
	// Nothing to get wrong for a command without keys, so extra words are ignored like before.
	const mmu::ArgError error = command.keys.keys.empty() ? mmu::ArgError::None : mmu::ParseArgs(line, command.keys, args, &what);
	if (error == mmu::ArgError::None)
	{
		Run(name, command, slot, args, silent);
		return;
	}
	if (!CanUse(slot, name, command))
	{
		CS2A_ReplyToCommandT(slot, "You do not have permission to use this command.\n");
		return;
	}
	if (error == mmu::ArgError::UnknownKey)
	{
		CS2A_ReplyToCommandT(slot, "Unknown key %s=.\n", what.c_str());
	}
	else if (error == mmu::ArgError::StrayText)
	{
		CS2A_ReplyToCommandT(slot, "Put %s after a key, like key=value.\n", what.c_str());
	}
	else
	{
		CS2A_ReplyToCommandT(slot, "A quote is left open.\n");
	}
	ReplyUsage(slot, name.c_str());
}

void CS2ACommandSystem::ReplyUsage(int slot, const char *name) const
{
	auto it = m_commands.find(name);
	if (it == m_commands.end() || !it->second.usage[0])
	{
		return;
	}
	// Usage lines are written with "!".
	std::string text = CS2A_Translate(slot, it->second.usage);
	if (const size_t bang = text.find('!'); bang != std::string::npos)
	{
		text.replace(bang, 1, CommandPrefix());
	}
	CS2A_ReplyToCommand(slot, "%s", text.c_str());
}

void CS2ACommandSystem::PromptText(int slot, std::function<void(int slot, const std::string &text)> onText, std::function<void(int slot)> onCancel)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!mmu::ValidSlot(slot) || !player)
	{
		return;
	}
	m_prompts[slot] = {player->steamid64, Plat_FloatTime() + 60.0, std::move(onText), std::move(onCancel)};
}

bool CS2ACommandSystem::PromptWaiting(int slot)
{
	if (!mmu::ValidSlot(slot) || !m_prompts[slot].onText)
	{
		return false;
	}
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player || player->steamid64 != m_prompts[slot].steamid64 || Plat_FloatTime() > m_prompts[slot].expires)
	{
		m_prompts[slot] = {};
		return false;
	}
	return true;
}

bool CS2ACommandSystem::IsChatHidden(int slot)
{
	return PromptWaiting(slot) || (mmu::ValidSlot(slot) && m_sayHidden[slot]);
}

void CS2ACommandSystem::EndSay(int slot)
{
	if (mmu::ValidSlot(slot))
	{
		m_sayHidden[slot] = false;
	}
}

bool CS2ACommandSystem::ConsumePromptedText(int slot, const char *message)
{
	if (!PromptWaiting(slot))
	{
		return false;
	}

	std::string text = mmu::StripSayQuotes(message);
	if (text.empty())
	{
		return false;
	}
	const bool prefixed = g_CS2AConfig.general.commandPrefix.find(text[0]) != std::string::npos
						  || g_CS2AConfig.general.silentCommandPrefix.find(text[0]) != std::string::npos;
	std::string word = str::ToLower(prefixed ? text.substr(1) : text);
	if (word == "cancel")
	{
		auto onCancel = std::move(m_prompts[slot].onCancel);
		m_prompts[slot] = {};
		m_sayHidden[slot] = true;
		CS2A_ReplyToCommandT(slot, "Cancelled.\n");
		if (onCancel)
		{
			onCancel(slot);
		}
		return true;
	}
	if (prefixed)
	{
		return false;
	}

	// Cleared first, since the callback may prompt again.
	auto onText = std::move(m_prompts[slot].onText);
	m_prompts[slot] = {};
	m_sayHidden[slot] = true;
	onText(slot, text);
	return true;
}

bool CS2ACommandSystem::ProcessChatMessage(int slot, const char *message, bool teamOnly, bool &silent)
{
	std::string msg = mmu::StripSayQuotes(message);
	if (msg.empty())
	{
		return false;
	}

	mmu::ChatCommand cmd;
	if (!mmu::ParseChatCommand(msg, g_CS2AConfig.general.commandPrefix, g_CS2AConfig.general.silentCommandPrefix, cmd))
	{
		return false;
	}

	auto it = m_commands.find(cmd.name);
	if (it == m_commands.end() || (m_mapsYielded && it->first == "maps"))
	{
		return false;
	}

	// A password must never reach chat, nor a relay asking IsChatHidden. An rcon line can carry one too.
	const bool hidden = it->first == "adminpass" || it->first == "rcon" || it->first == "pm";
	silent = cmd.silent || hidden;
	if (hidden && mmu::ValidSlot(slot))
	{
		m_sayHidden[slot] = true;
	}
	ParseAndRun(it->first, it->second, slot, cmd.argLine, silent);
	return true;
}

namespace
{
	// !mute, !gag and !silence. `type` holds the COMM_MUTE/COMM_GAG bits to place.
	void RunBlockCommand(int slot, const mmu::Args &args, int type, const char *cmd, const char *verb, const char *defaultReason)
	{
		if (!args.Has("player"))
		{
			if (args.Empty() && MenuPickerAvailable(slot))
			{
				StartPunishFlow(slot, cmd, verb);
				return;
			}
			g_CS2ACommandSystem.ReplyUsage(slot, cmd);
			return;
		}

		// Replacing a block makes the caller its issuer, so it needs the standing to lift it.
		int target = CS2A_FindTarget(slot, args.Get("player")->c_str());
		if (target < 0 || !CheckImmunity(slot, target) || !CheckCanLift(slot, target, type))
		{
			return;
		}

		// A bot has no SteamID for the comms row.
		PlayerInfo *targetPlayer = g_CS2APlayerManager.Get(target);
		if (targetPlayer && targetPlayer->fakePlayer)
		{
			CS2A_ReplyToCommandT(slot, "This command cannot target bots.\n");
			return;
		}

		int time = 0;
		std::string reason;
		if (!ParseBlockArgs(slot, args, defaultReason, time, reason))
		{
			return;
		}

		CS2ADiscord::Subject discordTarget = CS2ADiscord::Capture(slot, target);
		int applied = g_CS2ACommManager.BlockPlayer(target, type, time, reason.c_str(), slot);
		if (time < 0)
		{
			if (const char *action = CommActionName(applied, "Session Silence", "Session Mute", "Session Gag"))
			{
				g_CS2ADiscord.NotifyOnPlayer(action, discordTarget, reason.c_str());
			}
			return;
		}
		if (const char *action = CommActionName(applied, "Silence", "Mute", "Gag"))
		{
			g_CS2ADiscord.NotifyOnPlayer(action, discordTarget, reason.c_str(), time);
		}
	}

	// !unmute, !ungag and !unsilence. `notBlocked` is a phrase taking the target's name.
	void RunUnblockCommand(int slot, const mmu::Args &args, int type, const char *cmd, const char *verb, const char *notBlocked)
	{
		if (args.Empty())
		{
			if (MenuPickerAvailable(slot))
			{
				StartTargetOnlyFlow(slot, cmd, verb, false, false, type);
				return;
			}
			g_CS2ACommandSystem.ReplyUsage(slot, cmd);
			return;
		}

		int target = CS2A_FindTarget(slot, args.Get("player")->c_str());
		if (target < 0 || !CheckImmunity(slot, target) || !CheckCanLift(slot, target, type))
		{
			return;
		}

		CS2ADiscord::Subject discordTarget = CS2ADiscord::Capture(slot, target);
		int lifted = g_CS2ACommManager.UnblockPlayer(target, type, slot);
		const char *action = CommActionName(lifted, "Unsilence", "Unmute", "Ungag");
		if (!action)
		{
			CS2A_ReplyToCommandT(slot, notBlocked, discordTarget.name.c_str());
			return;
		}
		g_CS2ADiscord.NotifyOnPlayer(action, discordTarget);
	}
} // namespace

void CS2ACommandSystem::RegisterBuiltinCommands()
{
	const mmu::ArgSpec kTargetKey {{{"player", "target"}}, "player"};
	const mmu::ArgSpec kBlockKeys {{{"player", "target"}, {"time"}, {"reason"}}, "player"};

	// !ban <target> time=<time> [reason=]
	RegisterCommand("ban", "basebans", ADMFLAG_BAN, {{{"player", "target"}, {"time"}, {"reason"}}, "player"},
					"Usage: !ban <target> time=<time> [reason=<text>] (time: minutes, or 1h/2d/1w/1m)\n",
					[](int slot, const mmu::Args &args, bool silent)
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
						if (!ParseDurationArg(slot, *args.Get("time"), time))
						{
							return;
						}
						std::string reason = args.GetOr("reason", "Banned");

						if (!g_CS2ADatabase.IsInitialized())
						{
							CS2A_ReplyToCommandT(slot, "Database not available.\n");
							return;
						}

						CS2ADiscord::Subject discordTarget = CS2ADiscord::Capture(slot, target);
						if (g_CS2ABanManager.BanPlayer(target, time, reason.c_str(), slot))
						{
							g_CS2ADiscord.NotifyOnPlayer("Ban", discordTarget, reason.c_str(), time);
						}
					});

	// !unban <steamid>
	RegisterCommand("unban", "basebans", ADMFLAG_UNBAN, {{{"steamid"}}, "steamid"}, "Usage: !unban <steamid> (STEAM_0:X:Y, SteamID64 or [U:1:X])\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (!g_CS2AConfig.general.unban)
						{
							CS2A_ReplyToCommandT(slot, "This command is disabled on this server. Use the web panel instead.\n");
							return;
						}

						// The unban query matches on the suffix, and a LIKE wildcard would match every row.
						std::string authid = args.Has("steamid") ? NormalizeAuthId(*args.Get("steamid")) : "";
						if (authid.empty())
						{
							g_CS2ACommandSystem.ReplyUsage(slot, "unban");
							return;
						}

						if (!g_CS2ABanManager.Unban(authid.c_str(), slot))
						{
							CS2A_ReplyToCommandT(slot, "Database not available.\n");
							return;
						}

						g_CS2ADiscord.NotifyOnText(slot, "Unban", authid.c_str());
					});

	// !addban <steamid> time=<time> [reason=] - offline ban by SteamID
	RegisterCommand(
		"addban", "basebans", ADMFLAG_BAN, {{{"steamid"}, {"time"}, {"reason"}}, "steamid"},
		"Usage: !addban <steamid> time=<time> [reason=<text>] (time: minutes, or 1h/2d/1w/1m)\n",
		[](int slot, const mmu::Args &args, bool silent)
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
			if (!ParseDurationArg(slot, *args.Get("time"), time))
			{
				return;
			}

			std::string reason = args.GetOr("reason", "Banned");

			// Online: the full ban path, kick and announcement included.
			int online = g_CS2APlayerManager.FindSlotBySteamID64(ParseSteamID64(authid));
			if (online >= 0)
			{
				g_CS2ACommandSystem.DispatchConsoleCommand(
					"ban",
					mmu::Args().Set("player", "$" + std::to_string(ParseSteamID64(authid))).Set("time", *args.Get("time")).Set("reason", reason),
					slot);
				return;
			}

			// An offline target still has an admin record to respect.
			AdminEntry target;
			if (g_CS2AAdminManager.LookupAdmin(authid.c_str(), target) && !CheckImmunityAgainst(slot, target.immunity))
			{
				return;
			}

			if (!g_CS2ABanManager.AddBan(authid.c_str(), time, reason.c_str(), slot))
			{
				CS2A_ReplyToCommandT(slot, "Could not add the ban.\n");
				return;
			}

			g_CS2ADiscord.NotifyOnText(slot, "AddBan", authid.c_str(), reason.c_str(), time);
		});

	// !mute <target> [time=] [reason=]
	RegisterCommand("mute", "basecomm", ADMFLAG_CHAT, kBlockKeys,
					"Usage: !mute <target> [time=<time>] [reason=<text>] (time: minutes, or 1h/2d/1w/1m)\n",
					[](int slot, const mmu::Args &args, bool silent) { RunBlockCommand(slot, args, COMM_MUTE, "mute", "Mute", "Muted"); });

	// !unmute <target>
	RegisterCommand("unmute", "basecomm", ADMFLAG_CHAT, kTargetKey, "Usage: !unmute <target>\n", [](int slot, const mmu::Args &args, bool silent)
					{ RunUnblockCommand(slot, args, COMM_MUTE, "unmute", "Unmute", "%s is not muted.\n"); });

	// !gag <target> [time=] [reason=]
	RegisterCommand("gag", "basecomm", ADMFLAG_CHAT, kBlockKeys,
					"Usage: !gag <target> [time=<time>] [reason=<text>] (time: minutes, or 1h/2d/1w/1m)\n",
					[](int slot, const mmu::Args &args, bool silent) { RunBlockCommand(slot, args, COMM_GAG, "gag", "Gag", "Gagged"); });

	// !ungag <target>
	RegisterCommand("ungag", "basecomm", ADMFLAG_CHAT, kTargetKey, "Usage: !ungag <target>\n", [](int slot, const mmu::Args &args, bool silent)
					{ RunUnblockCommand(slot, args, COMM_GAG, "ungag", "Ungag", "%s is not gagged.\n"); });

	// !silence <target> [time] [reason]
	RegisterCommand(
		"silence", "basecomm", ADMFLAG_CHAT, kBlockKeys, "Usage: !silence <target> [time=<time>] [reason=<text>] (time: minutes, or 1h/2d/1w/1m)\n",
		[](int slot, const mmu::Args &args, bool silent) { RunBlockCommand(slot, args, COMM_MUTE | COMM_GAG, "silence", "Silence", "Silenced"); });

	// !unsilence <target>
	RegisterCommand("unsilence", "basecomm", ADMFLAG_CHAT, kTargetKey, "Usage: !unsilence <target>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{ RunUnblockCommand(slot, args, COMM_MUTE | COMM_GAG, "unsilence", "Unsilence", "%s is not muted or gagged.\n"); });

	// !banip <ip> time=<time> [reason=]
	RegisterCommand("banip", "basebans", ADMFLAG_BAN, {{{"ip"}, {"time"}, {"reason"}}, "ip"},
					"Usage: !banip <ip> time=<time> [reason=<text>] (time: minutes, or 1h/2d/1w/1m)\n",
					[](int slot, const mmu::Args &args, bool silent)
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
						if (!ParseDurationArg(slot, *args.Get("time"), time))
						{
							return;
						}
						std::string reason = args.GetOr("reason", "Banned");

						// The reconnect ban check runs before admin rights are assigned, so an IP ban locks a higher-immunity admin out permanently.
						// One protected player on that address refuses the whole command.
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

						g_CS2ADiscord.NotifyOnText(slot, "BanIP", ip, reason.c_str(), time);
					});

	// !comms [target] - check comm status
	RegisterCommand("comms", "basecomm", ADMFLAG_CHAT, kTargetKey, "Usage: !comms [target]\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						int target = slot;
						if (const std::string *player = args.Get("player"))
						{
							target = CS2A_FindTarget(slot, player->c_str());
							if (target < 0)
							{
								return;
							}
						}

						g_CS2ACommManager.PrintCommsStatus(target, slot);
					});

	// !listbans <target>
	RegisterCommand("listbans", "basebans", ADMFLAG_BAN, kTargetKey, "Usage: !listbans <target|steamid>\n",
					[](int slot, const mmu::Args &args, bool silent)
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

						std::string authid;
						if (ResolveHistoryTarget(slot, *args.Get("player"), authid))
						{
							g_CS2ABanManager.ListBans(slot, authid.c_str());
						}
					});

	// !listcomms <target>
	RegisterCommand("listcomms", "basecomm", ADMFLAG_CHAT, kTargetKey, "Usage: !listcomms <target|steamid>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (args.Empty())
						{
							if (MenuPickerAvailable(slot))
							{
								StartTargetOnlyFlow(slot, "listcomms", "List Comms", false, false);
								return;
							}
							g_CS2ACommandSystem.ReplyUsage(slot, "listcomms");
							return;
						}

						std::string authid;
						if (ResolveHistoryTarget(slot, *args.Get("player"), authid))
						{
							g_CS2ACommManager.ListComms(slot, authid.c_str());
						}
					});

	// !report <target> reason=<reason>
	RegisterCommand("report", "cs2admin", ADMFLAG_NONE, {{{"player", "target"}, {"reason"}}, "player"}, "Usage: !report <target> reason=<text>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (slot < 0)
						{
							CS2A_ReplyToCommandT(slot, "This command cannot be used from console.\n");
							return;
						}

						if (args.Empty() && MenuPickerAvailable(slot))
						{
							StartPunishFlow(slot, "report", "Report", false);
							return;
						}

						if (!args.Has("player") || !args.Has("reason"))
						{
							g_CS2ACommandSystem.ReplyUsage(slot, "report");
							return;
						}

						PlayerInfo *reporter = g_CS2APlayerManager.Get(slot);
						if (!reporter || !reporter->connected)
						{
							return;
						}

						// Cooldown check
						double now = Plat_FloatTime();
						if (reporter->lastReportTime > 0.0 && (now - reporter->lastReportTime) < g_CS2AConfig.report.cooldown)
						{
							int remaining = (int)(g_CS2AConfig.report.cooldown - (now - reporter->lastReportTime));
							CS2A_ReplyToCommandT(slot, "You must wait %d seconds before reporting again.\n", remaining);
							return;
						}

						int target = CS2A_FindTarget(slot, args.Get("player")->c_str());
						if (target < 0)
						{
							return;
						}

						if (target == slot)
						{
							CS2A_ReplyToCommandT(slot, "You cannot report yourself.\n");
							return;
						}

						PlayerInfo *targetPlayer = g_CS2APlayerManager.Get(target);
						if (!targetPlayer || !targetPlayer->connected)
						{
							return;
						}

						if (targetPlayer->fakePlayer)
						{
							CS2A_ReplyToCommandT(slot, "This command cannot target bots.\n");
							return;
						}

						std::string reason = *args.Get("reason");

						// Menu presets are exempt, most are shorter.
						if (!IsReasonPreset(reason) && (int)reason.size() < g_CS2AConfig.report.minLength)
						{
							CS2A_ReplyToCommandT(slot, "Report reason must be at least %d characters.\n", g_CS2AConfig.report.minLength);
							return;
						}

						g_CS2AForwards.FireOnReportPlayer(slot, target, reason.c_str());

						reporter->lastReportTime = now;

						if (g_CS2ADatabase.IsConnected())
						{
							// SteamId/name are the suspect and subname/ip the submitter, the way the SourceBans panel writes them.
							// ModID is NOT NULL in both schemas, so leaving it out makes strict mode reject the row.
							std::string submitter = reporter->name + " (" + reporter->authid + ")";
							CS2A_TruncateUtf8(submitter, 128);

							std::string escTargetAuth = g_CS2ADatabase.Escape(targetPlayer->authid.c_str());
							std::string escTargetName = g_CS2ADatabase.Escape(targetPlayer->name.c_str());
							std::string escTargetIP = g_CS2ADatabase.Escape(targetPlayer->ip.c_str());
							std::string escSubmitter = g_CS2ADatabase.Escape(submitter.c_str());
							std::string escSubmitterIP = g_CS2ADatabase.Escape(reporter->ip.c_str());
							std::string escReason = g_CS2ADatabase.Escape(reason.c_str());

							long long now = (long long)std::time(nullptr);
							std::string query =
								str::Format("INSERT INTO %s_submissions (submitted, ModID, SteamId, name, email, reason, ip, subname, sip, server) "
											"VALUES (%lld, 0, '%s', '%s', '', '%s', '%s', '%s', '%s', %d)",
											g_CS2AConfig.database.prefix.c_str(), now, escTargetAuth.c_str(), escTargetName.c_str(),
											escReason.c_str(), escSubmitterIP.c_str(), escSubmitter.c_str(), escTargetIP.c_str(), CS2A_RowServerId());

							g_CS2ADatabase.Query(query.c_str(), [](ISQLQuery *) {});
						}

						CS2A_ChatToAdminsT("%s reported %s: %s\n", reporter->name.c_str(), targetPlayer->name.c_str(), reason.c_str());
						CS2A_ReplyToCommandT(slot, "Report submitted against %s.\n", targetPlayer->name.c_str());

						g_CS2ADiscord.NotifyReport(reporter->name.c_str(), targetPlayer->name.c_str(), reason.c_str(), reporter->steamid64,
												   targetPlayer->steamid64);

						CS2A_LogAction(slot, (std::string("Reported ") + targetPlayer->name + ": " + reason).c_str(), "Player Report");
					});

	// !kick <target> [reason=]
	RegisterCommand("kick", "basecommands", ADMFLAG_KICK, {{{"player", "target"}, {"reason"}}, "player"}, "Usage: !kick <target> [reason=<text>]\n",
					[](int slot, const mmu::Args &args, bool silent)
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

						std::string reason = args.GetOr("reason", "Kicked by admin");
						CS2ADiscord::Subject discordTarget = CS2ADiscord::Capture(slot, target);
						if (g_CS2ABanManager.KickPlayer(target, slot, reason.c_str()))
						{
							g_CS2ADiscord.NotifyOnPlayer("Kick", discordTarget, reason.c_str());
						}
					});

	// !slay <target>
	RegisterCommand("slay", "playercommands", ADMFLAG_SLAY, kTargetKey, "Usage: !slay <target>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (args.Empty())
						{
							if (MenuPickerAvailable(slot))
							{
								StartTargetOnlyFlow(slot, "slay", "Slay", true, false);
								return;
							}
							g_CS2ACommandSystem.ReplyUsage(slot, "slay");
							return;
						}

						std::string adminName = g_CS2APlayerManager.GetAdminName(slot);
						TargetResult targets;
						int slayed = ForEachTarget(slot, *args.Get("player"), targets,
												   [slot](int targetSlot)
												   {
													   if (!AlivePawn(targetSlot) || g_CS2AForwards.FireOnSlayPlayer(targetSlot, slot))
													   {
														   return false;
													   }
													   ConCommandRef killCmd("kill");
													   if (killCmd.IsValidRef())
													   {
														   CCommand killArgs;
														   CCommandContext killCtx(CT_NO_TARGET, CPlayerSlot(targetSlot));
														   g_pICvar->DispatchConCommand(killCmd, killCtx, killArgs);
													   }
													   return true;
												   });

						if (slayed > 0)
						{
							if (targets.isMultiTarget)
							{
								CS2A_ChatToAllT("%s slayed %d players.\n", adminName.c_str(), slayed);
								CS2A_LogAction(slot, (std::string("Slayed ") + std::to_string(slayed) + " players").c_str());
								g_CS2ADiscord.NotifyOnText(slot, "Slay", (std::to_string(slayed) + " players").c_str());
							}
							else
							{
								std::string targetName = PlayerName(targets.slots[0]);
								CS2A_ChatToAllT("%s slayed %s.\n", adminName.c_str(), targetName.c_str());
								CS2A_LogAction(slot, (std::string("Slayed ") + targetName).c_str());
								g_CS2ADiscord.NotifyOnText(slot, "Slay", targetName.c_str());
							}
						}
						else if (slayed == 0)
						{
							CS2A_ReplyToCommandT(slot, "No valid alive targets found.\n");
						}
					});

	// !admin - Admin menu
	RegisterCommand("admin", "adminmenu", ADMFLAG_GENERIC, {}, "",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (!MenuPickerAvailable(slot))
						{
							CS2A_ReplyToCommandT(slot, "The admin menu needs the mm-cs2menus plugin.\n");
							return;
						}
						StartAdminMenu(slot);
					});

	// !reloadadmins - Rebuild the admin cache
	RegisterCommand("reloadadmins", "basecommands", ADMFLAG_BAN, {}, "",
					[](int slot, const mmu::Args &args, bool silent)
					{
						g_CS2AAdminManager.ReloadAdmins();
						CS2A_ReplyToCommandT(slot, "Admin cache has been refreshed.\n");
						CS2A_LogAction(slot, "Reloaded admins");
					});

	// !execcfg [file] - Execute a config under cfg/
	RegisterCommand("execcfg", "basecommands", ADMFLAG_CONFIG, {{{"file"}}, "file"}, "Usage: !execcfg <file>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (args.Empty())
						{
							if (MenuPickerAvailable(slot))
							{
								StartExecCfgFlow(slot);
								return;
							}
							g_CS2ACommandSystem.ReplyUsage(slot, "execcfg");
							return;
						}
						// Only a plain relative path, it goes on a server command line.
						const std::string &file = *args.Get("file");
						bool valid = !file.empty() && file.find("..") == std::string::npos && file[0] != '/' && file[0] != '\\';
						for (char c : file)
						{
							valid = valid && (std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '-' || c == '.' || c == '/');
						}
						if (!valid)
						{
							CS2A_ReplyToCommandT(slot, "Invalid config file '%s'.\n", file.c_str());
							return;
						}
						// exec only reports to the server console.
						if (!std::ifstream(std::string(g_SMAPI->GetBaseDir()) + "/cfg/" + file).good())
						{
							CS2A_ReplyToCommandT(slot, "Config not found: %s\n", file.c_str());
							return;
						}
						g_pEngine->ServerCommand(("exec " + file + "\n").c_str());
						CS2A_ReplyToCommandT(slot, "Executed config %s.\n", file.c_str());
						CS2A_LogAction(slot, ("Executed config " + file).c_str());
						g_CS2ADiscord.NotifyOnText(slot, "Exec Config", file.c_str());
					});

	// !who [target] - List online admins, or one player's admin info
	RegisterCommand("who", "basecommands", ADMFLAG_GENERIC, kTargetKey, "Usage: !who [target]\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (const std::string *player = args.Get("player"))
						{
							int target = CS2A_FindTarget(slot, player->c_str());
							PlayerInfo *p = target >= 0 ? g_CS2APlayerManager.Get(target) : nullptr;
							if (!p)
							{
								return;
							}
							const AdminEntry *admin = g_CS2AAdminManager.GetPlayerAdmin(target);
							if (!admin)
							{
								CS2A_ReplyToCommandT(slot, "%s is not an admin.\n", p->name.c_str());
								return;
							}
							ReplyAdminLine(slot, *p, *admin);
							return;
						}

						CGlobalVars *globals = mmu::GetGameGlobals();
						int maxClients = globals ? globals->maxClients : MAXPLAYERS;

						CS2A_ReplyToCommandT(slot, "Online Admins:\n");
						int count = 0;

						for (int i = 0; i < maxClients; i++)
						{
							PlayerInfo *p = g_CS2APlayerManager.Get(i);
							if (!p || !p->connected || p->fakePlayer)
							{
								continue;
							}

							const AdminEntry *admin = g_CS2AAdminManager.GetPlayerAdmin(i);
							if (!admin)
							{
								continue;
							}

							ReplyAdminLine(slot, *p, *admin);
							count++;
						}

						if (count == 0)
						{
							CS2A_ReplyToCommandT(slot, "  No admins currently online.\n");
						}
						else
						{
							CS2A_ReplyToCommandT(slot, "%d admin(s) online\n", count);
						}
					});

	// !tag [id] - Pick which of your tags is displayed, or open a picker
	RegisterCommand("tag", "cs2admin", ADMFLAG_NONE, {{{"tag"}}, "tag"}, "Usage: !tag [name|none]\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (slot < 0)
						{
							CS2A_ReplyToCommandT(slot, "This command cannot be used from the server console.\n");
							return;
						}

						// Nothing to pick when neither surface can show a tag.
						// Config asking for them isn't enough, another plugin may own both.
						if (!CS2A_ChatTagsActive() && !CS2A_BoardTagsActive())
						{
							const char *chatOwner = g_CS2AForeignPlugins.ChatOwner();
							const char *boardOwner = g_CS2AForeignPlugins.ClanTagOwner();
							const char *blocker = chatOwner ? chatOwner : boardOwner;

							if (blocker && (g_CS2AConfig.tags.chatTags || g_CS2AConfig.tags.leaderboardTags))
							{
								CS2A_ReplyToCommandT(slot, "Tags are unavailable while %s is loaded.\n", blocker);
							}
							else
							{
								CS2A_ReplyToCommandT(slot, "Tags are disabled on this server.\n");
							}
							return;
						}

						std::vector<const TagDef *> eligible = g_CS2ATagManager.EligibleFor(slot);
						if (eligible.empty())
						{
							CS2A_ReplyToCommandT(slot, "You do not have any tags.\n");
							return;
						}

						// Text form: !tag <id>, or !tag none to show nothing.
						if (const std::string *tag = args.Get("tag"))
						{
							const std::string &want = *tag;
							if (want == "none" || want == "off")
							{
								g_CS2ATagManager.SelectTag(slot, "");
								CS2A_ReplyToCommandT(slot, "Your tag is now hidden.\n");
								return;
							}

							if (!g_CS2ATagManager.SelectTag(slot, want.c_str()))
							{
								CS2A_ReplyToCommandT(slot, "You do not have a tag called \"%s\".\n", want.c_str());
								return;
							}
							CS2A_ReplyToCommandT(slot, "Your tag is now \"%s\".\n", want.c_str());
							return;
						}

						if (!g_AdminMenus.Available())
						{
							CS2A_ReplyToCommandT(slot, "Your tags:\n");
							for (const TagDef *tag : eligible)
							{
								CS2A_ReplyToCommandT(slot, "  %s\n", tag->id.c_str());
							}
							CS2A_ReplyToCommandT(slot, "Use %stag <name>, or %stag none to hide it.\n", CommandPrefix().c_str(),
												 CommandPrefix().c_str());
							return;
						}

						const TagDef *shown = g_CS2ATagManager.Resolve(slot);
						std::vector<AdminMenuItem> items;
						for (const TagDef *tag : eligible)
						{
							AdminMenuItem item;
							item.text = tag->id;
							item.info = tag->id;
							item.subtext = tag == shown ? CS2A_Translate(slot, "current") : "";
							items.push_back(item);
						}
						// Empty info is what SelectTag reads as "show nothing".
						AdminMenuItem none;
						none.text = CS2A_Translate(slot, "No tag");
						none.info = "";
						none.subtext = shown ? "" : CS2A_Translate(slot, "current");
						items.push_back(none);

						g_AdminMenus.ShowMenu(slot, CS2A_Translate(slot, "Choose your tag").c_str(), items,
											  [](int s, int, const std::string &info)
											  {
												  if (!g_CS2ATagManager.SelectTag(s, info.c_str()))
												  {
													  CS2A_ReplyToCommandT(s, "That tag is no longer available to you.\n");
													  return;
												  }
												  if (info.empty())
												  {
													  CS2A_ReplyToCommandT(s, "Your tag is now hidden.\n");
												  }
												  else
												  {
													  CS2A_ReplyToCommandT(s, "Your tag is now \"%s\".\n", info.c_str());
												  }
											  });
					});

	// !listdc - Show recently disconnected players
	RegisterCommand("listdc", "basecommands", ADMFLAG_BAN, {}, "",
					[](int slot, const mmu::Args &args, bool silent)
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

	// !adminpass <password> - Unlock admin rights held behind a password
	RegisterCommand("adminpass", "cs2admin", ADMFLAG_NONE, {{{"password"}}, "password"}, "Usage: !adminpass <password>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (!g_CS2APlayerManager.Get(slot))
						{
							g_CS2ACommandSystem.ReplyUsage(slot, "adminpass");
							return;
						}

						if (const std::string *password = args.Get("password"))
						{
							SubmitAdminPassword(slot, *password);
							return;
						}

						// The prompt is hidden from a relay whose say hook runs before ours, a password typed after the command is not.
						CS2A_ReplyToCommandT(slot, "Type your admin password in chat, or cancel to stop.\n");
						g_CS2ACommandSystem.PromptText(slot, &SubmitAdminPassword);
					});

	// !adminhelp [page] - List all available commands
	RegisterCommand("adminhelp", "cs2admin", ADMFLAG_NONE, {{{"page"}}, "page"}, "Usage: !adminhelp [page]\n",
					[this](int slot, const mmu::Args &args, bool silent)
					{
						int page = std::atoi(args.GetOr("page", "1").c_str());

						std::vector<std::string> cmds;
						cmds.reserve(m_commands.size());
						for (const auto &pair : m_commands)
						{
							if (CanUse(slot, pair.first, pair.second))
							{
								cmds.push_back(pair.first);
							}
						}

						std::sort(cmds.begin(), cmds.end());

						int startIdx = 0;
						int endIdx = 0;
						int totalPages = PageRange(page, static_cast<int>(cmds.size()), startIdx, endIdx);

						CS2A_ReplyToCommandT(slot, "Commands (page %d/%d):\n", page, totalPages);
						for (int i = startIdx; i < endIdx; i++)
						{
							CS2A_ReplyToCommandT(slot, "  %s%s\n", CommandPrefix().c_str(), cmds[i].c_str());
						}
						if (page < totalPages)
						{
							CS2A_ReplyToCommandT(slot, "Use %sadminhelp %d for next page.\n", CommandPrefix().c_str(), page + 1);
						}
					});

	// !find <text> - Search commands by name
	RegisterCommand("find", "cs2admin", ADMFLAG_NONE, {{{"text"}}, "text"}, "Usage: !find <text>\n",
					[this](int slot, const mmu::Args &args, bool silent)
					{
						if (args.Empty())
						{
							g_CS2ACommandSystem.ReplyUsage(slot, "find");
							return;
						}

						const std::string &text = *args.Get("text");
						std::string search = str::ToLower(text);

						std::vector<std::string> matches;
						for (const auto &pair : m_commands)
						{
							if (pair.first.find(search) != std::string::npos && CanUse(slot, pair.first, pair.second))
							{
								matches.push_back(pair.first);
							}
						}

						if (matches.empty())
						{
							CS2A_ReplyToCommandT(slot, "No commands found matching '%s'.\n", text.c_str());
							return;
						}

						std::sort(matches.begin(), matches.end());
						CS2A_ReplyToCommandT(slot, "Commands matching '%s':\n", text.c_str());
						for (const auto &cmd : matches)
						{
							CS2A_ReplyToCommandT(slot, "  %s%s\n", CommandPrefix().c_str(), cmd.c_str());
						}
					});

	// !rcon <command> - Execute a server console command
	RegisterCommand("rcon", "basecommands", ADMFLAG_RCON, {{{"command"}}, "command", true}, "Usage: !rcon <command>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (args.Empty())
						{
							g_CS2ACommandSystem.ReplyUsage(slot, "rcon");
							return;
						}

						std::string cmd = *args.Get("command");

						// Strip newlines to prevent command injection after the terminator
						cmd.erase(std::remove(cmd.begin(), cmd.end(), '\n'), cmd.end());
						cmd.erase(std::remove(cmd.begin(), cmd.end(), '\r'), cmd.end());

						if (cmd.empty())
						{
							g_CS2ACommandSystem.ReplyUsage(slot, "rcon");
							return;
						}

						std::string logged;
						std::string output;
						CS2A_RunRcon(slot, cmd, logged, output);
						CS2A_LogAction(slot, (std::string("RCON: ") + logged).c_str());
						g_CS2ADiscord.NotifyOnText(slot, "RCON", logged.c_str(), nullptr, -1, output.empty() ? nullptr : output.c_str());
					});

	// !pm <target> message=<message> - Private message a player
	RegisterCommand("pm", "basechat", ADMFLAG_CHAT, {{{"player", "target"}, {"message"}}, "player"}, "Usage: !pm <target> message=<text>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (!args.Has("player") || !args.Has("message"))
						{
							g_CS2ACommandSystem.ReplyUsage(slot, "pm");
							return;
						}

						int target = CS2A_FindTarget(slot, args.Get("player")->c_str());
						if (target < 0)
						{
							return;
						}

						const std::string &message = *args.Get("message");

						std::string adminName = g_CS2APlayerManager.GetAdminName(slot);
						PlayerInfo *targetPlayer = g_CS2APlayerManager.Get(target);
						std::string targetName = targetPlayer ? targetPlayer->name : "Unknown";

						CS2A_PrintToChatT(target, "[PM from %s] %s\n", adminName.c_str(), message.c_str());

						if (slot >= 0)
						{
							CS2A_PrintToChatT(slot, "[PM to %s] %s\n", targetName.c_str(), message.c_str());
						}

						CGlobalVars *globals = mmu::GetGameGlobals();
						int maxClients = globals ? globals->maxClients : MAXPLAYERS;
						for (int i = 0; i < maxClients; i++)
						{
							if (i == slot || i == target)
							{
								continue;
							}

							if (g_CS2AAdminManager.PlayerHasFlag(i, ADMFLAG_GENERIC))
							{
								CS2A_PrintToChatT(i, "[PM %s -> %s] %s\n", adminName.c_str(), targetName.c_str(), message.c_str());
							}
						}

						CS2A_LogAction(slot, (std::string("PM to ") + targetName + ": " + message).c_str());
					});

	// !map <mapname|workshopid|url> - Change the current map
	RegisterCommand("map", "basecommands", ADMFLAG_CHANGEMAP, {{{"map"}}, "map"}, "Usage: !map <mapname|workshopid|url>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (args.Empty())
						{
							if (MenuPickerAvailable(slot))
							{
								StartMapFlow(slot);
								return;
							}
							g_CS2ACommandSystem.ReplyUsage(slot, "map");
							return;
						}

						// A pasted workshop link is cut down to the addon id in its id= parameter.
						std::string map = *args.Get("map");
						if (const size_t idParam = map.find("id="); idParam != std::string::npos)
						{
							const size_t digits = idParam + 3;
							map = map.substr(digits, map.find_first_not_of("0123456789", digits) - digits);
						}

						std::string error;
						MapEntry target;
						std::vector<MapEntry> matches;
						if (!g_CS2AMapManager.ResolveMap(slot, map, target, error, &matches))
						{
							if (MenuPickerAvailable(slot) && matches.size() > 1)
							{
								ShowMapMatches(slot, std::move(matches));
								return;
							}
							CS2A_ReplyToCommandT(slot, "%s\n", error.c_str());
							return;
						}

						if (g_CS2AForwards.FireOnMapChange(target.mapName.empty() ? target.workshopId.c_str() : target.mapName.c_str(), slot))
						{
							return;
						}

						if (!g_CS2AMapManager.ChangeMap(slot, target, error))
						{
							CS2A_ReplyToCommandT(slot, "%s\n", error.c_str());
							return;
						}
						map = target.Label().empty() ? target.workshopId : target.Label();
						std::string adminName = g_CS2APlayerManager.GetAdminName(slot);

						// A workshop map still to be looked up and downloaded announces itself, and can still be turned down.
						const bool pending = g_CS2AMapManager.IsChangePending();
						if (!pending)
						{
							// A pending one cancels the vote from CS2AMapManager::Tick, once Steam confirms the map.
							g_CS2AMapManager.CancelRtvVote();
							CS2A_ChatToAllT("%s changed map to %s.\n", adminName.c_str(), map.c_str());
						}
						CS2A_LogAction(slot, (std::string(pending ? "Requested map change to " : "Changed map to ") + map).c_str());
						g_CS2ADiscord.NotifyOnText(slot, pending ? "Map Change Requested" : "Map Change", map.c_str());
					});

	// !maps [page] - List available maps from maplist
	RegisterCommand("maps", "basecommands", ADMFLAG_CHANGEMAP, {{{"page"}}, "page"}, "Usage: !maps [page]\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						// No page given: open the interactive map picker if menus are available,
						// otherwise fall back to the paged text listing below.
						if (args.Empty() && MenuPickerAvailable(slot))
						{
							StartMapFlow(slot);
							return;
						}

						const std::vector<MapEntry> maps = g_CS2AMapManager.GetSortedMaps();
						if (maps.empty())
						{
							CS2A_ReplyToCommandT(slot, g_CS2AMapManager.NoMapsPhrase());
							return;
						}

						int page = std::atoi(args.GetOr("page", "1").c_str());

						int startIdx = 0;
						int endIdx = 0;
						int totalPages = PageRange(page, static_cast<int>(maps.size()), startIdx, endIdx);

						CS2A_ReplyToCommandT(slot, "Maps (page %d/%d):\n", page, totalPages);
						for (int i = startIdx; i < endIdx; i++)
						{
							if (maps[i].isWorkshop)
							{
								CS2A_ReplyToCommandT(slot, "  %s [ws:%s]\n", maps[i].Label().c_str(), maps[i].workshopId.c_str());
							}
							else
							{
								CS2A_ReplyToCommandT(slot, "  %s\n", maps[i].Label().c_str());
							}
						}
						if (page < totalPages)
						{
							CS2A_ReplyToCommandT(slot, "Use %smaps %d for next page.\n", CommandPrefix().c_str(), page + 1);
						}
					});

	// !entfire <entity> input=<input> [value=] - Fire an input on an entity
	RegisterCommand("entfire", "cs2admin", ADMFLAG_CHEATS, {{{"entity"}, {"input"}, {"value"}}, "entity"},
					"Usage: !entfire <entity> input=<input> [value=<value>]\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (!args.Has("entity") || !args.Has("input"))
						{
							g_CS2ACommandSystem.ReplyUsage(slot, "entfire");
							return;
						}
						const std::string &entity = *args.Get("entity");
						const std::string &input = *args.Get("input");
						const std::string value = args.GetOr("value", "");

						// Build the ent_fire command with sanitized args
						std::string cmd = "ent_fire " + SanitizeForServerCommand(entity) + " " + SanitizeForServerCommand(input);
						if (!value.empty())
						{
							cmd += " " + SanitizeForServerCommand(value);
						}
						g_pEngine->ServerCommand((cmd + "\n").c_str());

						CS2A_ReplyToCommandT(slot, "Fired: %s %s%s\n", entity.c_str(), input.c_str(), value.empty() ? "" : (" " + value).c_str());
						CS2A_LogAction(slot, (std::string("EntFire: ") + cmd).c_str());
						g_CS2ADiscord.NotifyOnText(slot, "EntFire", cmd.c_str());
					});

	// !give <target> weapon=<weapon> - Give a weapon to a player
	RegisterCommand("give", "funcommands", ADMFLAG_CHEATS, {{{"player", "target"}, {"weapon"}}, "player"}, "Usage: !give <target> weapon=<weapon>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (args.Empty() && MenuPickerAvailable(slot))
						{
							StartGiveFlow(slot);
							return;
						}

						if (!args.Has("player") || !args.Has("weapon"))
						{
							g_CS2ACommandSystem.ReplyUsage(slot, "give");
							return;
						}

						// Normalize weapon name: prepend weapon_ if not present
						std::string weapon = str::ToLower(*args.Get("weapon"));
						if (weapon.find("weapon_") != 0 && weapon.find("item_") != 0)
						{
							weapon = "weapon_" + weapon;
						}

						// Only classnames from the picker table, so a typo or a non-item entity never reaches GiveNamedItem.
						bool known = false;
						for (int i = 0; i < kWeaponCount && !known; i++)
						{
							known = weapon == kWeapons[i].classname;
						}
						if (!known)
						{
							CS2A_ReplyToCommandT(slot, "Unknown weapon '%s'.\n", args.Get("weapon")->c_str());
							return;
						}

						std::string adminName = g_CS2APlayerManager.GetAdminName(slot);
						TargetResult targets;
						int given = ForEachTarget(slot, *args.Get("player"), targets,
												  [&weapon](int targetSlot)
												  {
													  CCSPlayerPawn *pawn = AlivePawn(targetSlot);
													  CCSPlayer_ItemServices *itemServices = pawn ? pawn->m_pItemServices() : nullptr;
													  if (!itemServices)
													  {
														  return false;
													  }

													  // A weapon given into a taken slot drops to the floor, so drop the held one first like buying
													  // does.
													  const int gearSlot = WeaponGearSlot(weapon.c_str());
													  CPlayer_WeaponServices *weaponServices = pawn->m_pWeaponServices();
													  if (gearSlot >= 0 && weaponServices && g_pEntitySystem)
													  {
														  const CNetworkUtlVectorBase<CEntityHandle> &held = weaponServices->m_hMyWeapons();
														  for (int i = 0; i < held.Count(); i++)
														  {
															  CEntityInstance *heldWeapon = g_pEntitySystem->GetEntityInstance(held[i]);
															  if (heldWeapon && WeaponGearSlot(heldWeapon->GetClassname()) == gearSlot)
															  {
																  // Changes m_hMyWeapons, so stop here.
																  weaponServices->DropWeapon(heldWeapon);
																  break;
															  }
														  }
													  }

													  itemServices->GiveNamedItem(weapon.c_str());
													  return true;
												  });

						if (given < 0)
						{
							return;
						}
						if (given > 0)
						{
							if (targets.isMultiTarget)
							{
								CS2A_ChatToAllT("%s gave %s to %d players.\n", adminName.c_str(), weapon.c_str(), given);
								CS2A_LogAction(slot, (std::string("Gave ") + weapon + " to " + std::to_string(given) + " players").c_str());
								g_CS2ADiscord.NotifyOnText(slot, "Give", (std::to_string(given) + " players").c_str(), weapon.c_str());
							}
							else
							{
								std::string targetName = PlayerName(targets.slots[0]);
								CS2A_ChatToAllT("%s gave %s to %s.\n", adminName.c_str(), weapon.c_str(), targetName.c_str());
								CS2A_LogAction(slot, (std::string("Gave ") + weapon + " to " + targetName).c_str());
								g_CS2ADiscord.NotifyOnText(slot, "Give", targetName.c_str(), weapon.c_str());
							}
						}
						else
						{
							CS2A_ReplyToCommandT(slot, "No valid alive targets found.\n");
						}
					});

	// !strip <target> - Strip all weapons from a player
	RegisterCommand("strip", "funcommands", ADMFLAG_CHEATS, kTargetKey, "Usage: !strip <target>\n",
					[](int slot, const mmu::Args &args, bool silent)
					{
						if (args.Empty())
						{
							if (MenuPickerAvailable(slot))
							{
								StartTargetOnlyFlow(slot, "strip", "Strip", true, false);
								return;
							}
							g_CS2ACommandSystem.ReplyUsage(slot, "strip");
							return;
						}

						std::string adminName = g_CS2APlayerManager.GetAdminName(slot);
						TargetResult targets;
						int stripped = ForEachTarget(slot, *args.Get("player"), targets,
													 [](int targetSlot)
													 {
														 CCSPlayerPawn *pawn = AlivePawn(targetSlot);
														 CCSPlayer_ItemServices *itemServices = pawn ? pawn->m_pItemServices() : nullptr;
														 if (!itemServices)
														 {
															 return false;
														 }
														 itemServices->StripPlayerWeapons(true);
														 return true;
													 });

						if (stripped < 0)
						{
							return;
						}
						if (stripped > 0)
						{
							if (targets.isMultiTarget)
							{
								CS2A_ChatToAllT("%s stripped weapons from %d players.\n", adminName.c_str(), stripped);
								CS2A_LogAction(slot, (std::string("Stripped weapons from ") + std::to_string(stripped) + " players").c_str());
								g_CS2ADiscord.NotifyOnText(slot, "Strip", (std::to_string(stripped) + " players").c_str());
							}
							else
							{
								std::string targetName = PlayerName(targets.slots[0]);
								CS2A_ChatToAllT("%s stripped weapons from %s.\n", adminName.c_str(), targetName.c_str());
								CS2A_LogAction(slot, (std::string("Stripped weapons from ") + targetName).c_str());
								g_CS2ADiscord.NotifyOnText(slot, "Strip", targetName.c_str());
							}
						}
						else
						{
							CS2A_ReplyToCommandT(slot, "No valid alive targets found.\n");
						}
					});
}

// Single static callback for all dynamically registered mm_ console commands.
// Extracts command name, strips "mm_" prefix, and dispatches to the chat command handler.
static void ConsoleCommandCallback(const CCommandContext &context, const CCommand &args)
{
	if (args.ArgC() < 1)
	{
		return;
	}

	const char *fullName = args[0]; // e.g. "mm_who"
	const char *cmdName = fullName;

	// Strip "mm_" prefix
	if (strncmp(cmdName, "mm_", 3) == 0)
	{
		cmdName += 3;
	}

	// Not args[i], the engine tokenizer would cut a SteamID apart at its colons.
	// Use the player slot from the command context (-1 for server console)
	g_CS2ACommandSystem.DispatchConsoleLine(cmdName, args.ArgS(), context.GetPlayerSlot().Get());
}

void CS2ACommandSystem::DispatchConsoleCommand(const char *cmdName, const mmu::Args &args, int slot)
{
	auto it = m_commands.find(str::ToLower(cmdName));
	if (it == m_commands.end())
	{
		MMU_LOG_INFO("Unknown command: %s\n", cmdName);
		return;
	}
	Run(it->first, it->second, slot, args, false);
}

void CS2ACommandSystem::DispatchConsoleLine(const char *cmdName, const std::string &line, int slot)
{
	auto it = m_commands.find(str::ToLower(cmdName));
	if (it == m_commands.end())
	{
		MMU_LOG_INFO("Unknown command: %s\n", cmdName);
		return;
	}
	ParseAndRun(it->first, it->second, slot, line, false);
}

void CS2ACommandSystem::RegisterConsoleCommands()
{
	for (auto &kv : m_commands)
	{
		ConsoleCmd entry;
		entry.name = "mm_" + kv.first;
		entry.desc = "CS2Admin: " + kv.first;
		m_consoleCommands.push_back(std::move(entry));
	}

	for (auto &entry : m_consoleCommands)
	{
		if (m_mapsYielded && entry.name == "mm_maps")
		{
			continue;
		}
		entry.cmd = new ConCommand(entry.name.c_str(), ConsoleCommandCallback, entry.desc.c_str(), FCVAR_CLIENT_CAN_EXECUTE);
	}
}

// Created after META_CONVAR_REGISTER, so Metamod tracks the pointer and walks it again at plugin unload.
static void DeleteConsoleCommand(ConCommand *&cmd)
{
	if (cmd)
	{
		g_SMAPI->UnregisterConCommand(g_PLAPI, cmd);
		delete cmd;
		cmd = nullptr;
	}
}

void CS2ACommandSystem::YieldMapsCommand(bool yield)
{
	m_mapsYielded = yield;
	for (auto &entry : m_consoleCommands)
	{
		if (entry.name != "mm_maps")
		{
			continue;
		}
		if (yield)
		{
			DeleteConsoleCommand(entry.cmd);
		}
		else if (!entry.cmd)
		{
			entry.cmd = new ConCommand(entry.name.c_str(), ConsoleCommandCallback, entry.desc.c_str(), FCVAR_CLIENT_CAN_EXECUTE);
		}
	}
}

void CS2ACommandSystem::Shutdown()
{
	for (auto &entry : m_consoleCommands)
	{
		DeleteConsoleCommand(entry.cmd);
	}
	m_consoleCommands.clear();
	m_commands.clear();
}
