#include "admin_manager.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/common.h"
#include "utils/kv_parser.h"

#include <fstream>
#include <sstream>
#include <vector>
#include <cctype>
#include <cstdio>
#include <cstdlib>

// Blanks out /* */ blocks, which the line-based loader below would read as live config.
static bool OpenConfig(const char *path, std::istringstream &out)
{
	std::ifstream file(path);
	if (!file.is_open())
	{
		return false;
	}

	std::string text((std::istreambuf_iterator<char>(file)), std::istreambuf_iterator<char>());
	bool inQuote = false;
	bool inLineComment = false;
	bool inBlock = false;
	for (size_t i = 0; i < text.size(); i++)
	{
		const char c = text[i];
		const char next = i + 1 < text.size() ? text[i + 1] : '\0';
		if (c == '\n')
		{
			inQuote = false;
			inLineComment = false;
		}
		else if (inBlock)
		{
			text[i] = ' ';
			if (c == '*' && next == '/')
			{
				text[++i] = ' ';
				inBlock = false;
			}
		}
		else if (inLineComment)
		{
			continue;
		}
		else if (c == '"')
		{
			inQuote = !inQuote;
		}
		else if (!inQuote && c == '/' && next == '/')
		{
			inLineComment = true;
		}
		else if (!inQuote && c == '/' && next == '*')
		{
			text[i] = text[i + 1] = ' ';
			i++;
			inBlock = true;
		}
	}

	out.str(text);
	return true;
}

namespace
{
	// A tree, since kv::ParseSection names only the innermost section and group overrides need their group's.
	struct KvNode
	{
		std::string key;
		std::string value;
		bool section = false;
		std::vector<KvNode> children;
	};

	void ReadChildren(std::istream &in, std::vector<KvNode> &out)
	{
		kv::Token tok = kv::NextToken(in);
		while (tok.kind != kv::TokenType::EndOfFile && tok.kind != kv::TokenType::CloseBrace)
		{
			if (tok.kind != kv::TokenType::String)
			{
				tok = kv::NextToken(in);
				continue;
			}
			KvNode node;
			node.key = tok.value;
			kv::Token next = kv::NextToken(in);
			if (next.kind == kv::TokenType::OpenBrace)
			{
				node.section = true;
				ReadChildren(in, node.children);
			}
			else if (next.kind == kv::TokenType::String)
			{
				node.value = next.value;
			}
			else
			{
				// Dropped rather than read as "", which would open an override to everyone.
				MMU_LOG_WARN("Config: \"%s\" has no value.\n", node.key.c_str());
				tok = next;
				continue;
			}
			out.push_back(std::move(node));
			tok = kv::NextToken(in);
		}
	}

	bool LoadEntries(const char *path, std::vector<KvNode> &entries)
	{
		std::ifstream file(path);
		if (!file.is_open())
		{
			return false;
		}
		std::vector<KvNode> roots;
		ReadChildren(file, roots);
		for (KvNode &root : roots)
		{
			for (KvNode &child : root.children)
			{
				entries.push_back(std::move(child));
			}
		}
		return true;
	}

	std::string ConfigPath(const char *file)
	{
		char path[512];
		snprintf(path, sizeof(path), "%s/cfg/cs2admin/%s", g_SMAPI->GetBaseDir(), file);
		return path;
	}
} // namespace

// "Admins" { "AdminName" { "identity" "STEAM_0:1:12345" "flags" "abcde" "immunity" "100" "group" "Full Admin" "password" "..." } }
void CS2AAdminManager::LoadFlatFileAdmins()
{
	m_flatFileAdmins.clear();

	const std::string path = ConfigPath("admins.cfg");
	std::vector<KvNode> entries;
	if (!LoadEntries(path.c_str(), entries))
	{
		MMU_LOG_INFO("No flat-file admins found at %s (this is normal if you only use DB admins).\n", path.c_str());
		return;
	}

	for (const KvNode &node : entries)
	{
		if (!node.section)
		{
			continue;
		}
		AdminEntry entry;
		for (const KvNode &kvp : node.children)
		{
			const std::string key = str::ToLower(kvp.key);
			// Not "auth", SourceMod's key for the method.
			if (key == "identity" || key == "steam")
			{
				entry.identity = kvp.value;
			}
			else if (key == "flags")
			{
				entry.flags = FlagsFromString(kvp.value.c_str());
			}
			else if (key == "immunity")
			{
				entry.immunity = std::atoi(kvp.value.c_str());
			}
			else if (key == "group")
			{
				AddGroup(entry.groups, kvp.value);
			}
			else if (key == "password")
			{
				entry.password = kvp.value;
			}
		}

		std::string normalized = NormalizeAuthId(entry.identity);
		if (normalized.empty())
		{
			continue;
		}
		entry.identity = normalized;
		entry.steamid64 = ParseSteamID64(normalized);
		entry.name = node.key;
		entry.fromDatabase = false;
		m_flatFileAdmins[normalized] = entry;
	}

	MMU_LOG_INFO("Loaded %zu admin(s) from flat file.\n", m_flatFileAdmins.size());
}

