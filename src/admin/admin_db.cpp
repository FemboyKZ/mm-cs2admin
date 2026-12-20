#include "admin_manager.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/config/config.h"
#include "src/db/database.h"

#include "interfaces/sql_mm/sql_mm.h"

#include <cstring>
#include <cstdio>

void CS2AAdminManager::RunLoadQuery(uint32_t generation, const char *query, const char *what, std::function<void(ISQLQuery *)> readRows,
									std::function<void()> onComplete)
{
	g_CS2ADatabase.Query(query,
						 [this, generation, what, readRows, onComplete](ISQLQuery *result)
						 {
							 // An abandoned reload chain must not write into the staging set a newer one is filling.
							 if (generation != m_reloadGeneration)
							 {
								 return;
							 }

							 if (result && result->GetResultSet())
							 {
								 readRows(result);
							 }
							 else
							 {
								 if (!result)
								 {
									 MMU_LOG_WARN("Failed to load %s from database.\n", what);
								 }
								 m_loadingDbFailed = true;
							 }
							 if (onComplete)
							 {
								 onComplete();
							 }
						 });
}

std::string CS2AAdminManager::OverrideKeyForType(const char *type, const char *name)
{
	if (strcmp(type, "command") == 0)
	{
		return CommandOverrideKey(name);
	}
	if (strcmp(type, "group") == 0)
	{
		return GroupOverrideKey(name);
	}
	return "";
}

void CS2AAdminManager::LoadGroups(uint32_t generation, std::function<void()> onComplete)
{
	std::string prefix = g_CS2AConfig.database.prefix;
	const std::string query = str::Format("SELECT id, name, flags, immunity FROM %s_srvgroups ORDER BY id", prefix.c_str());

	RunLoadQuery(
		generation, query.c_str(), "admin groups",
		[this](ISQLQuery *result)
		{
			int count = 0;
			mmu::sql::ForEachRow(result,
								 [&](ISQLResult *rs)
								 {
									 AdminGroup group;
									 group.id = rs->GetInt(0);
									 const char *name = rs->GetString(1);
									 const char *flags = rs->GetString(2);
									 group.name = name ? name : "";
									 group.flags = FlagsFromString(flags);
									 group.immunity = rs->GetInt(3);

									 if (!group.name.empty())
									 {
										 // Merge with existing group
										 auto existing = m_loadingGroups.find(group.name);
										 if (existing != m_loadingGroups.end())
										 {
											 existing->second.flags |= group.flags;
											 if (group.immunity > existing->second.immunity)
											 {
												 existing->second.immunity = group.immunity;
											 }
											 existing->second.id = group.id;
										 }
										 else
										 {
											 m_loadingGroups[group.name] = group;
										 }
										 m_loadingGroupIdToName[group.id] = group.name;
										 count++;
									 }
								 });
			MMU_LOG_INFO("Loaded %d admin group(s) from database.\n", count);
		},
		std::move(onComplete));
}

void CS2AAdminManager::LoadGroupOverrides(uint32_t generation, std::function<void()> onComplete)
{
	std::string prefix = g_CS2AConfig.database.prefix;
	const std::string query = str::Format("SELECT so.group_id, so.type, so.name, so.access "
										  "FROM %s_srvgroups_overrides so "
										  "ORDER BY so.group_id",
										  prefix.c_str());

	RunLoadQuery(
		generation, query.c_str(), "group overrides",
		[this](ISQLQuery *result)
		{
			int count = 0;
			mmu::sql::ForEachRow(result,
								 [&](ISQLResult *rs)
								 {
									 int groupId = rs->GetInt(0);
									 const char *type = rs->GetString(1);
									 const char *name = rs->GetString(2);
									 const char *access = rs->GetString(3);

									 if (!type || !name || !access)
									 {
										 return;
									 }

									 // Find the group by DB id
									 auto it = m_loadingGroupIdToName.find(groupId);
									 if (it == m_loadingGroupIdToName.end())
									 {
										 return;
									 }

									 auto grpIt = m_loadingGroups.find(it->second);
									 if (grpIt == m_loadingGroups.end())
									 {
										 return;
									 }

									 std::string key = OverrideKeyForType(type, name);
									 if (key.empty())
									 {
										 return;
									 }

									 OverrideRule rule = (strcmp(access, "allow") == 0) ? Command_Allow : Command_Deny;
									 grpIt->second.overrides[key] = rule;
									 count++;
								 });
			MMU_LOG_INFO("Loaded %d group override(s) from database.\n", count);
		},
		std::move(onComplete));
}

void CS2AAdminManager::LoadGlobalOverrides(uint32_t generation, std::function<void()> onComplete)
{
	std::string prefix = g_CS2AConfig.database.prefix;
	const std::string query = str::Format("SELECT type, name, flags FROM %s_overrides ORDER BY id", prefix.c_str());

	RunLoadQuery(
		generation, query.c_str(), "global overrides",
		[this](ISQLQuery *result)
		{
			int count = 0;
			mmu::sql::ForEachRow(result,
								 [&](ISQLResult *rs)
								 {
									 const char *type = rs->GetString(0);
									 const char *name = rs->GetString(1);
									 const char *flags = rs->GetString(2);

									 if (!type || !name || !flags)
									 {
										 return;
									 }

									 std::string key = OverrideKeyForType(type, name);
									 if (key.empty())
									 {
										 return;
									 }

									 // DB overrides win over a flat-file entry for the same key
									 m_loadingGlobalOverrides[key] = FlagsFromString(flags);
									 count++;
								 });
			MMU_LOG_INFO("Loaded %d global override(s) from database.\n", count);
		},
		std::move(onComplete));
}

