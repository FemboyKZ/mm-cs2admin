#ifndef _INCLUDE_CS2A_COMMAND_SYSTEM_H_
#define _INCLUDE_CS2A_COMMAND_SYSTEM_H_

#include "src/common.h"
#include "utils/command_args.h"
#include <string>
#include <vector>
#include <memory>
#include <functional>
#include <unordered_map>

// Callback type for chat commands.
// slot = player slot who typed the command.
// args = the key=value arguments after the command name.
// silent = true if command was prefixed with / (don't echo to chat).
typedef std::function<void(int slot, const mmu::Args &args, bool silent)> ChatCommandCallback;

class ConCommand;

class CS2ACommandSystem
{
public:
	// Register all built-in chat commands (ban, unban, mute, etc.)
	void RegisterBuiltinCommands();

	// Register a chat command (e.g., "ban", "mute").
	// Triggered by !ban, /ban, !mute, /mute etc. in chat.
	// group and defaultFlag feed CanPlayerUseCommand, which runs before the callback does.
	// Args that don't parse against `keys` get an error and `usage` instead of the callback.
	// A `hidden` command's line never reaches chat, for passwords.
	void RegisterCommand(const char *name, const char *group, uint32_t defaultFlag, mmu::ArgSpec keys, const char *usage,
						 ChatCommandCallback callback, bool hidden = false);

	// Register mm_ server console commands mirroring all chat commands.
	// Call once after RegisterBuiltinCommands().
	void RegisterConsoleCommands();

	// Ours steps aside while mm-cs2rockthevote is loaded, it has its own.
	void YieldMapsCommand(bool yield);

	// Unregister and delete all dynamically created ConCommand objects.
	// Must be called from CS2APlugin::Unload().
	void Shutdown();

	// Process a chat message. Called from the say/say_team hook.
	// Returns true if the message was a command (and was handled),
	// false if it's a normal chat message.
	// silent is set when the command used the silent prefix, so the chat line should be hidden.
	bool ProcessChatMessage(int slot, const char *message, bool teamOnly, bool &silent);

	// Run a chat command's handler from outside chat, like a menu flow ending in the command.
	// cmdName = command name without "mm_" prefix (e.g. "who").
	// slot = player slot (-1 for server console).
	void DispatchConsoleCommand(const char *cmdName, const mmu::Args &args, int slot);
	// The same with the args still text, like an mm_ console command's.
	void DispatchConsoleLine(const char *cmdName, const std::string &line, int slot);

	// Replies with the command's usage phrase.
	void ReplyUsage(int slot, const char *name) const;

	// The permission check dispatch makes. False for an unknown name.
	bool CanRun(int slot, const char *name) const;

	// SourceMod and SourceBans keep permanent bans to admins who may also unban.
	bool CanBanPermanently(int slot) const
	{
		return CanRun(slot, "unban");
	}

	// Hands the slot's next chat line to onText, like a typed ban reason.
	// "cancel" drops it and calls onCancel, commands still run, and it expires after a minute.
	void PromptText(int slot, std::function<void(int slot, const std::string &text)> onText, std::function<void(int slot)> onCancel = nullptr);
	// True when a waiting prompt took the line.
	bool ConsumePromptedText(int slot, const char *message);
	// See ICS2Admin::IsChatHidden.
	bool IsChatHidden(int slot);
	// Say post-hook.
	void EndSay(int slot);

private:
	bool PromptWaiting(int slot);
	bool m_sayHidden[MAXPLAYERS + 1] = {};

	struct Prompt
	{
		uint64_t steamid64 = 0; // so a prompt never passes to the slot's next player
		double expires = 0.0;
		std::function<void(int, const std::string &)> onText;
		std::function<void(int)> onCancel;
	};

	Prompt m_prompts[MAXPLAYERS + 1];

	struct Command
	{
		const char *group;
		uint32_t defaultFlag;
		mmu::ArgSpec keys;
		const char *usage;
		ChatCommandCallback callback;
		bool hidden;
	};

	bool CanUse(int slot, const std::string &name, const Command &command) const;

	// Left out of dispatch and listings, like mm_maps while it is yielded.
	bool Hidden(const std::string &name) const
	{
		return m_mapsYielded && name == "maps";
	}

	// Replies with the permission error instead of calling back when the caller may not use it.
	void Run(const std::string &name, const Command &command, int slot, const mmu::Args &args, bool silent);
	// Run, or the parse error and usage.
	void ParseAndRun(const std::string &name, const Command &command, int slot, const std::string &line, bool silent);

	std::unordered_map<std::string, Command> m_commands;

	// Dynamically allocated ConCommand objects for mm_ console commands.
	// Stored as raw pointers with persistent name/desc strings.
	struct ConsoleCmd
	{
		std::string name; // "mm_ban", "mm_who", etc.
		std::string desc; // description string
		ConCommand *cmd = nullptr;
	};

	std::vector<ConsoleCmd> m_consoleCommands;
	bool m_mapsYielded = false;
};

extern CS2ACommandSystem g_CS2ACommandSystem;

#endif // _INCLUDE_CS2A_COMMAND_SYSTEM_H_