// Load SM-compatible admins_simple.ini
// Format (one admin per line):
//   "STEAM_0:1:12345" "abcde"               // flags only
//   "STEAM_0:1:12345" "99:abcde"            // immunity:flags, the form SourceMod uses
//   "STEAM_0:1:12345" "99:@group"           // immunity:group (inherit flags from group)
//   "STEAM_0:1:12345" "abcde" "secret"      // third token is the password, as in SourceMod
//   "STEAM_0:1:12345" "abcde" "99"          // a numeric third token is read as immunity instead
void CS2AAdminManager::LoadSimpleAdmins()
{
	char path[512];
	snprintf(path, sizeof(path), "%s/cfg/cs2admin/admins_simple.ini", g_SMAPI->GetBaseDir());

	std::istringstream file;
	if (!OpenConfig(path, file))
	{
		return;
	}

	std::string line;
	int count = 0;

	while (std::getline(file, line))
	{
		size_t start = line.find_first_not_of(" \t\r\n");
		if (start == std::string::npos)
		{
			continue;
		}
		line = line.substr(start);

		if (line.empty() || line[0] == '/' || line[0] == ';' || line[0] == '#')
		{
			continue;
		}

		// A CR from a Windows-edited file or a trailing comment would otherwise be read as the password token.
		line.erase(line.find_last_not_of(" \t\r\n") + 1);

		std::vector<std::string> tokens;
		size_t pos = 0;
		while (pos < line.size() && tokens.size() < 4)
		{
			while (pos < line.size() && (line[pos] == ' ' || line[pos] == '\t'))
			{
				pos++;
			}
			if (pos >= line.size() || line[pos] == ';' || line.compare(pos, 2, "//") == 0)
			{
				break;
			}

			if (line[pos] == '"')
			{
				pos++; // skip opening quote
				size_t qstart = pos;
				while (pos < line.size() && line[pos] != '"')
				{
					pos++;
				}
				tokens.push_back(line.substr(qstart, pos - qstart));
				if (pos < line.size())
				{
					pos++; // skip closing quote
				}
			}
			else
			{
				size_t tstart = pos;
				while (pos < line.size() && line[pos] != ' ' && line[pos] != '\t')
				{
					pos++;
				}
				tokens.push_back(line.substr(tstart, pos - tstart));
			}
		}

		if (tokens.empty())
		{
			continue;
		}

		// Token 0: identity (SteamID)
		std::string identity = tokens[0];
		std::string normalized = NormalizeAuthId(identity);
		if (normalized.empty())
		{
			continue;
		}

		AdminEntry entry;
		entry.identity = normalized;
		entry.steamid64 = ParseSteamID64(normalized);
		entry.fromDatabase = false;

		if (tokens.size() >= 2)
		{
			const std::string &flagToken = tokens[1];

			// Check for "@GroupName" format (pure group reference)
			if (!flagToken.empty() && flagToken[0] == '@')
			{
				AddGroup(entry.groups, flagToken.substr(1));
			}
			// Check if it's "immunity:flags" or "immunity:@group" format
			else
			{
				size_t colonPos = flagToken.find(':');
				if (colonPos != std::string::npos)
				{
					// Everything before colon could be immunity or flags
					std::string before = flagToken.substr(0, colonPos);
					std::string after = flagToken.substr(colonPos + 1);

					// If 'before' is all digits, it's immunity; otherwise flags
					bool allDigits = !before.empty();
					for (char c : before)
					{
						if (!std::isdigit(static_cast<unsigned char>(c)))
						{
							allDigits = false;
							break;
						}
					}

					if (allDigits)
					{
						entry.immunity = std::atoi(before.c_str());
					}
					else
					{
						entry.flags = FlagsFromString(before.c_str());
					}

					// After colon: '@' prefix means group, otherwise it's flags
					if (!after.empty() && after[0] == '@')
					{
						AddGroup(entry.groups, after.substr(1));
					}
					else if (!after.empty())
					{
						entry.flags |= FlagsFromString(after.c_str());
					}
				}
				else
				{
					entry.flags = FlagsFromString(flagToken.c_str());
				}
			}
		}

		// Token 2 is the password in SourceMod's own format, where immunity rides along in the flags token.
		// A numeric one is taken as immunity instead, so our documented three-token form still works.
		if (tokens.size() >= 3)
		{
			bool allDigits = !tokens[2].empty();
			for (char c : tokens[2])
			{
				if (!std::isdigit(static_cast<unsigned char>(c)))
				{
					allDigits = false;
					break;
				}
			}

			if (allDigits)
			{
				if (entry.groups.empty())
				{
					entry.immunity = std::atoi(tokens[2].c_str());
				}
			}
			else
			{
				entry.password = tokens[2];
			}
		}

		// Merge with existing flat-file entry (additive)
		auto existing = m_flatFileAdmins.find(normalized);
		if (existing != m_flatFileAdmins.end())
		{
			existing->second.flags |= entry.flags;
			if (!entry.password.empty())
			{
				existing->second.password = entry.password;
			}
			if (entry.immunity > existing->second.immunity)
			{
				existing->second.immunity = entry.immunity;
			}
			for (const std::string &groupName : entry.groups)
			{
				AddGroup(existing->second.groups, groupName);
			}
		}
		else
		{
			m_flatFileAdmins[normalized] = entry;
		}

		count++;
	}

	if (count > 0)
	{
		MMU_LOG_INFO("Loaded %d admin(s) from admins_simple.ini.\n", count);
	}
}

