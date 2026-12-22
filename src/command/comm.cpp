#include "util.h"
#include "history.h"

#include "utils/str.h"
#include "src/comm/manager.h"
#include "src/config/config.h"
#include "src/lang/translations.h"
#include "src/menu/admin.h"
#include "src/player/manager.h"
#include "src/utils/duration.h"
#include "src/chat/print.h"

using namespace cmdutil;
using namespace menuflow;

// A block command's time= and reason=. No time uses DefaultMinutes, "session" a session block.
// minutes is 0 for permanent, -1 for session. False after replying.
static bool ParseBlockArgs(int slot, const mmu::Args &args, int &minutes, std::string &reason)
{
	if (const std::string *time = args.Get("time"))
	{
		if (str::ToLower(*time) == "session")
		{
			minutes = -1;
		}
		else if (!ParseDurationArg(slot, *time, minutes))
		{
			return false;
		}
	}
	else
	{
		int defaultTime = g_CS2AConfig.comms.defaultMinutes;
		minutes = defaultTime < 0 ? -1 : (defaultTime == 0 ? 30 : defaultTime);
		if (minutes >= 0 && !g_CS2ACommManager.IsAllowedLength(slot, minutes))
		{
			minutes = g_CS2AConfig.comms.maxMinutes;
		}
	}

	if (minutes >= 0 && !g_CS2ACommManager.IsAllowedLength(slot, minutes))
	{
		CS2A_ReplyToCommandT(slot, "You cannot issue blocks longer than %s.\n", CS2A_FormatDuration(slot, g_CS2AConfig.comms.maxMinutes).c_str());
		return false;
	}

	reason = args.GetOr("reason", "");
	return true;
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

static void PrintCommsStatus(int targetSlot, int callerSlot)
{
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!target)
	{
		CS2A_ReplyToCommandT(callerSlot, "Invalid target.\n");
		return;
	}

	CS2A_ReplyToCommandT(callerSlot, "Comm status for \"%s\" (%s):\n", target->name.c_str(), target->authid.c_str());

	struct StatusPhrases
	{
		const char *session;
		const char *timed;
		const char *permanent;
		const char *none;
	};

	static const StatusPhrases kStatus[] = {
		{"  Muted: Session only. Reason: %s\n", "  Muted: %s remaining. Reason: %s\n", "  Muted: Permanent. Reason: %s\n", "  Muted: No\n"},
		{"  Gagged: Session only. Reason: %s\n", "  Gagged: %s remaining. Reason: %s\n", "  Gagged: Permanent. Reason: %s\n", "  Gagged: No\n"},
	};

	for (int type : {COMM_MUTE, COMM_GAG})
	{
		const CommBlock &block = type == COMM_MUTE ? target->mute : target->gag;
		const StatusPhrases &phrases = kStatus[type - 1];
		if (!block.active)
		{
			CS2A_ReplyToCommandT(callerSlot, phrases.none);
		}
		else if (block.expires > 0.0)
		{
			CS2A_ReplyToCommandT(callerSlot, phrases.timed, CS2A_FormatRemaining(callerSlot, block.expires - Plat_FloatTime()).c_str(),
								 CS2A_TranslateReason(callerSlot, block.reason).c_str());
		}
		else
		{
			CS2A_ReplyToCommandT(callerSlot, block.session ? phrases.session : phrases.permanent,
								 CS2A_TranslateReason(callerSlot, block.reason).c_str());
		}
	}
}

namespace
{
	// !mute, !gag and !silence. `type` holds the COMM_MUTE/COMM_GAG bits to place.
	void RunBlockCommand(int slot, const mmu::Args &args, int type, const char *cmd, const char *verb)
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

		int target = CS2A_FindTarget(slot, args.Get("player")->c_str());
		if (target < 0 || !CheckImmunity(slot, target))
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

		if (!(type & ~g_CS2ACommManager.ActiveBlocks(target)))
		{
			CS2A_ReplyToCommandT(slot,
								 type == COMM_MUTE  ? "%s is already muted.\n"
								 : type == COMM_GAG ? "%s is already gagged.\n"
													: "%s is already muted and gagged.\n",
								 PlayerName(target).c_str());
			return;
		}

