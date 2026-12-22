#include "util.h"
#include "weapons.h"

#include "sdk/entity/ccsplayercontroller.h"
#include "sdk/entity/ccsplayerpawn.h"
#include "utils/str.h"
#include "src/admin/manager.h"
#include "src/config/config.h"
#include "src/forwards/forwards.h"
#include "src/menu/admin.h"
#include "src/db/sourcebans.h"
#include "src/player/manager.h"
#include "src/report/report.h"
#include "src/discord/notify.h"
#include "src/chat/print.h"

#include <tier0/icvar.h>

#include <algorithm>

using namespace cmdutil;
using namespace menuflow;

// Runs `apply` on each connected target the caller may act on, for the commands that take @all, @t and the like.
// Returns how many `apply` accepted, or -1 after replying.
template<typename Fn>
static int ForEachTarget(int slot, const std::string &pattern, TargetResult &targets, Fn apply)
{
	targets = CS2A_FindTargets(slot, pattern.c_str());
	if (!targets.error.empty())
	{
		CS2A_ReplyTargetError(slot, targets.error);
		return -1;
	}
	int applied = 0;
	bool immune = false;
	for (int targetSlot : targets.slots)
	{
		if (!g_CS2AAdminManager.CanTargetSlot(slot, targetSlot))
		{
			immune = true;
			continue;
		}
		if (g_CS2APlayerManager.Get(targetSlot) && apply(targetSlot))
		{
			applied++;
		}
	}
	if (immune)
	{
		ReplyImmune(slot);
	}
	return immune && applied == 0 ? -1 : applied;
}

static CCSPlayerPawn *AlivePawn(int slot)
{
	CCSPlayerController *controller = CCSPlayerController::FromSlot(slot);
	return controller && controller->m_bPawnIsAlive() ? controller->GetPlayerPawn() : nullptr;
}

// The phrases take the admin, `weapon` when given, then a count or a name.
static void AnnounceTargets(int slot, const TargetResult &targets, int count, const char *manyPhrase, const char *onePhrase,
							const std::string &logPrefix, const char *discordAction, const char *weapon = nullptr)
{
	if (count < 0)
	{
		return;
	}
	if (count == 0)
	{
		CS2A_ReplyToCommandT(slot, "No valid alive targets found.\n");
		return;
	}
	const std::string label = targets.isMultiTarget ? std::to_string(count) + " players" : PlayerName(targets.slots[0]);
	CS2A_ChatToAllEach(
		[&](int s)
		{
			const std::string adminName = g_CS2APlayerManager.GetAdminName(slot, s);
			if (targets.isMultiTarget && weapon)
			{
				CS2A_PrintToChatT(s, manyPhrase, adminName.c_str(), weapon, count);
			}
			else if (targets.isMultiTarget)
			{
				CS2A_PrintToChatT(s, manyPhrase, adminName.c_str(), count);
			}
			else if (weapon)
			{
				CS2A_PrintToChatT(s, onePhrase, adminName.c_str(), weapon, label.c_str());
			}
			else
			{
				CS2A_PrintToChatT(s, onePhrase, adminName.c_str(), label.c_str());
			}
		});
	CS2A_LogAction(slot, (logPrefix + label).c_str());
	if (weapon)
	{
		g_CS2ADiscord.NotifyOnText(slot, (std::string(discordAction) + " " + weapon).c_str(), label.c_str(), nullptr, -1, nullptr,
								   CS2ADiscord::kColorInfo);
	}
	else
	{
		g_CS2ADiscord.NotifyOnText(slot, discordAction, label.c_str());
	}
}