// "Groups" { "Full Admins" { "flags" "abcde" "immunity" "99" "Overrides" { "sm_ban" "allow" "@basebans" "deny" } } }
void CS2AAdminManager::LoadFlatFileGroups()
{
	std::vector<KvNode> entries;
	if (!LoadEntries(ConfigPath("admin_groups.cfg").c_str(), entries))
	{
		return;
	}

	int count = 0;
	for (const KvNode &node : entries)
	{
		if (!node.section || node.key.empty())
		{
			continue;
		}
		AdminGroup group;
		group.name = node.key;
		for (const KvNode &kvp : node.children)
		{
			const std::string key = str::ToLower(kvp.key);
			if (key == "flags")
			{
				group.flags = FlagsFromString(kvp.value.c_str());
			}
			else if (key == "immunity")
			{
				group.immunity = std::atoi(kvp.value.c_str());
			}
			else if (key == "overrides" && kvp.section)
			{
				for (const KvNode &ov : kvp.children)
				{
					if (ov.key.empty() || ov.value.empty())
					{
						continue;
					}
					OverrideRule rule = str::ToLower(ov.value) == "allow" ? Command_Allow : Command_Deny;
					group.overrides[ov.key[0] == '@' ? GroupOverrideKey(ov.key.substr(1)) : CommandOverrideKey(ov.key)] = rule;
				}
			}
		}

		count++;
		auto it = m_loadingGroups.find(group.name);
		if (it == m_loadingGroups.end())
		{
			m_loadingGroups[group.name] = group;
			continue;
		}
		// Merge: flat-file flags additive, immunity takes max
		it->second.flags |= group.flags;
		if (group.immunity > it->second.immunity)
		{
			it->second.immunity = group.immunity;
		}
		// Merge overrides (flat-file overrides don't clobber DB ones)
		for (const auto &ov : group.overrides)
		{
			it->second.overrides.insert(ov);
		}
	}

	if (count > 0)
	{
		MMU_LOG_INFO("Loaded %d group(s) from admin_groups.cfg.\n", count);
	}
}

// "Overrides" { "sm_kick" "c" "@basebans" "d" "sm_ban" { "type" "command" "flag" "d" } }
// Empty flags open the command to everyone.
void CS2AAdminManager::LoadFlatFileOverrides()
{
	std::vector<KvNode> entries;
	if (!LoadEntries(ConfigPath("admin_overrides.cfg").c_str(), entries))
	{
		return;
	}

	int count = 0;
	for (const KvNode &node : entries)
	{
		if (node.key.empty())
		{
			continue;
		}
		bool group = node.key[0] == '@';
		std::string name = group ? node.key.substr(1) : node.key;
		std::string flags = node.value;
		if (node.section)
		{
			bool hasFlag = false;
			for (const KvNode &kvp : node.children)
			{
				const std::string key = str::ToLower(kvp.key);
				if (key == "type")
				{
					group = str::ToLower(kvp.value) == "group";
				}
				else if (key == "flag" || key == "flags")
				{
					flags = kvp.value;
					hasFlag = true;
				}
			}
			if (!hasFlag)
			{
				continue;
			}
			name = node.key;
		}

		// First entry for a key wins. The DB load ran before and its entries stay.
		if (m_loadingGlobalOverrides.emplace(group ? GroupOverrideKey(name) : CommandOverrideKey(name), FlagsFromString(flags.c_str())).second)
		{
			count++;
		}
	}

	if (count > 0)
	{
		MMU_LOG_INFO("Loaded %d global override(s) from admin_overrides.cfg.\n", count);
	}
}
