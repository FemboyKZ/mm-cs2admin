#include "admin_manager.h"
#include "utils/log.h"
#include "src/common.h"
#include "src/utils/replace_file.h"

#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <string>
#include <vector>

// BackupConfigs. The last complete DB admin load, used while the database is unreachable.
// One tab-separated record per line.
//   admin  <identity> <aid> <flags> <immunity> <name> [group...]
//   group  <name> <id> <flags> <immunity>
//   gover  <group> <override key> <allow|deny>
//   over   <override key> <flags>

static std::string BackupPath()
{
	char path[512];
	snprintf(path, sizeof(path), "%s/addons/cs2admin/admins_backup.txt", g_SMAPI->GetBaseDir());
	return path;
}

// Tabs and newlines are record syntax.
static std::string Field(const std::string &value)
{
	std::string out;
	out.reserve(value.size());
	for (char c : value)
	{
		out += (c == '\t' || c == '\n' || c == '\r') ? ' ' : c;
	}
	return out;
}

void CS2AAdminManager::SaveBackup() const
{
	CS2A_ReplaceFile(BackupPath(),
					 [this](std::ostream &file)
					 {
						 for (const auto &[name, group] : m_loadingGroups)
						 {
							 file << "group\t" << Field(name) << "\t" << group.id << "\t" << FlagsToString(group.flags) << "\t" << group.immunity
								  << "\n";
							 for (const auto &[key, rule] : group.overrides)
							 {
								 file << "gover\t" << Field(name) << "\t" << Field(key) << "\t" << (rule == Command_Allow ? "allow" : "deny") << "\n";
							 }
						 }

						 for (const auto &[key, flags] : m_loadingGlobalOverrides)
						 {
							 file << "over\t" << Field(key) << "\t" << FlagsToString(flags) << "\n";
						 }

						 for (const auto &[identity, admin] : m_loadingDbAdmins)
						 {
							 // Kept out of the file, so such an admin has no rights while the database is down.
							 if (!admin.password.empty())
							 {
								 continue;
							 }
							 file << "admin\t" << Field(identity) << "\t" << admin.adminId << "\t" << FlagsToString(admin.flags) << "\t"
								  << admin.immunity << "\t" << Field(admin.name);
							 for (const std::string &group : admin.groups)
							 {
								 file << "\t" << Field(group);
							 }
							 file << "\n";
						 }
					 });
}

bool CS2AAdminManager::LoadBackup()
{
	std::ifstream file(BackupPath());
	if (!file.is_open())
	{
		return false;
	}

	int admins = 0;
	std::string line;
	while (std::getline(file, line))
	{
		if (!line.empty() && line.back() == '\r')
		{
			line.pop_back();
		}

		// std::getline would leave out an empty last field, the flags of an override open to everyone.
		std::vector<std::string> fields;
		for (size_t start = 0; start != std::string::npos;)
		{
			const size_t end = line.find('\t', start);
			fields.push_back(line.substr(start, end - start));
			start = end == std::string::npos ? end : end + 1;
		}

		const std::string &kind = fields[0];
		if (kind == "group" && fields.size() >= 5)
		{
			AdminGroup group;
			group.name = fields[1];
			group.id = std::atoi(fields[2].c_str());
			group.flags = FlagsFromString(fields[3].c_str());
			group.immunity = std::atoi(fields[4].c_str());
			// Additive, like the DB load.
			auto [it, inserted] = m_loadingGroups.emplace(group.name, group);
			if (!inserted)
			{
				MergeInto(it->second, group);
				it->second.id = group.id;
			}
		}
		else if (kind == "gover" && fields.size() >= 4)
		{
			auto it = m_loadingGroups.find(fields[1]);
			if (it != m_loadingGroups.end())
			{
				it->second.overrides[fields[2]] = (fields[3] == "allow") ? Command_Allow : Command_Deny;
			}
		}
		else if (kind == "over" && fields.size() >= 3)
		{
			m_loadingGlobalOverrides[fields[1]] = FlagsFromString(fields[2].c_str());
		}
		else if (kind == "admin" && fields.size() >= 6)
		{
			AdminEntry entry;
			entry.identity = fields[1];
			entry.steamid64 = ParseSteamID64(entry.identity);
			entry.adminId = std::atoi(fields[2].c_str());
			entry.flags = FlagsFromString(fields[3].c_str());
			entry.immunity = std::atoi(fields[4].c_str());
			entry.name = fields[5];
			for (size_t i = 6; i < fields.size(); i++)
			{
				AddGroup(entry.groups, fields[i]);
			}
			if (!entry.identity.empty())
			{
				m_loadingDbAdmins[entry.identity] = entry;
				admins++;
			}
		}
		// From older builds. Loaded without its password, the admin would need none.
		else if (kind == "apass" && fields.size() >= 2 && m_loadingDbAdmins.erase(fields[1]))
		{
			admins--;
		}
	}

	MMU_LOG_INFO("Database unavailable, loaded %d admin(s) from the admin backup.\n", admins);
	return true;
}