void RegisterPlayerCommands(CS2ACommandSystem &commands)
{
	// !slay <target>
	commands.RegisterCommand("slay", "playercommands", CS2ADMIN_FLAG_SLAY, kTargetKey, "Usage: !slay <target>\n",
							 [](int slot, const mmu::Args &args)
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

								 TargetResult targets;
								 int slayed = ForEachTarget(slot, *args.Get("player"), targets,
															[slot](int targetSlot)
															{
																ConCommandRef killCmd("kill");
																if (!killCmd.IsValidRef() || !AlivePawn(targetSlot)
																	|| g_CS2AForwards.FireOnSlayPlayer(targetSlot, slot))
																{
																	return false;
																}
																CCommand killArgs;
																CCommandContext killCtx(CT_NO_TARGET, CPlayerSlot(targetSlot));
																g_pICvar->DispatchConCommand(killCmd, killCtx, killArgs);
																return true;
															});

								 AnnounceTargets(slot, targets, slayed, "%s slayed %d players.\n", "%s slayed %s.\n", "Slayed ", "Slay");
							 });

	// !give <target> weapon=<weapon> - Give a weapon to a player
	commands.RegisterCommand("give", "funcommands", CS2ADMIN_FLAG_CHEATS, {{{"player", "target"}, {"weapon"}}, "player"},
							 "Usage: !give <target> weapon=<weapon>\n",
							 [](int slot, const mmu::Args &args)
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

								 const std::string wanted = str::ToLower(*args.Get("weapon"));
								 std::string weapon;

								 // Only classnames from the picker table, so a typo or a non-item entity never reaches GiveNamedItem.
								 for (int i = 0; i < kWeaponCount && weapon.empty(); i++)
								 {
									 const std::string classname = kWeapons[i].classname;
									 if (wanted == classname || wanted == classname.substr(classname.find('_') + 1))
									 {
										 weapon = classname;
									 }
								 }
								 if (weapon.empty())
								 {
									 CS2A_ReplyToCommandT(slot, "Unknown weapon '%s'.\n", args.Get("weapon")->c_str());
									 return;
								 }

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

															   // A weapon given into a taken slot drops to the floor, so drop the held one first like
															   // buying does.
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

								 AnnounceTargets(slot, targets, given, "%s gave %s to %d players.\n", "%s gave %s to %s.\n",
												 "Gave " + weapon + " to ", "Give", weapon.c_str());
							 });

	// !strip <target> - Strip all weapons from a player
	commands.RegisterCommand("strip", "funcommands", CS2ADMIN_FLAG_CHEATS, kTargetKey, "Usage: !strip <target>\n",
							 [](int slot, const mmu::Args &args)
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

								 AnnounceTargets(slot, targets, stripped, "%s stripped weapons from %d players.\n", "%s stripped weapons from %s.\n",
												 "Stripped weapons from ", "Strip");
							 });

	// !pm <target> message=<message> - Private message a player
	commands.RegisterCommand(
		"pm", "basechat", CS2ADMIN_FLAG_CHAT, {{{"player", "target"}, {"message"}}, "player"}, "Usage: !pm <target> message=<text>\n",
		[](int slot, const mmu::Args &args)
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

			const std::string message = CS2A_StripControlChars(*args.Get("message"));

			PlayerInfo *targetPlayer = g_CS2APlayerManager.Get(target);
			std::string targetName = targetPlayer ? targetPlayer->name : "Unknown";

			CS2A_PrintToChatT(target, "[PM from %s] %s\n", g_CS2APlayerManager.GetAdminName(slot, target).c_str(), message.c_str());

			if (slot >= 0)
			{
				CS2A_PrintToChatT(slot, "[PM to %s] %s\n", targetName.c_str(), message.c_str());
			}

			for (int i = 0; i < MAXPLAYERS; i++)
			{
				if (i == slot || i == target)
				{
					continue;
				}

				if (g_CS2AAdminManager.PlayerHasFlag(i, CS2ADMIN_FLAG_GENERIC))
				{
					CS2A_PrintToChatT(i, "[PM %s -> %s] %s\n", g_CS2APlayerManager.GetAdminName(slot, i).c_str(), targetName.c_str(),
									  message.c_str());
				}
			}

			CS2A_LogAction(
				slot,
				str::Format("PM to \"%s\" (%s): %s", targetName.c_str(), targetPlayer ? targetPlayer->authid.c_str() : "", message.c_str()).c_str());
		},
		true);

	// !report <target> reason=<reason>
	commands.RegisterCommand(
		"report", "cs2admin", CS2ADMIN_FLAG_NONE, {{{"player", "target"}, {"reason"}}, "player"}, "Usage: !report <target> reason=<text>\n",
		[](int slot, const mmu::Args &args)
		{
			if (slot < 0)
			{
				CS2A_ReplyToCommandT(slot, "This command cannot be used from the server console.\n");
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
			if (!reporter)
			{
				return;
			}

			if (const int remaining = g_CS2AReports.CooldownLeft(slot))
			{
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
			if (!targetPlayer)
			{
				return;
			}

			if (targetPlayer->fakePlayer)
			{
				CS2A_ReplyToCommandT(slot, "This command cannot target bots.\n");
				return;
			}

			std::string reason = CS2A_StripControlChars(*args.Get("reason"));

			// Menu presets are exempt, most are shorter.
			const auto characters = std::count_if(reason.begin(), reason.end(), [](unsigned char c) { return (c & 0xC0) != 0x80; });
			const std::vector<std::string> &presets = g_CS2AConfig.menu.reasons;
			if (std::find(presets.begin(), presets.end(), reason) == presets.end() && characters < g_CS2AConfig.report.minLength)
			{
				CS2A_ReplyToCommandT(slot, "Report reason must be at least %d characters.\n", g_CS2AConfig.report.minLength);
				return;
			}

			g_CS2AReports.Submit(slot, target, reason);
			CS2A_ReplyToCommandT(slot, "Report submitted against %s.\n", targetPlayer->name.c_str());
		});
}