void CS2AAdminManager::LoadAdminsFromDB(uint32_t generation, std::function<void()> onComplete)
{
	std::string prefix = g_CS2AConfig.database.prefix;
	std::string query;

	if (g_CS2ADatabase.IsSQLite())
	{
		// Standalone SQLite mode: load ALL admins directly
		query = str::Format("SELECT a.aid, a.authid, a.srv_flags, a.srv_group, a.user, a.immunity, a.srv_password "
							"FROM %s_admins AS a",
							prefix.c_str());
	}
	else if (g_CS2AConfig.general.serverId == -1)
	{
		std::string ipStr;
		int hostport = 0;
		if (!CS2A_GetServerAddress(ipStr, hostport))
		{
			MMU_LOG_WARN("Cannot load admins by IP: hostip/hostport cvars not available.\n");
			m_loadingDbFailed = true;
			if (onComplete)
			{
				onComplete();
			}
			return;
		}
		const std::string escapedIP = g_CS2ADatabase.Escape(ipStr.c_str());

		query = str::Format("SELECT a.aid, a.authid, a.srv_flags, a.srv_group, a.user, a.immunity, a.srv_password "
							"FROM %s_admins_servers_groups AS asg "
							"LEFT JOIN %s_admins AS a ON a.aid = asg.admin_id "
							"WHERE (server_id = (SELECT sid FROM %s_servers WHERE ip = '%s' AND port = '%d' LIMIT 1) "
							"OR srv_group_id IN (SELECT group_id FROM %s_servers_groups "
							"WHERE server_id = (SELECT sid FROM %s_servers WHERE ip = '%s' AND port = '%d' LIMIT 1))) "
							"%s"
							"GROUP BY a.aid, a.authid, a.srv_flags, a.srv_group, a.user, a.immunity, a.srv_password",
							prefix.c_str(), prefix.c_str(), prefix.c_str(), escapedIP.c_str(), hostport, prefix.c_str(), prefix.c_str(),
							escapedIP.c_str(), hostport,
							g_CS2AConfig.general.requireSiteLogin ? "AND a.lastvisit IS NOT NULL AND a.lastvisit != '' " : "");
	}
	else
	{
		query = str::Format("SELECT a.aid, a.authid, a.srv_flags, a.srv_group, a.user, a.immunity, a.srv_password "
							"FROM %s_admins_servers_groups AS asg "
							"LEFT JOIN %s_admins AS a ON a.aid = asg.admin_id "
							"WHERE (server_id = %d "
							"OR srv_group_id IN (SELECT group_id FROM %s_servers_groups WHERE server_id = %d)) "
							"%s"
							"GROUP BY a.aid, a.authid, a.srv_flags, a.srv_group, a.user, a.immunity, a.srv_password",
							prefix.c_str(), prefix.c_str(), g_CS2AConfig.general.serverId, prefix.c_str(), g_CS2AConfig.general.serverId,
							g_CS2AConfig.general.requireSiteLogin ? "AND a.lastvisit IS NOT NULL AND a.lastvisit != '' " : "");
	}

	RunLoadQuery(
		generation, query.c_str(), "admins",
		[this](ISQLQuery *result)
		{
			mmu::sql::ForEachRow(result,
								 [&](ISQLResult *rs)
								 {
									 AdminEntry entry;
									 entry.adminId = rs->GetInt(0);

									 const char *authid = rs->GetString(1);
									 if (!authid || !*authid)
									 {
										 return;
									 }

									 entry.identity = NormalizeAuthId(authid);
									 entry.steamid64 = ParseSteamID64(entry.identity);

									 const char *flags = rs->GetString(2);
									 entry.flags = FlagsFromString(flags);

									 const char *group = rs->GetString(3);
									 AddGroup(entry.groups, group ? group : "");

									 const char *name = rs->GetString(4);
									 entry.name = name ? name : "";

									 entry.immunity = rs->GetInt(5);

									 const char *password = rs->GetString(6);
									 entry.password = password ? password : "";

									 if (!entry.identity.empty())
									 {
										 // If there's already a DB entry for this identity (e.g., multiple group assignments), merge flags additively
										 auto existing = m_loadingDbAdmins.find(entry.identity);
										 if (existing != m_loadingDbAdmins.end())
										 {
											 existing->second.flags |= entry.flags;
											 if (existing->second.password.empty())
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
											 m_loadingDbAdmins[entry.identity] = entry;
										 }
									 }
								 });

			MMU_LOG_INFO("Loaded %zu admin(s) from database.\n", m_loadingDbAdmins.size());
		},
		std::move(onComplete));
}

void CS2AAdminManager::LoadDatabaseAdmins(uint32_t generation, std::function<void()> onComplete)
{
	auto finish = [this, onComplete]()
	{
		// A failed query leaves the staging set short, and committing it would strip DB admins of their rights.
		// The last good DB data goes back in, so the flat files still apply.
		if (m_loadingDbFailed)
		{
			MMU_LOG_WARN("Admin reload could not read the database, keeping the admins already loaded.\n");
			UseLastGoodDbData();
		}
		// Before the commit merges the flat files in, the backup is DB data only.
		else if (g_CS2AConfig.general.backupConfigs && g_CS2ADatabase.IsConnected())
		{
			SaveBackup();
		}
		ApplyLoadedData();
		if (onComplete)
		{
			onComplete();
		}
	};

	// Last stage first: each one starts the next once its query has answered.
	auto loadAdmins = [this, generation, finish]() { LoadAdminsFromDB(generation, finish); };
	auto loadGlobalOverrides = [this, generation, loadAdmins]() { LoadGlobalOverrides(generation, loadAdmins); };
	auto loadGroupOverrides = [this, generation, loadGlobalOverrides]() { LoadGroupOverrides(generation, loadGlobalOverrides); };
	LoadGroups(generation, loadGroupOverrides);
}
