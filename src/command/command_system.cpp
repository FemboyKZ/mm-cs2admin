#include "command_system.h"
#include "command_util.h"

#include "utils/chat_command.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/admin/admin_manager.h"
#include "src/config/config.h"
#include "src/lang/translations.h"
#include "src/player/player_manager.h"
#include "src/utils/print_utils.h"

#include <tier0/icvar.h>

#include <algorithm>
#include <cstdlib>

using namespace cmdutil;

CS2ACommandSystem g_CS2ACommandSystem;

void CS2ACommandSystem::RegisterCommand(const char *name, const char *group, uint32_t defaultFlag, mmu::ArgSpec keys, const char *usage,
										ChatCommandCallback callback, bool hidden)
{
	std::string lower = str::ToLower(name);
	m_commands[lower] = {group, defaultFlag, std::move(keys), usage, std::move(callback), hidden};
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

void CS2ACommandSystem::Run(const std::string &name, const Command &command, int slot, const mmu::Args &args)
{
	if (!CanUse(slot, name, command))
	{
		CS2A_ReplyToCommandT(slot, "You do not have permission to use this command.\n");
		return;
	}
	command.callback(slot, args);
}

void CS2ACommandSystem::ParseAndRun(const std::string &name, const Command &command, int slot, const std::string &line)
{
	mmu::Args args;
	std::string what;
	// Nothing to get wrong for a command without keys, so extra words are ignored like before.
	const mmu::ArgError error = command.keys.keys.empty() ? mmu::ArgError::None : mmu::ParseArgs(line, command.keys, args, &what);
	if (error == mmu::ArgError::None)
	{
		Run(name, command, slot, args);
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

bool CS2ACommandSystem::IsCommandLine(const std::string &message) const
{
	mmu::ChatCommand cmd;
	if (!mmu::ParseChatCommand(message, g_CS2AConfig.general.commandPrefix, g_CS2AConfig.general.silentCommandPrefix, cmd))
	{
		return false;
	}
	auto it = m_commands.find(cmd.name);
	return it != m_commands.end() && !Yielded(it->first);
}

CS2ACommandSystem::ChatLine CS2ACommandSystem::ProcessChatMessage(int slot, const std::string &message)
{
	mmu::ChatCommand cmd;
	if (!mmu::ParseChatCommand(message, g_CS2AConfig.general.commandPrefix, g_CS2AConfig.general.silentCommandPrefix, cmd))
	{
		return ChatLine::Visible;
	}

	auto it = m_commands.find(cmd.name);
	if (it == m_commands.end() || Yielded(it->first))
	{
		return ChatLine::Visible;
	}

	const bool hidden = it->second.hidden;
	ParseAndRun(it->first, it->second, slot, cmd.argLine);
	return hidden ? ChatLine::Hidden : cmd.silent ? ChatLine::Silent : ChatLine::Visible;
}

void CS2ACommandSystem::RegisterBuiltinCommands()
{
	RegisterBanCommands(*this);
	RegisterCommCommands(*this);
	RegisterPlayerCommands(*this);
	RegisterServerCommands(*this);
	RegisterSelfCommands(*this);

	// !adminhelp [page] - List all available commands
	RegisterCommand("adminhelp", "cs2admin", CS2ADMIN_FLAG_NONE, {{{"page"}}, "page"}, "Usage: !adminhelp [page]\n",
					[this](int slot, const mmu::Args &args)
					{
						int page = std::atoi(args.GetOr("page", "1").c_str());

						std::vector<std::string> cmds;
						cmds.reserve(m_commands.size());
						for (const auto &pair : m_commands)
						{
							if (!Yielded(pair.first) && CanUse(slot, pair.first, pair.second))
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
	RegisterCommand("find", "cs2admin", CS2ADMIN_FLAG_NONE, {{{"text"}}, "text"}, "Usage: !find <text>\n",
					[this](int slot, const mmu::Args &args)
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
							if (pair.first.find(search) != std::string::npos && !Yielded(pair.first) && CanUse(slot, pair.first, pair.second))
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
}

// Single static callback for all dynamically registered mm_ console commands.
// Extracts command name, strips "mm_" prefix, and dispatches to the chat command handler.
static void ConsoleCommandCallback(const CCommandContext &context, const CCommand &args)
{
	if (args.ArgC() < 1)
	{
		return;
	}

	std::string cmdName = str::ToLower(args[0]); // e.g. "mm_who"

	// Strip "mm_" prefix
	if (cmdName.rfind("mm_", 0) == 0)
	{
		cmdName.erase(0, 3);
	}

	const int slot = context.GetPlayerSlot().Get();
	const PlayerInfo *caller = g_CS2APlayerManager.Get(slot);
	// Not put in server yet, as in the say hook.
	if (slot >= 0 && (!caller || !caller->inGame))
	{
		return;
	}

	// Not args[i], the engine tokenizer would cut a SteamID apart at its colons.
	g_CS2ACommandSystem.DispatchConsoleLine(cmdName.c_str(), args.ArgS(), slot);
}

void CS2ACommandSystem::DispatchConsoleCommand(const char *cmdName, const mmu::Args &args, int slot)
{
	auto it = m_commands.find(str::ToLower(cmdName));
	if (it == m_commands.end())
	{
		MMU_LOG_INFO("Unknown command: %s\n", cmdName);
		return;
	}
	Run(it->first, it->second, slot, args);
}

void CS2ACommandSystem::DispatchConsoleLine(const char *cmdName, const std::string &line, int slot)
{
	auto it = m_commands.find(str::ToLower(cmdName));
	if (it == m_commands.end())
	{
		MMU_LOG_INFO("Unknown command: %s\n", cmdName);
		return;
	}
	ParseAndRun(it->first, it->second, slot, line);
}

// Keeps pointers into both strings.
static ConCommand *NewConsoleCommand(const std::string &name, const std::string &desc)
{
	return new ConCommand(name.c_str(), ConsoleCommandCallback, desc.c_str(), FCVAR_CLIENT_CAN_EXECUTE);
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
		entry.cmd = NewConsoleCommand(entry.name, entry.desc);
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
			entry.cmd = NewConsoleCommand(entry.name, entry.desc);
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
