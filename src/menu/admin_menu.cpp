#include "admin_menu.h"
#include "menu_bridge.h"
#include "utils/kv_parser.h"
#include "utils/maplist.h"
#include "utils/str.h"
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
#include <cmath>
#include <cstdlib>
#include <cstring>

// Menu flows (only reachable when mm-cs2menus is loaded).
//
// Each flow ends by re-dispatching the matching chat command with its args built in code,
// so all permission / immunity / logging / Discord logic is reused.
// Targets are encoded as "$<steamid64>" (or "#<slot>" for bots) which CS2A_FindTarget resolves back to a live slot.

namespace menuflow
{
	// Split a comma-separated config list, trimming whitespace around each entry.
	std::vector<std::string> SplitCsv(const std::string &raw)
	{
		std::vector<std::string> out;
		size_t pos = 0;
		while (pos <= raw.size())
		{
			size_t comma = raw.find(',', pos);
			std::string tok = (comma == std::string::npos) ? raw.substr(pos) : raw.substr(pos, comma - pos);

			size_t b = tok.find_first_not_of(" \t");
			size_t e = tok.find_last_not_of(" \t");
			if (b != std::string::npos)
			{
				out.push_back(tok.substr(b, e - b + 1));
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
	std::string BlockRemaining(int slot, const CommBlock &block)
	{
		if (block.session)
		{
			return CS2A_Translate(slot, "session");
		}
		if (block.expires <= 0.0)
		{
			return CS2A_Translate(slot, "permanent");
		}
		int minutes = static_cast<int>(std::ceil((block.expires - Plat_FloatTime()) / 60.0));
		return CS2A_Format(slot, "%s left", CS2A_FormatDuration(slot, std::max(1, minutes)).c_str());
	}

	struct TeamSection
	{
		int team;
		const char *name;
	};

	constexpr TeamSection kTeamSections[] = {{3, "Counter-Terrorists"}, {2, "Terrorists"}, {1, "Spectators"}, {0, "Unassigned"}};

	// Picker items for connected players, a section per team.
	// info = "$<steamid64>" for real players, "#<slot>" for bots.
	// commFilter (COMM_MUTE / COMM_GAG bits) greys out players without those blocks and shows the time left.
	std::vector<AdminMenuItem> BuildPlayerItems(int callerSlot, bool includeBots, bool excludeSelf, int commFilter = 0)
	{
		std::vector<AdminMenuItem> items;
		CGlobalVars *globals = mmu::GetGameGlobals();
		int maxClients = globals ? globals->maxClients : MAXPLAYERS;

		for (const TeamSection &section : kTeamSections)
		{
			for (int i = 0; i < maxClients; i++)
			{
				PlayerInfo *p = g_CS2APlayerManager.Get(i);
				if (!p || !p->connected)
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
				int team = controller ? controller->m_iTeamNum() : 0;
				if (team != section.team && !(section.team == 0 && (team < 0 || team > 3)))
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
				else if (team >= 2 && controller && !controller->m_bPawnIsAlive())
				{
					item.subtext = CS2A_Translate(callerSlot, "Dead");
				}
				items.push_back(std::move(item));
			}
		}
		return items;
	}

	// Duration menu items, labelled via CS2A_FormatDuration, info = the minutes value.
	std::vector<AdminMenuItem> BuildDurationItems(int slot)
	{
		std::vector<AdminMenuItem> items;
		for (const std::string &tok : SplitCsv(g_CS2AConfig.menu.durations))
		{
			int mins = CS2A_ParseDuration(tok.c_str());
			if (mins < 0)
			{
				continue;
			}
			AdminMenuItem item;
			item.text = CS2A_FormatDuration(slot, mins);
			item.info = std::to_string(mins);
			items.push_back(std::move(item));
		}
		return items;
	}

	bool IsReasonPreset(const std::string &reason)
	{
		const std::vector<std::string> presets = SplitCsv(g_CS2AConfig.menu.reasons);
		return std::find(presets.begin(), presets.end(), reason) != presets.end();
	}

	// Reason presets with "Other" last, which asks in chat.
	std::vector<std::string> ReasonOptions(int slot)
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

	// minutes is "" for an untimed action.
	using PunishFn = std::function<void(int slot, const std::string &minutes, const std::string &reason)>;

	// Duration when timed, Reason and a confirm row, on top of the menu before it.
	// "Other" takes the reason from the admin's next chat line, the form hidden meanwhile and back on "cancel".
	// `verb` is the action's phrase key, translated here for the title and the confirm row.
	void ShowPunishForm(int slot, const std::string &verb, const std::string &name, bool timed, PunishFn apply)
	{
		std::vector<AdminMenuItem> durations = timed ? BuildDurationItems(slot) : std::vector<AdminMenuItem>();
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
				const std::string minutes = timed ? durations[values[0]].info : std::string();
				const int choice = values.back();
				if (choice < static_cast<int>(reasons.size()) - 1)
				{
					g_AdminMenus.CancelMenu(s);
					apply(s, minutes, reasons[choice]);
					return;
				}
				CS2A_ReplyToCommandT(s, "Type the reason in chat, or cancel to stop.\n");
				g_AdminMenus.Suspend(s);
				g_CS2ACommandSystem.PromptText(
					s,
					[apply, minutes](int s2, const std::string &text)
					{
						g_AdminMenus.CancelMenu(s2);
						apply(s2, minutes, text);
					},
					[](int s2) { g_AdminMenus.Resume(s2); });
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
				ShowPunishForm(s, verb, players[item].text, timed,
							   [cmd, target](int s2, const std::string &minutes, const std::string &reason)
							   {
								   mmu::Args args;
								   args.Set("player", target).Set("time", minutes).Set("reason", reason);
								   g_CS2ACommandSystem.DispatchConsoleCommand(cmd.c_str(), args, s2);
							   });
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
				ShowPunishForm(s, "Ban", items[item].text, true,
							   [steamid](int s2, const std::string &minutes, const std::string &reason)
							   {
								   mmu::Args args;
								   args.Set("steamid", steamid).Set("time", minutes).Set("reason", reason);
								   g_CS2ACommandSystem.DispatchConsoleCommand("addban", args, s2);
							   });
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

	// map list -> !map <mapname|workshopid|url>
	void StartMapFlow(int slot, bool push)
	{
		auto changeMap = [](int s, const std::string &mapArg)
		{ g_CS2ACommandSystem.DispatchConsoleCommand("map", mmu::Args().Set("map", mapArg), s); };

		// ShutdownRtv drops the callback.
		ICS2RTV *rtv = CS2AMapManager::Rtv();
		if (rtv
			&& rtv->ShowMapMenu(g_PLID, slot, CS2A_Translate(slot, "Change Map").c_str(), push,
								[changeMap](int s, const char *map) { changeMap(s, map); }))
		{
			return;
		}

		std::vector<AdminMenuItem> items;
		for (const MapEntry &m : g_CS2AMapManager.GetSortedMaps())
		{
			AdminMenuItem item;
			item.text = m.Label();
			item.info = (m.isWorkshop && !m.workshopId.empty()) ? m.workshopId : m.mapName;
			items.push_back(std::move(item));
		}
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
			slot, CS2A_Translate(slot, "Change Map").c_str(), items, [changeMap](int s, int, const std::string &mapArg) { changeMap(s, mapArg); },
			options);
	}

	// !map <partial name> with several matches -> !map <mapname|workshopid|url>
	void ShowMapMatches(int slot, std::vector<MapEntry> matches)
	{
		std::stable_sort(matches.begin(), matches.end(), [](const MapEntry &a, const MapEntry &b) { return mmu::MapNameLess(a.Label(), b.Label()); });

		std::vector<AdminMenuItem> items;
		for (const MapEntry &m : matches)
		{
			AdminMenuItem item;
			item.text = m.Label();
			item.info = (m.isWorkshop && !m.workshopId.empty()) ? m.workshopId : m.mapName;
			items.push_back(std::move(item));
		}

		AdminMenuBridge::Options options;
		options.mapList = true;
		g_AdminMenus.ShowMenu(
			slot, CS2A_Translate(slot, "Matching Maps").c_str(), items, [](int s, int, const std::string &mapArg)
			{ g_CS2ACommandSystem.DispatchConsoleCommand("map", mmu::Args().Set("map", mapArg), s); }, options);
	}

	// A section per category, kWeapons keeps each one contiguous.
	std::vector<AdminMenuItem> BuildWeaponItems(int slot)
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
	void ShowWeaponPicker(int slot, const std::string &target)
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

	// player -> applicable comm actions -> punish form, or the lift directly.
	void StartCommsFlow(int slot, bool push = false)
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
				if (!p)
				{
					CS2A_ReplyToCommandT(s, "No valid targets online.\n");
					return;
				}
				const bool muted = p->mute.active;
				const bool gagged = p->gag.active;

				struct Action
				{
					const char *cmd;
					const char *verb;
					bool timed;
					bool show;
				};
				const Action actions[] = {
					{"mute", "Mute", true, !muted},
					{"unmute", "Unmute", false, muted},
					{"gag", "Gag", true, !gagged},
					{"ungag", "Ungag", false, gagged},
					{"silence", "Silence", true, !muted || !gagged},
					{"unsilence", "Unsilence", false, muted && gagged},
				};
				std::vector<AdminMenuItem> items;
				for (const Action &action : actions)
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
						if (cmd != "mute" && cmd != "gag" && cmd != "silence")
						{
							g_CS2ACommandSystem.DispatchConsoleCommand(cmd.c_str(), mmu::Args().Set("player", target), s2);
							return;
						}
						std::string verb = cmd == "mute" ? "Mute" : (cmd == "gag" ? "Gag" : "Silence");
						ShowPunishForm(s2, verb, name, true,
									   [cmd, target](int s3, const std::string &minutes, const std::string &reason)
									   {
										   mmu::Args args;
										   args.Set("player", target).Set("time", minutes).Set("reason", reason);
										   g_CS2ACommandSystem.DispatchConsoleCommand(cmd.c_str(), args, s3);
									   });
					},
					actionOptions);
			},
			pickOptions);
	}

	// A player's page: every action the caller may take on them, as showcase buttons in tabs, the team's logo beside them.
	// Each opens on top of the page, or runs at once when it needs nothing more.
	void ShowPlayerPage(int slot, const std::string &target, bool push)
	{
		const int targetSlot = CS2A_ResolveTarget(target.c_str());
		PlayerInfo *p = g_CS2APlayerManager.Get(targetSlot);
		if (!p)
		{
			CS2A_ReplyToCommandT(slot, "No valid targets online.\n");
			return;
		}
		CCSPlayerController *controller = CCSPlayerController::FromSlot(targetSlot);
		const int team = controller ? controller->m_iTeamNum() : 0;
		const bool human = !p->fakePlayer && p->steamid64 != 0;
		const bool self = targetSlot == slot;
		const bool muted = p->mute.active;
		const bool gagged = p->gag.active;
		const std::string name = p->name;

		struct Action
		{
			const char *section;
			const char *label;
			const char *cmd;
			bool show;
		};

		// Bans, kicks and comm blocks only reach real players, banning or kicking yourself is left out like in their lists.
		const Action actions[] = {
			{"Punish", "Ban", "ban", human && !self},
			{"Punish", "Kick", "kick", human && !self},
			{"Punish", "Slay", "slay", team >= 2 && controller && controller->m_bPawnIsAlive()},
			{"Chat", "Mute", "mute", human && !muted},
			{"Chat", "Unmute", "unmute", human && muted},
			{"Chat", "Gag", "gag", human && !gagged},
			{"Chat", "Ungag", "ungag", human && gagged},
			{"Chat", "Silence", "silence", human && (!muted || !gagged)},
			{"Chat", "Unsilence", "unsilence", human && muted && gagged},
			{"Items", "Give Weapon", "give", team >= 2},
			{"Items", "Strip Weapons", "strip", team >= 2},
			{"Info", "Who", "who", human},
			{"Info", "Ban History", "listbans", human},
			{"Info", "Comm History", "listcomms", human},
		};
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
		options.image = team == 3 ? "ct_logo" : team == 2 ? "t_logo" : "";
		options.rebuild = [target, push](int s) { ShowPlayerPage(s, target, push); };
		g_AdminMenus.ShowMenu(
			slot, name.c_str(), items,
			[target, name](int s, int, const std::string &cmd)
			{
				const bool timed = cmd == "ban" || cmd == "mute" || cmd == "gag" || cmd == "silence";
				if (timed || cmd == "kick")
				{
					const std::string verb = cmd == "ban"    ? "Ban"
											 : cmd == "kick" ? "Kick"
											 : cmd == "mute" ? "Mute"
											 : cmd == "gag"  ? "Gag"
															 : "Silence";
					ShowPunishForm(s, verb, name, timed,
								   [cmd, target](int s2, const std::string &minutes, const std::string &reason)
								   {
									   mmu::Args args;
									   args.Set("player", target).Set("time", minutes).Set("reason", reason);
									   g_CS2ACommandSystem.DispatchConsoleCommand(cmd.c_str(), args, s2);
								   });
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
	void StartPlayersFlow(int slot, bool push = false)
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
	std::vector<AdminMenuItem> LoadMenuConfigs()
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
		const char *command; // its permission shows or hides the entry
		void (*open)(int slot);
	};

	const AdminMenuEntry kAdminMenu[] = {
		{"Player Commands", "Players", "who", [](int s) { StartPlayersFlow(s, true); }},
		{"Player Commands", "Ban", "ban", [](int s) { StartPunishFlow(s, "ban", "Ban", true, true); }},
		{"Player Commands", "Kick", "kick", [](int s) { StartPunishFlow(s, "kick", "Kick", false, true); }},
		{"Player Commands", "Slay", "slay", [](int s) { StartTargetOnlyFlow(s, "slay", "Slay", true, false, 0, true); }},
		{"Player Commands", "Gag / Mute", "gag", [](int s) { StartCommsFlow(s, true); }},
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
		for (int i = 0; i < static_cast<int>(sizeof(kAdminMenu) / sizeof(kAdminMenu[0])); i++)
		{
			const AdminMenuEntry &entry = kAdminMenu[i];
			// Offline bans can be switched off server-wide.
			if (!g_CS2ACommandSystem.CanRun(slot, entry.command) || (!strcmp(entry.command, "addban") && !g_CS2AConfig.general.addban))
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
			[](int s, int, const std::string &info) { kAdminMenu[atoi(info.c_str())].open(s); }, options);
	}

	// True when slot is a real player and the menu plugin can render a picker.
	bool MenuPickerAvailable(int slot)
	{
		return mmu::ValidSlot(slot) && g_AdminMenus.Available();
	}
} // namespace menuflow
