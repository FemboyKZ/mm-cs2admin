#include "rcon.h"
#include "util.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/chat/print.h"

#include "tier0/logging.h"
#include <tier0/icvar.h>

#include <cstring>
#include <thread>

namespace
{
	class CCaptureLoggingListener : public ILoggingListener
	{
	public:
		void Log(const LoggingContext_t * /*pContext*/, const tchar *pMessage) override
		{
			// Worker threads log through here too.
			if (std::this_thread::get_id() != m_thread || !pMessage || !*pMessage)
			{
				return;
			}
			// Cap to avoid runaway growth from a chatty command.
			if (m_buffer.size() >= kMaxBytes)
			{
				m_truncated = true;
				return;
			}
			size_t remaining = kMaxBytes - m_buffer.size();
			size_t len = strlen(pMessage);
			if (len > remaining)
			{
				m_buffer.append(pMessage, remaining);
				m_truncated = true;
			}
			else
			{
				m_buffer.append(pMessage, len);
			}
		}

		const std::string &Buffer() const
		{
			return m_buffer;
		}

		bool Truncated() const
		{
			return m_truncated;
		}

	private:
		static constexpr size_t kMaxBytes = 8192;
		const std::thread::id m_thread = std::this_thread::get_id();
		std::string m_buffer;
		bool m_truncated = false;
	};
} // namespace

// Send captured spew text back to the player's console, line by line.
static void ReplyConsoleOutput(int slot, const std::string &text, bool truncated)
{
	// The server console has printed it already.
	if (slot < 0)
	{
		return;
	}
	if (text.empty())
	{
		CS2A_ReplyToCommandT(slot, "(no output)\n");
		return;
	}

	const size_t kMaxLines = 40;
	size_t printed = 0;
	size_t pos = 0;
	bool tooMany = false;
	while (pos < text.size())
	{
		size_t nl = text.find('\n', pos);
		std::string line = (nl == std::string::npos) ? text.substr(pos) : text.substr(pos, nl - pos);
		if (!line.empty() && line.back() == '\r')
		{
			line.pop_back();
		}
		if (!line.empty())
		{
			if (printed >= kMaxLines)
			{
				tooMany = true;
				break;
			}
			CS2A_PrintToClient(slot, "%s\n", line.c_str());
			printed++;
		}
		if (nl == std::string::npos)
		{
			break;
		}
		pos = nl + 1;
	}

	if (tooMany)
	{
		CS2A_PrintToClientT(slot, "[output truncated: too many lines]\n");
	}
	else if (truncated)
	{
		CS2A_PrintToClientT(slot, "[output truncated]\n");
	}
}

// A password or token typed into !rcon would otherwise be stored in the log table and posted to Discord.
static bool RconTextIsSecret(const std::string &cmd)
{
	const std::string lower = str::ToLower(cmd);
	for (const char *word : {"password", "secret", "token", "setsteamaccount"})
	{
		if (lower.find(word) != std::string::npos)
		{
			return true;
		}
	}

	// Whatever else the engine marks as not to be shown.
	for (size_t pos = 0; pos < cmd.size();)
	{
		size_t end = cmd.find_first_of(" \t;\"", pos);
		if (end == std::string::npos)
		{
			end = cmd.size();
		}
		if (end > pos)
		{
			ConVarRefAbstract cvar(cmd.substr(pos, end - pos).c_str());
			if (cvar.IsConVarDataValid() && cvar.IsFlagSet(FCVAR_PROTECTED))
			{
				return true;
			}
		}
		pos = end + 1;
	}
	return false;
}

// Metamod unloads on the spot, under the !rcon callback still running.
static bool RconUnloadsPlugins(const CCommand &cc)
{
	if (cc.ArgC() < 2 || str::ToLower(cc.Arg(0)) != "meta")
	{
		return false;
	}
	const std::string sub = str::ToLower(cc.Arg(1));
	return sub == "unload" || sub == "force_unload" || sub == "clear" || sub == "refresh";
}

bool CS2A_RunRcon(int slot, const std::string &cmd, std::string &logged, std::string &output)
{
	// Tokenize and dispatch synchronously so we can capture the command's console output via a temporary logging listener and reply with it.
	CCommand cc;
	bool dispatched = false;
	std::string cvarLine;
	CCaptureLoggingListener listener;

	// Plugin unloads and ';' lines, which only the command buffer splits, take the queued fallback below.
	if (cmd.find(';') == std::string::npos && cc.Tokenize(cmd.c_str()) && cc.ArgC() > 0 && !RconUnloadsPlugins(cc))
	{
		const char *name = cc.Arg(0);
		ConCommandRef cmdRef(name);
		if (cmdRef.IsValidRef() && cmdutil::RefuseCheat(slot, name, cmdRef.IsFlagSet(FCVAR_CHEAT)))
		{
			return false;
		}
		if (cmdRef.IsValidRef() && g_pICvar)
		{
			CCommandContext ctx(CT_NO_TARGET, CPlayerSlot(-1));
			LoggingSystem_RegisterLoggingListener(&listener);
			g_pICvar->DispatchConCommand(cmdRef, ctx, cc);
			LoggingSystem_UnregisterLoggingListener(&listener);
			dispatched = true;
		}
		else
		{
			// Not a ConCommand; try ConVar (e.g. "tv_record_immediate" prints value, "mp_friendlyfire 1" sets value).
			ConVarRefAbstract cvar(name);
			if (cvar.IsConVarDataValid())
			{
				if (cc.ArgC() >= 2)
				{
					if (cmdutil::RefuseCheat(slot, cvar.GetName(), cvar.IsFlagSet(FCVAR_CHEAT)))
					{
						return false;
					}
					// The whole rest of the line, as the console sets it.
					std::string value = str::Trim(cc.ArgS());
					if (value.size() >= 2 && value.front() == '"' && value.back() == '"')
					{
						value = value.substr(1, value.size() - 2);
					}
					LoggingSystem_RegisterLoggingListener(&listener);
					cvar.SetString(value.c_str());
					LoggingSystem_UnregisterLoggingListener(&listener);
				}
				CUtlString cur = cvar.GetString();
				cvarLine = str::Format("%s = %s\n", cvar.GetName(), cur.Get());
				CS2A_ReplyToCommand(slot, "%s", cvarLine.c_str());
				if (!listener.Buffer().empty())
				{
					ReplyConsoleOutput(slot, listener.Buffer(), listener.Truncated());
				}
			}
		}
	}

	if (dispatched)
	{
		CS2A_ReplyToCommandT(slot, "Executed: %s, check console for output.\n", cmd.c_str());
		ReplyConsoleOutput(slot, listener.Buffer(), listener.Truncated());
	}
	else if (cvarLine.empty())
	{
		// Fallback: queue via engine. Output cannot be captured because the command is executed at the next frame boundary.
		std::string queued = cmd + "\n";
		g_pEngine->ServerCommand(queued.c_str());
		CS2A_ReplyToCommandT(slot, "Queued: %s\n", cmd.c_str());
	}

	const bool secret = RconTextIsSecret(cmd);
	logged = secret ? cmd.substr(0, cmd.find_first_of(" \t;\"")) + " [redacted]" : cmd;
	output = secret ? std::string() : cvarLine + listener.Buffer();
	return true;
}
