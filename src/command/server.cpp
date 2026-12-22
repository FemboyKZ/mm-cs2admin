#include "util.h"
#include "rcon.h"

#include "src/admin/manager.h"
#include "src/lang/translations.h"
#include "src/map/manager.h"
#include "src/menu/admin.h"
#include "src/db/sourcebans.h"
#include "src/player/manager.h"
#include "src/discord/notify.h"
#include "src/chat/print.h"

#include <tier0/icvar.h>

#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <system_error>

using namespace cmdutil;
using namespace menuflow;

// Strip characters that could be interpreted as command separators by the engine.
static std::string SanitizeForServerCommand(const std::string &input)
{
	std::string result;
	result.reserve(input.size());
	for (char c : input)
	{
		if (c != ';' && c != '\n' && c != '\r' && c != '"')
		{
			result += c;
		}
	}
	return result;
}

static void AnnounceMapChange(int slot, const std::string &map)
{
	CS2A_ChatToAllEach([&](int s)
					   { CS2A_PrintToChatT(s, "%s changed map to %s.\n", g_CS2APlayerManager.GetAdminName(slot, s).c_str(), map.c_str()); });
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

void RegisterServerCommands(CS2ACommandSystem &commands)
{
	// !admin - Admin menu
	commands.RegisterCommand("admin", "adminmenu", CS2ADMIN_FLAG_GENERIC, {}, "",
							 [](int slot, const mmu::Args &args)
							 {
								 if (!MenuPickerAvailable(slot))
								 {
									 CS2A_ReplyToCommandT(slot, "The admin menu needs the mm-cs2menus plugin.\n");
									 return;
								 }
								 StartAdminMenu(slot);
							 });

	// !who [target] - List online admins, or one player's admin info
	commands.RegisterCommand("who", "basecommands", CS2ADMIN_FLAG_GENERIC, kTargetKey, "Usage: !who [target]\n",
							 [](int slot, const mmu::Args &args)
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

								 CS2A_ReplyToCommandT(slot, "Online Admins:\n");
								 int count = 0;

								 for (int i = 0; i < MAXPLAYERS; i++)
								 {
									 PlayerInfo *p = g_CS2APlayerManager.Get(i);
									 if (!p || p->fakePlayer)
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

	// !reloadadmins - Rebuild the admin cache
	commands.RegisterCommand("reloadadmins", "basecommands", CS2ADMIN_FLAG_BAN, {}, "",
							 [](int slot, const mmu::Args &args)
							 {
								 g_CS2AAdminManager.ReloadAdmins();
								 CS2A_ReplyToCommandT(slot, "Reloading admins.\n");
								 CS2A_LogAction(slot, "Reloaded admins");
							 });

	// !execcfg [file] - Execute a config under cfg/
	commands.RegisterCommand("execcfg", "basecommands", CS2ADMIN_FLAG_CONFIG, {{{"file"}}, "file"}, "Usage: !execcfg [file]\n",
							 [](int slot, const mmu::Args &args)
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
								 std::string file = *args.Get("file");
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
								 const std::string cfgDir = CS2A_GamePath("cfg/");
								 // Not an open, which works on a folder on Linux.
								 auto exists = [&cfgDir](const std::string &name)
								 {
									 std::error_code ec;
									 return std::filesystem::is_regular_file(cfgDir + name, ec);
								 };
								 if (!exists(file) && exists(file + ".cfg"))
								 {
									 file += ".cfg";
								 }
								 // exec only reports to the server console.
								 if (!exists(file))
								 {
									 CS2A_ReplyToCommandT(slot, "Config not found: %s\n", file.c_str());
									 return;
								 }
								 g_pEngine->ServerCommand(("exec " + file + "\n").c_str());
								 CS2A_ReplyToCommandT(slot, "Executed config %s.\n", file.c_str());
								 CS2A_LogAction(slot, ("Executed config " + file).c_str());
								 g_CS2ADiscord.NotifyOnText(slot, "Exec Config", file.c_str(), nullptr, -1, nullptr, CS2ADiscord::kColorInfo);
							 });

	// !rcon <command> - Execute a server console command
	commands.RegisterCommand(
		"rcon", "basecommands", CS2ADMIN_FLAG_RCON, {{{"command"}}, "command", true}, "Usage: !rcon <command>\n",
		[](int slot, const mmu::Args &args)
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
			if (!CS2A_RunRcon(slot, cmd, logged, output))
			{
				return;
			}
			CS2A_LogAction(slot, (std::string("RCON: ") + logged).c_str());
			g_CS2ADiscord.NotifyOnText(slot, "RCON", logged.c_str(), nullptr, -1, output.empty() ? nullptr : output.c_str(), CS2ADiscord::kColorInfo);
		},
		true);

	// !map <mapname|workshopid|url> - Change the current map
	commands.RegisterCommand("map", "basecommands", CS2ADMIN_FLAG_CHANGEMAP, {{{"map"}}, "map"}, "Usage: !map <mapname|workshopid|url>\n",
							 [](int slot, const mmu::Args &args)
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
								 size_t idParam = map.find("id=");
								 if (idParam >= 3 && idParam != std::string::npos && map.compare(idParam - 3, 6, "appid=") == 0)
								 {
									 idParam = map.find("id=", idParam + 3);
								 }
								 if (idParam != std::string::npos)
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
									 CS2A_ReplyToCommand(slot, "%s\n", error.c_str());
									 return;
								 }

								 if (!g_CS2AMapManager.ChangeMap(slot, target, error))
								 {
									 CS2A_ReplyToCommand(slot, "%s\n", error.c_str());
									 return;
								 }
								 map = target.Label().empty() ? target.workshopId : target.Label();

								 // A workshop map still to be looked up and downloaded announces itself, and can still be turned down.
								 const bool pending = g_CS2AMapManager.IsChangePending();
								 if (!pending)
								 {
									 // A pending one cancels the vote from CS2AMapManager::Tick, once Steam confirms the map.
									 g_CS2AMapManager.CancelRtvVote();
									 AnnounceMapChange(slot, map);
								 }
								 CS2A_LogAction(slot, (std::string(pending ? "Requested map change to " : "Changed map to ") + map).c_str());
								 g_CS2ADiscord.NotifyOnText(slot, pending ? "Map Change Requested" : "Map Change", map.c_str(), nullptr, -1, nullptr,
															CS2ADiscord::kColorInfo);
							 });

	// !maps [page] - List available maps from maplist
	commands.RegisterCommand("maps", "basecommands", CS2ADMIN_FLAG_CHANGEMAP, {{{"page"}}, "page"}, "Usage: !maps [page]\n",
							 [](int slot, const mmu::Args &args)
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
	commands.RegisterCommand("entfire", "cs2admin", CS2ADMIN_FLAG_CHEATS, {{{"entity"}, {"input"}, {"value"}}, "entity"},
							 "Usage: !entfire <entity> input=<input> [value=<value>]\n",
							 [](int slot, const mmu::Args &args)
							 {
								 if (!args.Has("entity") || !args.Has("input"))
								 {
									 g_CS2ACommandSystem.ReplyUsage(slot, "entfire");
									 return;
								 }
								 const ConCommandRef entFire("ent_fire");
								 if (RefuseCheat(slot, "ent_fire", entFire.IsValidRef() && entFire.IsFlagSet(FCVAR_CHEAT)))
								 {
									 return;
								 }
								 const std::string &entity = *args.Get("entity");
								 const std::string &input = *args.Get("input");
								 const std::string value = args.GetOr("value", "");

								 // Build the ent_fire command with sanitized args
								 std::string cmd = "ent_fire";
								 for (const std::string &arg : {entity, input, value})
								 {
									 cmd += arg.empty() ? "" : " \"" + SanitizeForServerCommand(arg) + "\"";
								 }
								 g_pEngine->ServerCommand((cmd + "\n").c_str());

								 CS2A_ReplyToCommandT(slot, "Sent to the server: %s %s%s\n", entity.c_str(), input.c_str(),
													  value.empty() ? "" : (" " + value).c_str());
								 CS2A_LogAction(slot, (std::string("EntFire: ") + cmd).c_str());
								 g_CS2ADiscord.NotifyOnText(slot, "EntFire", cmd.c_str(), nullptr, -1, nullptr, CS2ADiscord::kColorInfo);
							 });
}
