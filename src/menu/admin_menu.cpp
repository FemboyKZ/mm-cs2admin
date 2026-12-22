#include "admin_menu.h"
#include "menu_bridge.h"
#include "utils/kv_parser.h"
#include "utils/maplist.h"
#include "utils/str.h"
#include "src/chat/chat_prompt.h"
#include "src/command/command_system.h"
#include "src/command/weapons.h"
#include "src/comm/comm_manager.h"
#include "src/config/config.h"
#include "src/lang/translations.h"
#include "src/map/map_manager.h"
#include "src/player/player_manager.h"
#include "src/utils/duration.h"
#include "src/utils/print_utils.h"
#include "sdk/entity/ccsplayercontroller.h"
#include "interfaces/cs2rockthevote/ics2rtv.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>
#include <iterator>

// Menu flows (only reachable when mm-cs2menus is loaded).
//
// Each flow ends by re-dispatching the matching chat command with its args built in code,
// so all permission / immunity / logging / Discord logic is reused.
// Targets are encoded as "$<steamid64>" (or "#<slot>" for bots) which CS2A_FindTarget resolves back to a live slot.

namespace menuflow
{
	// Split a comma-separated config list, trimming whitespace around each entry.
	static std::vector<std::string> SplitCsv(const std::string &raw)
	{
		std::vector<std::string> out;
		size_t pos = 0;
		while (pos <= raw.size())
		{
			const size_t comma = raw.find(',', pos);
			const std::string tok = str::Trim(raw.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
			if (!tok.empty())
			{
				out.push_back(tok);
			}
			if (comma == std::string::npos)
			{
				break;
			}
			pos = comma + 1;
		}
		return out;
	}

	// "12 minutes left", "permanent" or "session" for an active comm block.
	static std::string BlockRemaining(int slot, const CommBlock &block)
	{
		if (block.session)
		{
			return CS2A_Translate(slot, "session");
		}
		if (block.expires <= 0.0)
		{
			return CS2A_Translate(slot, "permanent");
		}
		return CS2A_Format(slot, "%s left", CS2A_FormatRemaining(slot, block.expires - Plat_FloatTime()).c_str());
	}

	struct TeamSection
	{
		int team;
		const char *name;
	};

	constexpr TeamSection kTeamSections[] = {
		{CS_TEAM_CT, "Counter-Terrorists"}, {CS_TEAM_T, "Terrorists"}, {CS_TEAM_SPECTATOR, "Spectators"}, {CS_TEAM_NONE, "Unassigned"}};

	// Picker items for connected players, a section per team.
	// info = "$<steamid64>" for real players, "#<slot>" for bots.
	// commFilter (COMM_MUTE / COMM_GAG bits) greys out players without those blocks and shows the time left.
	static std::vector<AdminMenuItem> BuildPlayerItems(int callerSlot, bool includeBots, bool excludeSelf, int commFilter = 0)
	{
		std::vector<AdminMenuItem> items;
		for (const TeamSection &section : kTeamSections)
		{
			for (int i = 0; i < MAXPLAYERS; i++)
			{
				PlayerInfo *p = g_CS2APlayerManager.Get(i);
				if (!p)
				{
					continue;
				}
				if (p->fakePlayer && !includeBots)
				{
					continue;
				}
				if (excludeSelf && i == callerSlot)
				{
					continue;
				}
				CCSPlayerController *controller = CCSPlayerController::FromSlot(i);
				int team = controller ? controller->m_iTeamNum() : CS_TEAM_NONE;
				if (team != section.team && !(section.team == CS_TEAM_NONE && (team < CS_TEAM_NONE || team > CS_TEAM_CT)))
				{
					continue;
				}

				AdminMenuItem item;
				item.text = p->name;
				item.section = CS2A_Translate(callerSlot, section.name);
				if (p->fakePlayer || p->steamid64 == 0)
				{
					item.info = "#" + std::to_string(i);
				}
				else
				{
					item.info = "$" + std::to_string(p->steamid64);
				}
				if (commFilter != 0)
				{
					std::vector<std::string> blocks;
					if ((commFilter & COMM_MUTE) && p->mute.active)
					{
						blocks.push_back(CS2A_Format(callerSlot, "mute %s", BlockRemaining(callerSlot, p->mute).c_str()));
					}
					if ((commFilter & COMM_GAG) && p->gag.active)
					{
						blocks.push_back(CS2A_Format(callerSlot, "gag %s", BlockRemaining(callerSlot, p->gag).c_str()));
					}
					item.disabled = blocks.empty();
					for (const std::string &block : blocks)
					{
						item.subtext += (item.subtext.empty() ? "" : ", ") + block;
					}
				}
				else if (team >= CS_TEAM_T && controller && !controller->m_bPawnIsAlive())
				{
					item.subtext = CS2A_Translate(callerSlot, "Dead");
				}
				items.push_back(std::move(item));
			}
		}
		return items;
	}

	// Duration menu items, labelled via CS2A_FormatDuration, info = the minutes value or "session".
	// A ban gets no session entry, and no permanent one for an admin who may not unban. A block gets none over MaxMinutes.
	static std::vector<AdminMenuItem> BuildDurationItems(int slot, bool ban)
	{
		std::vector<AdminMenuItem> items;
		auto add = [&items, slot](int minutes) { items.push_back({CS2A_FormatDuration(slot, minutes), std::to_string(minutes), false}); };
		bool tooLong = false;
		for (const std::string &tok : SplitCsv(g_CS2AConfig.menu.durations))
		{
			if (str::ToLower(tok) == "session")
			{
				if (!ban)
				{
					items.push_back({CS2A_Translate(slot, "session"), "session", false});
				}
				continue;
			}
			int mins = CS2A_ParseDuration(tok.c_str());
			if (mins < 0 || (ban && mins == 0 && !g_CS2ACommandSystem.CanBanPermanently(slot)))
			{
				continue;
			}
			if (!ban && !g_CS2ACommManager.IsAllowedLength(slot, mins))
			{
				tooLong = true;
				continue;
			}
			add(mins);
		}
		// Every preset is over MaxMinutes.
		if (items.empty() && tooLong)
		{
			add(g_CS2AConfig.comms.maxMinutes);
		}
		return items;
	}

	bool IsReasonPreset(const std::string &reason)
	{
		const std::vector<std::string> presets = SplitCsv(g_CS2AConfig.menu.reasons);
		return std::find(presets.begin(), presets.end(), reason) != presets.end();
	}

	// Reason presets with "Other" last, which asks in chat.
	static std::vector<std::string> ReasonOptions(int slot)
	{
		std::vector<std::string> reasons;
		for (const std::string &reason : SplitCsv(g_CS2AConfig.menu.reasons))
		{
			std::string lower = str::ToLower(reason);
			if (lower != "other")
			{
				reasons.push_back(reason);
			}
		}
		reasons.push_back(CS2A_Translate(slot, "Other"));
		return reasons;
	}

	static const char *PunishVerb(const std::string &cmd)
	{
		return cmd == "ban" ? "Ban" : cmd == "kick" ? "Kick" : cmd == "mute" ? "Mute" : cmd == "gag" ? "Gag" : "Silence";
	}

	// minutes is "" for an untimed action.
	using PunishFn = std::function<void(int slot, const std::string &minutes, const std::string &reason)>;

	static PunishFn DispatchPunish(const std::string &cmd, const std::string &target)
	{
		return [cmd, target](int s, const std::string &minutes, const std::string &reason)
		{
			mmu::Args args;
			args.Set(cmd == "addban" ? "steamid" : "player", target).Set("time", minutes).Set("reason", reason);
			g_CS2ACommandSystem.DispatchConsoleCommand(cmd.c_str(), args, s);
		};
	}

	// Duration when timed, Reason and a confirm row, on top of the menu before it.
	// "Other" takes the reason from the admin's next chat line, the form hidden meanwhile and back on "cancel".
	// `verb` is the action's phrase key, translated here for the title and the confirm row.
	static void ShowPunishForm(int slot, const std::string &verb, const std::string &name, bool timed, PunishFn apply)
	{
		std::vector<AdminMenuItem> durations = timed ? BuildDurationItems(slot, verb == "Ban") : std::vector<AdminMenuItem>();
		if (timed && durations.empty())
		{
			CS2A_ReplyToCommandT(slot, "No menu durations configured. Check Menu > Durations in core.cfg\n");
			return;
		}
		std::vector<std::string> reasons = ReasonOptions(slot);
		const std::string confirm = CS2A_Translate(slot, verb.c_str());
		const std::string title = confirm + ": " + name;

		std::vector<AdminFormField> fields;
		if (timed)
		{
			AdminFormField duration;
			duration.text = CS2A_Translate(slot, "Duration");
			for (const AdminMenuItem &d : durations)
			{
				duration.options.push_back(d.text);
			}
			fields.push_back(std::move(duration));
		}
		AdminFormField reason;
		reason.text = CS2A_Translate(slot, "Reason");
		reason.options = reasons;
		fields.push_back(std::move(reason));

		AdminMenuBridge::Options options;
		options.push = true;
		options.keepOpen = true;
		g_AdminMenus.ShowForm(
			slot, title.c_str(), fields, confirm.c_str(),
			[timed, durations, reasons, apply](int s, const std::vector<int> &values)
			{
				const int duration = timed ? values[0] : 0;
				const int choice = values.back();
				if (duration < 0 || (timed && duration >= static_cast<int>(durations.size())) || choice < 0
					|| choice >= static_cast<int>(reasons.size()))
				{
					return;
				}
				const std::string minutes = timed ? durations[duration].info : std::string();
				if (choice < static_cast<int>(reasons.size()) - 1)
				{
					g_AdminMenus.CancelMenu(s);
					apply(s, minutes, reasons[choice]);
					return;
				}
				CS2A_ReplyToCommandT(s, "Type the reason in chat, or cancel to stop.\n");
				g_CS2APrompts.Prompt(
					s,
					[apply, minutes](int s2, const std::string &text)
					{
						g_AdminMenus.CancelMenu(s2);
						apply(s2, minutes, text);
					},
					[](int s2) { g_AdminMenus.Resume(s2); });
				// After Prompt, a prompt it replaces resumes the slot's menu.
				g_AdminMenus.Suspend(s);
			},
			options);
	}

	// player -> duration and reason -> !<cmd> <target> time=<minutes> reason=<reason>
	// Untimed: player -> reason -> !<cmd> <target> reason=<reason>, with the caller left out of the list.
	void StartPunishFlow(int slot, std::string cmd, std::string verb, bool timed, bool push)
	{
		// !ban refuses the caller too.
		std::vector<AdminMenuItem> players = BuildPlayerItems(slot, false, !timed || cmd == "ban");
		if (players.empty())
		{
			CS2A_ReplyToCommandT(slot, "No valid targets online.\n");
			return;
		}

		std::string pickTitle = CS2A_Format(slot, "%s: select player", CS2A_Translate(slot, verb.c_str()).c_str());
		AdminMenuBridge::Options options;
		options.push = push;
		options.rebuild = [cmd, verb, timed, push](int s) { StartPunishFlow(s, cmd, verb, timed, push); };
		g_AdminMenus.ShowMenu(
			slot, pickTitle.c_str(), players,
			[cmd, verb, timed, players](int s, int item, const std::string &target)
			{
				if (item >= 0 && item < static_cast<int>(players.size()))
				{
					ShowPunishForm(s, verb, players[item].text, timed, DispatchPunish(cmd, target));
				}
			},
			options);
	}

	// recently disconnected -> duration and reason -> !addban <steamid64> time=<minutes> reason=<reason>
	void StartOfflineBanFlow(int slot, bool push)
	{
		const auto &disconnected = g_CS2APlayerManager.GetDisconnectedPlayers();
		double now = Plat_FloatTime();
		std::vector<AdminMenuItem> items;
		// Most recent first.
		for (int i = static_cast<int>(disconnected.size()) - 1; i >= 0; i--)
		{
			const DisconnectedPlayer &dc = disconnected[i];
			if (dc.steamid64 == 0)
			{
				continue;
			}
			AdminMenuItem item;
			item.text = dc.name;
			item.info = std::to_string(dc.steamid64);
			item.subtext = dc.disconnectTime > 0.0 ? CS2A_FormatAgo(slot, now - dc.disconnectTime) : std::string();
			items.push_back(std::move(item));
		}
		if (items.empty())
		{
			CS2A_ReplyToCommandT(slot, "No recently disconnected players.\n");
			return;
		}

		AdminMenuBridge::Options options;
		options.push = push;
		options.rebuild = [push](int s) { StartOfflineBanFlow(s, push); };
		g_AdminMenus.ShowMenu(
			slot, CS2A_Translate(slot, "Add ban: select player").c_str(), items,
			[items](int s, int item, const std::string &steamid)
			{
				if (item >= 0 && item < static_cast<int>(items.size()))
				{
					ShowPunishForm(s, "Ban", items[item].text, true, DispatchPunish("addban", steamid));
				}
			},
			options);
	}

	// player -> !<cmd> <target>
	// commFilter as in BuildPlayerItems.
	void StartTargetOnlyFlow(int slot, std::string cmd, std::string verb, bool includeBots, bool excludeSelf, int commFilter, bool push)
	{
		std::vector<AdminMenuItem> players = BuildPlayerItems(slot, includeBots, excludeSelf, commFilter);
		if (std::none_of(players.begin(), players.end(), [](const AdminMenuItem &p) { return !p.disabled; }))
		{
			CS2A_ReplyToCommandT(slot, "No valid targets online.\n");
			return;
		}

		std::string title = CS2A_Format(slot, "%s: select player", CS2A_Translate(slot, verb.c_str()).c_str());
		AdminMenuBridge::Options options;
		options.push = push;
		options.rebuild = [cmd, verb, includeBots, excludeSelf, commFilter, push](int s)
		{ StartTargetOnlyFlow(s, cmd, verb, includeBots, excludeSelf, commFilter, push); };
		g_AdminMenus.ShowMenu(
			slot, title.c_str(), players, [cmd](int s, int, const std::string &target)
			{ g_CS2ACommandSystem.DispatchConsoleCommand(cmd.c_str(), mmu::Args().Set("player", target), s); }, options);
	}

	static void DispatchMap(int slot, const std::string &map)
	{
		g_CS2ACommandSystem.DispatchConsoleCommand("map", mmu::Args().Set("map", map), slot);
	}

	// info = what !map takes for it.
	static std::vector<AdminMenuItem> MapItems(const std::vector<MapEntry> &maps)
	{
		std::vector<AdminMenuItem> items;
		for (const MapEntry &m : maps)
		{
			AdminMenuItem item;
			item.text = m.Label();
			item.info = (m.isWorkshop && !m.workshopId.empty()) ? m.workshopId : m.mapName;
			items.push_back(std::move(item));
		}
		return items;
	}

	// map list -> !map <mapname|workshopid|url>
	void StartMapFlow(int slot, bool push)
	{
		// ShutdownRtv drops the callback.
		ICS2RTV *rtv = CS2AMapManager::Rtv();
		if (rtv
			&& rtv->ShowMapMenu(g_PLID, slot, CS2A_Translate(slot, "Change Map").c_str(), push, [](int s, const char *map) { DispatchMap(s, map); }))
		{
			return;
		}

		std::vector<AdminMenuItem> items = MapItems(g_CS2AMapManager.GetSortedMaps());
		if (items.empty())
		{
			CS2A_ReplyToCommandT(slot, g_CS2AMapManager.NoMapsPhrase());
			return;
		}

		AdminMenuBridge::Options options;
		options.push = push;
		options.mapList = true;
		options.rebuild = [push](int s) { StartMapFlow(s, push); };
		g_AdminMenus.ShowMenu(
			slot, CS2A_Translate(slot, "Change Map").c_str(), items, [](int s, int, const std::string &map) { DispatchMap(s, map); }, options);
	}

	// !map <partial name> with several matches -> !map <mapname|workshopid|url>
	void ShowMapMatches(int slot, std::vector<MapEntry> matches)
	{
		std::stable_sort(matches.begin(), matches.end(), [](const MapEntry &a, const MapEntry &b) { return mmu::MapNameLess(a.Label(), b.Label()); });

		AdminMenuBridge::Options options;
		options.mapList = true;
		g_AdminMenus.ShowMenu(
			slot, CS2A_Translate(slot, "Matching Maps").c_str(), MapItems(matches), [](int s, int, const std::string &map) { DispatchMap(s, map); },
			options);
	}

	// A section per category, kWeapons keeps each one contiguous.
	static std::vector<AdminMenuItem> BuildWeaponItems(int slot)
	{
		std::vector<AdminMenuItem> items;
		for (int i = 0; i < kWeaponCount; i++)
		{
			const WeaponEntry &w = kWeapons[i];
			AdminMenuItem item;
			item.text = w.display;
			item.info = w.classname;
			item.section = CS2A_Translate(slot, w.category);
			// Icons are named after the classname without its prefix.
			const std::string classname = w.classname;
			item.image = classname.substr(classname.find('_') + 1);
			items.push_back(std::move(item));
		}
		return items;
	}

	// weapon grid -> !give <target> <classname>, on top of the menu before it.
	static void ShowWeaponPicker(int slot, const std::string &target)
	{
		AdminMenuBridge::Options options;
		options.push = true;
		options.layout = MenuLayout::Grid;
		options.tiles = MenuTileSize::Medium;
		g_AdminMenus.ShowMenu(
			slot, CS2A_Translate(slot, "Give: select weapon").c_str(), BuildWeaponItems(slot),
			[target](int s, int, const std::string &classname)
			{
				mmu::Args args;
				args.Set("player", target).Set("weapon", classname);
				g_CS2ACommandSystem.DispatchConsoleCommand("give", args, s);
			},
			options);
	}

	// player -> weapon -> !give <target> <classname>
	void StartGiveFlow(int slot, bool push)
	{
		std::vector<AdminMenuItem> players = BuildPlayerItems(slot, true, false);
		if (players.empty())
		{
			CS2A_ReplyToCommandT(slot, "No valid targets online.\n");
			return;
		}

		AdminMenuBridge::Options options;
		options.push = push;
		options.rebuild = [push](int s) { StartGiveFlow(s, push); };
		g_AdminMenus.ShowMenu(
			slot, CS2A_Translate(slot, "Give: select player").c_str(), players,
			[](int s, int, const std::string &target) { ShowWeaponPicker(s, target); }, options);
	}

	struct CommAction
	{
		const char *cmd;
		const char *verb;
		bool show;
	};

	static std::vector<CommAction> CommActions(bool muted, bool gagged)
	{
		return {
			{"mute", "Mute", !muted},
			{"unmute", "Unmute", muted},
			{"gag", "Gag", !gagged},
			{"ungag", "Ungag", gagged},
			{"silence", "Silence", !muted || !gagged},
			{"unsilence", "Unsilence", muted && gagged},
		};
	}

	static bool CanUseComms(int slot)
	{
		const std::vector<CommAction> actions = CommActions(false, false);
		return std::any_of(actions.begin(), actions.end(), [slot](const CommAction &a) { return g_CS2ACommandSystem.CanRun(slot, a.cmd); });
	}

	static bool IsTimed(const std::string &cmd)
	{
		return cmd == "ban" || cmd == "mute" || cmd == "gag" || cmd == "silence";
	}

	// player -> applicable comm actions -> punish form, or the lift directly.
	static void StartCommsFlow(int slot, bool push = false)
	{
		std::vector<AdminMenuItem> players = BuildPlayerItems(slot, false, false);
		if (players.empty())
		{
			CS2A_ReplyToCommandT(slot, "No valid targets online.\n");
			return;
		}

		AdminMenuBridge::Options pickOptions;
		pickOptions.push = push;
		pickOptions.rebuild = [push](int s) { StartCommsFlow(s, push); };
		g_AdminMenus.ShowMenu(
			slot, CS2A_Translate(slot, "Gag / Mute: select player").c_str(), players,
			[players](int s, int item, const std::string &target)
			{
				PlayerInfo *p = g_CS2APlayerManager.Get(CS2A_ResolveTarget(target.c_str()));
				if (!p || item < 0 || item >= static_cast<int>(players.size()))
				{
					CS2A_ReplyToCommandT(s, "No valid targets online.\n");
					return;
				}
				std::vector<AdminMenuItem> items;
				for (const CommAction &action : CommActions(p->mute.active, p->gag.active))
				{
					if (action.show && g_CS2ACommandSystem.CanRun(s, action.cmd))
					{
						items.push_back({CS2A_Translate(s, action.verb), action.cmd, false});
					}
				}
				if (items.empty())
				{
					CS2A_ReplyToCommandT(s, "You do not have permission to use this command.\n");
					return;
				}

				const std::string name = players[item].text;
				AdminMenuBridge::Options actionOptions;
				actionOptions.push = true;
				g_AdminMenus.ShowMenu(
					s, (CS2A_Translate(s, "Gag / Mute") + ": " + name).c_str(), items,
					[name, target](int s2, int, const std::string &cmd)
					{
						if (!IsTimed(cmd))
						{
							g_CS2ACommandSystem.DispatchConsoleCommand(cmd.c_str(), mmu::Args().Set("player", target), s2);
							return;
						}
						ShowPunishForm(s2, PunishVerb(cmd), name, true, DispatchPunish(cmd, target));
					},
					actionOptions);
			},
			pickOptions);
	}

	// A player's page: every action the caller may take on them, as showcase buttons in tabs, the team's logo beside them.
	// Each opens on top of the page, or runs at once when it needs nothing more.
	static void ShowPlayerPage(int slot, const std::string &target, bool push)
	{
		const int targetSlot = CS2A_ResolveTarget(target.c_str());
		PlayerInfo *p = g_CS2APlayerManager.Get(targetSlot);
		if (!p)
		{
			CS2A_ReplyToCommandT(slot, "No valid targets online.\n");
			return;
		}
		CCSPlayerController *controller = CCSPlayerController::FromSlot(targetSlot);
		const int team = controller ? controller->m_iTeamNum() : CS_TEAM_NONE;
		const bool human = !p->fakePlayer && p->steamid64 != 0;
		const bool self = targetSlot == slot;
		const std::string name = p->name;

		struct Action
		{
			const char *section;
			const char *label;
			const char *cmd;
			bool show;
		};

		// Bans, kicks and comm blocks only reach real players, banning or kicking yourself is left out like in their lists.
		std::vector<Action> actions = {
			{"Punish", "Ban", "ban", human && !self},
			{"Punish", "Kick", "kick", human && !self},
			{"Punish", "Slay", "slay", team >= CS_TEAM_T && controller && controller->m_bPawnIsAlive()},
		};
		for (const CommAction &action : CommActions(p->mute.active, p->gag.active))
		{
			actions.push_back({"Chat", action.verb, action.cmd, human && action.show});
		}
		actions.insert(actions.end(), {
										  {"Items", "Give Weapon", "give", team >= CS_TEAM_T},
										  {"Items", "Strip Weapons", "strip", team >= CS_TEAM_T},
										  {"Info", "Who", "who", human},
										  {"Info", "Ban History", "listbans", human},
										  {"Info", "Comm History", "listcomms", human},
									  });
		std::vector<AdminMenuItem> items;
		for (const Action &action : actions)
		{
			if (action.show && g_CS2ACommandSystem.CanRun(slot, action.cmd))
			{
				AdminMenuItem item;
				item.text = CS2A_Translate(slot, action.label);
				item.info = action.cmd;
				item.section = CS2A_Translate(slot, action.section);
				items.push_back(std::move(item));
			}
		}
		if (items.empty())
		{
			CS2A_ReplyToCommandT(slot, "You do not have permission to use this command.\n");
			return;
		}

		AdminMenuBridge::Options options;
		options.push = push;
		options.layout = MenuLayout::Showcase;
		options.image = team == CS_TEAM_CT ? "ct_logo" : team == CS_TEAM_T ? "t_logo" : "";
		options.rebuild = [target, push](int s) { ShowPlayerPage(s, target, push); };
		g_AdminMenus.ShowMenu(
			slot, name.c_str(), items,
			[target, name](int s, int, const std::string &cmd)
			{
				if (IsTimed(cmd) || cmd == "kick")
				{
					ShowPunishForm(s, PunishVerb(cmd), name, IsTimed(cmd), DispatchPunish(cmd, target));
					return;
				}
				if (cmd == "give")
				{
					ShowWeaponPicker(s, target);
					return;
				}
				g_CS2ACommandSystem.DispatchConsoleCommand(cmd.c_str(), mmu::Args().Set("player", target), s);
			},
			options);
	}

	// player -> their page
	static void StartPlayersFlow(int slot, bool push = false)
	{
		std::vector<AdminMenuItem> players = BuildPlayerItems(slot, true, false);
		if (players.empty())
		{
			CS2A_ReplyToCommandT(slot, "No valid targets online.\n");
			return;
		}
		AdminMenuBridge::Options options;
		options.push = push;
		options.rebuild = [push](int s) { StartPlayersFlow(s, push); };
		g_AdminMenus.ShowMenu(
			slot, CS2A_Translate(slot, "Players").c_str(), players, [](int s, int, const std::string &target) { ShowPlayerPage(s, target, true); },
			options);
	}

	// cfg/cs2admin/adminmenu_cfgs.txt, SourceMod's format.
	static std::vector<AdminMenuItem> LoadMenuConfigs()
	{
		std::vector<AdminMenuItem> items;
		char path[512];
		snprintf(path, sizeof(path), "%s/cfg/cs2admin/adminmenu_cfgs.txt", g_SMAPI->GetBaseDir());
		kv::LoadFile(
			path,
			[](const std::string &, const std::string &key, const std::string &value, void *userdata)
			{
				// Entries include cfg/, exec runs from there.
				std::string file = key.rfind("cfg/", 0) == 0 ? key.substr(4) : key;
				static_cast<std::vector<AdminMenuItem> *>(userdata)->push_back({value.empty() ? key : value, file, false});
			},
			&items);
		return items;
	}

	// config list -> !execcfg <file>
	void StartExecCfgFlow(int slot, bool push)
	{
		std::vector<AdminMenuItem> items = LoadMenuConfigs();
		if (items.empty())
		{
			CS2A_ReplyToCommandT(slot, "No configs listed. Add them to cfg/cs2admin/adminmenu_cfgs.txt\n");
			return;
		}
		AdminMenuBridge::Options options;
		options.push = push;
		options.rebuild = [push](int s) { StartExecCfgFlow(s, push); };
		g_AdminMenus.ShowMenu(
			slot, CS2A_Translate(slot, "Execute Config").c_str(), items, [](int s, int, const std::string &file)
			{ g_CS2ACommandSystem.DispatchConsoleCommand("execcfg", mmu::Args().Set("file", file), s); }, options);
	}

	// SourceMod's sm_admin: every admin tool the caller may use, in SourceMod's categories.
	struct AdminMenuEntry
	{
		const char *section;
		const char *label;
		const char *command; // its permission shows or hides the entry, "" for any comm command's
		void (*open)(int slot);
	};

	const AdminMenuEntry kAdminMenu[] = {
		{"Player Commands", "Players", "who", [](int s) { StartPlayersFlow(s, true); }},
		{"Player Commands", "Ban", "ban", [](int s) { StartPunishFlow(s, "ban", "Ban", true, true); }},
		{"Player Commands", "Kick", "kick", [](int s) { StartPunishFlow(s, "kick", "Kick", false, true); }},
		{"Player Commands", "Slay", "slay", [](int s) { StartTargetOnlyFlow(s, "slay", "Slay", true, false, 0, true); }},
		{"Player Commands", "Gag / Mute", "", [](int s) { StartCommsFlow(s, true); }},
		{"Player Commands", "Who", "who", [](int s) { StartTargetOnlyFlow(s, "who", "Who", false, false, 0, true); }},
		{"Player Commands", "Give Weapon", "give", [](int s) { StartGiveFlow(s, true); }},
		{"Player Commands", "Strip Weapons", "strip", [](int s) { StartTargetOnlyFlow(s, "strip", "Strip", true, false, 0, true); }},
		{"Player Commands", "Ban History", "listbans", [](int s) { StartTargetOnlyFlow(s, "listbans", "List Bans", false, false, 0, true); }},
		{"Player Commands", "Comm History", "listcomms", [](int s) { StartTargetOnlyFlow(s, "listcomms", "List Comms", false, false, 0, true); }},
		{"Player Commands", "Ban Disconnected", "addban", [](int s) { StartOfflineBanFlow(s, true); }},
		{"Server Commands", "Change Map", "map", [](int s) { StartMapFlow(s, true); }},
		{"Server Commands", "Reload Admins", "reloadadmins",
		 [](int s) { g_CS2ACommandSystem.DispatchConsoleCommand("reloadadmins", mmu::Args(), s); }},
		{"Server Commands", "Execute Config", "execcfg", [](int s) { StartExecCfgFlow(s, true); }},
	};

	void StartAdminMenu(int slot)
	{
		std::vector<AdminMenuItem> items;
		for (int i = 0; i < static_cast<int>(std::size(kAdminMenu)); i++)
		{
			const AdminMenuEntry &entry = kAdminMenu[i];
			// Offline bans can be switched off server-wide.
			const bool allowed = *entry.command ? g_CS2ACommandSystem.CanRun(slot, entry.command) : CanUseComms(slot);
			if (!allowed || (!strcmp(entry.command, "addban") && !g_CS2AConfig.general.addban))
			{
				continue;
			}
			AdminMenuItem item;
			item.text = CS2A_Translate(slot, entry.label);
			item.info = std::to_string(i);
			item.section = CS2A_Translate(slot, entry.section);
			items.push_back(std::move(item));
		}
		if (items.empty())
		{
			CS2A_ReplyToCommandT(slot, "You do not have permission to use this command.\n");
			return;
		}
		AdminMenuBridge::Options options;
		options.rebuild = &StartAdminMenu;
		g_AdminMenus.ShowMenu(
			slot, CS2A_Translate(slot, "Admin Menu").c_str(), items,
			[](int s, int, const std::string &info)
			{
				const int entry = atoi(info.c_str());
				if (entry >= 0 && entry < static_cast<int>(std::size(kAdminMenu)))
				{
					kAdminMenu[entry].open(s);
				}
			},
			options);
	}

	// True when slot is a real player and the menu plugin can render a picker.
	bool MenuPickerAvailable(int slot)
	{
		return mmu::ValidSlot(slot) && g_AdminMenus.Available();
	}
} // namespace menuflow
