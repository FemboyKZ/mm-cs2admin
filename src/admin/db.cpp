#include "manager.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/db/sourcebans.h"

#include "interfaces/sql_mm/sql_mm.h"

#include <cstring>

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

void CS2AAdminManager::LoadServerListed(uint32_t generation, std::function<void()> onComplete)
{
	if (!g_CS2ADatabase.IsMySQL() || g_CS2AConfig.general.serverId != -1)
	{
		onComplete();
		return;
	}
	RunLoadQuery(
		generation, ("SELECT " + CS2A_ServerIdSql()).c_str(), "this server's id", [this](ISQLQuery *result)
		{ mmu::sql::ForEachRow(result, [this](ISQLResult *rs) { m_loadingServerListed = rs->GetInt(0) != 0; }); }, std::move(onComplete));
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
									 const char *name = rs->GetString(1);
									 const char *flags = rs->GetString(2);
									 group.name = name ? name : "";
									 group.flags = FlagsFromString(flags);
									 group.immunity = rs->GetInt(3);

									 if (!group.name.empty())
									 {
										 auto [it, inserted] = m_loadingGroups.emplace(group.name, group);
										 if (!inserted)
										 {
											 MergeInto(it->second, group);
										 }
										 m_loadingGroupIdToName[rs->GetInt(0)] = group.name;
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
									 m_loadingGlobalOverrides[key] = OverrideFlags(flags, name);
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
		query = str::Format("SELECT a.authid, a.srv_flags, a.srv_group, a.immunity, a.srv_password FROM %s_admins AS a", prefix.c_str());
	}
	else
	{
		std::string ipStr;
		int hostport = 0;
		if (g_CS2AConfig.general.serverId == -1 && !CS2A_GetServerAddress(ipStr, hostport))
		{
			MMU_LOG_WARN("Cannot load admins by IP: hostip/hostport cvars not available.\n");
			m_loadingDbFailed = true;
			if (onComplete)
			{
				onComplete();
			}
			return;
		}
		const std::string sid = CS2A_ServerIdSql();

		query = str::Format("SELECT a.authid, a.srv_flags, a.srv_group, a.immunity, a.srv_password "
							"FROM %s_admins_servers_groups AS asg "
							"LEFT JOIN %s_admins AS a ON a.aid = asg.admin_id "
							"WHERE (server_id = %s "
							"OR srv_group_id IN (SELECT group_id FROM %s_servers_groups WHERE server_id = %s)) "
							"%s"
							"GROUP BY a.aid, a.authid, a.srv_flags, a.srv_group, a.immunity, a.srv_password",
							prefix.c_str(), prefix.c_str(), sid.c_str(), prefix.c_str(), sid.c_str(),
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
									 const char *authid = rs->GetString(0);
									 if (!authid || !*authid)
									 {
										 return;
									 }

									 entry.identity = NormalizeAuthId(authid);

									 const char *flags = rs->GetString(1);
									 entry.flags = FlagsFromString(flags);

									 const char *group = rs->GetString(2);
									 AddGroup(entry.groups, group ? group : "");

									 entry.immunity = rs->GetInt(3);

									 const char *password = rs->GetString(4);
									 entry.password = password ? password : "";

									 if (!entry.identity.empty())
									 {
										 // One row per group assignment.
										 auto [it, inserted] = m_loadingDbAdmins.emplace(entry.identity, entry);
										 if (!inserted)
										 {
											 MergeInto(it->second, entry);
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
		else
		{
			m_haveDbData = true;
			if (!m_loadingServerListed)
			{
				MMU_LOG_WARN("This server is not in the panel's server list, so it has no database admins. The admin backup is left as it is.\n");
			}
			// Before the commit merges the flat files in, the backup is DB data only.
			else if (g_CS2AConfig.general.backupConfigs && g_CS2ADatabase.IsConnected())
			{
				SaveBackup();
			}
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
	auto loadGroups = [this, generation, loadGroupOverrides]() { LoadGroups(generation, loadGroupOverrides); };
	LoadServerListed(generation, loadGroups);
}