		int time = 0;
		std::string reason;
		if (!ParseBlockArgs(slot, args, time, reason))
		{
			return;
		}

		if (!g_CS2ACommManager.BlockPlayer(target, type, time, reason.c_str(), slot))
		{
			CS2A_ReplyToCommandT(slot, "Could not add the block.\n");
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

		if (!g_CS2ACommManager.UnblockPlayer(target, type, slot))
		{
			CS2A_ReplyToCommandT(slot, notBlocked, PlayerName(target).c_str());
		}
	}
} // namespace

void RegisterCommCommands(CS2ACommandSystem &commands)
{
	// !mute <target> [time=] [reason=]
	commands.RegisterCommand("mute", "basecomm", CS2ADMIN_FLAG_CHAT, kBlockKeys,
							 "Usage: !mute <target> [time=<time>] [reason=<text>] (time: minutes, 1h/2d/1w/1mo or session)\n",
							 [](int slot, const mmu::Args &args) { RunBlockCommand(slot, args, COMM_MUTE, "mute", "Mute"); });

	// !unmute <target>
	commands.RegisterCommand("unmute", "basecomm", CS2ADMIN_FLAG_CHAT, kTargetKey, "Usage: !unmute <target>\n", [](int slot, const mmu::Args &args)
							 { RunUnblockCommand(slot, args, COMM_MUTE, "unmute", "Unmute", "%s is not muted.\n"); });

	// !gag <target> [time=] [reason=]
	commands.RegisterCommand("gag", "basecomm", CS2ADMIN_FLAG_CHAT, kBlockKeys,
							 "Usage: !gag <target> [time=<time>] [reason=<text>] (time: minutes, 1h/2d/1w/1mo or session)\n",
							 [](int slot, const mmu::Args &args) { RunBlockCommand(slot, args, COMM_GAG, "gag", "Gag"); });

	// !ungag <target>
	commands.RegisterCommand("ungag", "basecomm", CS2ADMIN_FLAG_CHAT, kTargetKey, "Usage: !ungag <target>\n", [](int slot, const mmu::Args &args)
							 { RunUnblockCommand(slot, args, COMM_GAG, "ungag", "Ungag", "%s is not gagged.\n"); });

	// !silence <target> [time] [reason]
	commands.RegisterCommand("silence", "basecomm", CS2ADMIN_FLAG_CHAT, kBlockKeys,
							 "Usage: !silence <target> [time=<time>] [reason=<text>] (time: minutes, 1h/2d/1w/1mo or session)\n",
							 [](int slot, const mmu::Args &args) { RunBlockCommand(slot, args, COMM_MUTE | COMM_GAG, "silence", "Silence"); });

	// !unsilence <target>
	commands.RegisterCommand("unsilence", "basecomm", CS2ADMIN_FLAG_CHAT, kTargetKey, "Usage: !unsilence <target>\n",
							 [](int slot, const mmu::Args &args)
							 { RunUnblockCommand(slot, args, COMM_MUTE | COMM_GAG, "unsilence", "Unsilence", "%s is not muted or gagged.\n"); });

	// !comms [target] - check comm status
	commands.RegisterCommand("comms", "basecomm", CS2ADMIN_FLAG_NONE, kTargetKey, "Usage: !comms [target]\n",
							 [](int slot, const mmu::Args &args)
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
								 else if (slot < 0)
								 {
									 g_CS2ACommandSystem.ReplyUsage(slot, "comms");
									 return;
								 }

								 // Someone else's status takes !listcomms access, as in SourceComms.
								 if (target != slot && !g_CS2ACommandSystem.CanRun(slot, "listcomms"))
								 {
									 CS2A_ReplyToCommandT(slot, "You do not have permission to use this command.\n");
									 return;
								 }

								 PrintCommsStatus(target, slot);
							 });

	// !listcomms <target>
	commands.RegisterCommand("listcomms", "basecomm", CS2ADMIN_FLAG_CHAT, kTargetKey, "Usage: !listcomms <target|steamid>\n",
							 [](int slot, const mmu::Args &args)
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
									 CS2A_ListComms(slot, authid);
								 }
							 });
}
