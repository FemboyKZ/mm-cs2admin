#include "database.h"
#include "utils/log.h"
#include "src/common.h"
#include "src/config/config.h"

#include "interfaces/sql_mm/sql_mm.h"

#include <iterator>
#include <memory>
#include <vector>

CS2ADatabase g_CS2ADatabase;

bool CS2ADatabase::Init()
{
	mmu::sql::DbType type = g_CS2AConfig.database.DbType();
	if (!m_conn.Init(type))
	{
		return false;
	}
	m_conn.SetSchemaHook([this] { CreateSchema(); });
	m_acceptsWrites = true;
	return true;
}

// From the live config, so a reconnect picks up a changed host or password.
void CS2ADatabase::Connect(std::function<void(bool)> callback)
{
	m_conn.Connect(g_CS2AConfig.database.ToConnectParams(), std::move(callback));
}

void CS2ADatabase::Shutdown()
{
	m_acceptsWrites = false;
	// meta clear unloads sql_mm without OnPluginUnload, and the connection with it.
	m_conn.Refresh();
	m_conn.Shutdown();
}

void CS2ADatabase::Query(const char *query, std::function<void(ISQLQuery *)> callback)
{
	m_conn.Query(query, std::move(callback));
}

std::string CS2ADatabase::Escape(const char *str)
{
	return m_conn.Escape(str);
}

std::string CS2ADatabase::MatchAuth(const char *column, uint64_t steamid64)
{
	return mmu::sql::AuthMatch(column, Escape(SteamID64ToSuffix(steamid64).c_str()));
}

std::string CS2ADatabase::MatchAuth(const char *column, const std::string &authid)
{
	return mmu::sql::AuthMatch(column, Escape(ExtractAuthSuffix(authid).c_str()));
}

void CS2ADatabase::CreateSchema()
{
	static const char *const kSQLite[] = {
		"CREATE TABLE IF NOT EXISTS {p}_bans (bid INTEGER PRIMARY KEY AUTOINCREMENT, ip TEXT DEFAULT NULL, authid TEXT NOT NULL DEFAULT '', name "
		"TEXT NOT NULL DEFAULT 'unnamed', created INTEGER NOT NULL DEFAULT 0, ends INTEGER NOT NULL DEFAULT 0, length INTEGER NOT NULL DEFAULT 0, "
		"reason TEXT NOT NULL, aid INTEGER NOT NULL DEFAULT 0, adminIp TEXT NOT NULL DEFAULT '', sid INTEGER NOT NULL DEFAULT 0, country TEXT "
		"DEFAULT NULL, RemovedBy INTEGER DEFAULT NULL, RemoveType TEXT DEFAULT NULL, RemovedOn INTEGER DEFAULT NULL, type INTEGER NOT NULL DEFAULT "
		"0, ureason TEXT DEFAULT NULL)",
		"CREATE INDEX IF NOT EXISTS idx_{p}_bans_sid ON {p}_bans (sid)",
		"CREATE INDEX IF NOT EXISTS idx_{p}_bans_type_authid ON {p}_bans (type, authid)",
		"CREATE INDEX IF NOT EXISTS idx_{p}_bans_type_ip ON {p}_bans (type, ip)",
		"CREATE TABLE IF NOT EXISTS {p}_comms (bid INTEGER PRIMARY KEY AUTOINCREMENT, authid TEXT NOT NULL, name TEXT NOT NULL DEFAULT 'unnamed', "
		"created INTEGER NOT NULL DEFAULT 0, ends INTEGER NOT NULL DEFAULT 0, length INTEGER NOT NULL DEFAULT 0, reason TEXT NOT NULL, aid INTEGER "
		"NOT NULL DEFAULT 0, adminIp TEXT NOT NULL DEFAULT '', sid INTEGER NOT NULL DEFAULT 0, RemovedBy INTEGER DEFAULT NULL, RemoveType TEXT "
		"DEFAULT NULL, RemovedOn INTEGER DEFAULT NULL, type INTEGER NOT NULL DEFAULT 0, ureason TEXT DEFAULT NULL)",
		"CREATE INDEX IF NOT EXISTS idx_{p}_comms_sid ON {p}_comms (sid)",
		"CREATE INDEX IF NOT EXISTS idx_{p}_comms_type ON {p}_comms (type)",
		"CREATE INDEX IF NOT EXISTS idx_{p}_comms_authid ON {p}_comms (authid)",
		"CREATE INDEX IF NOT EXISTS idx_{p}_comms_created ON {p}_comms (created)",
		"CREATE INDEX IF NOT EXISTS idx_{p}_comms_RemoveType ON {p}_comms (RemoveType)",
		"CREATE INDEX IF NOT EXISTS idx_{p}_comms_aid ON {p}_comms (aid)",
		"CREATE TABLE IF NOT EXISTS {p}_admins (aid INTEGER PRIMARY KEY AUTOINCREMENT, user TEXT NOT NULL, authid TEXT NOT NULL DEFAULT '', password "
		"TEXT NOT NULL, gid INTEGER NOT NULL, email TEXT NOT NULL, validate TEXT DEFAULT NULL, extraflags INTEGER NOT NULL DEFAULT 0, immunity "
		"INTEGER NOT NULL DEFAULT 0, srv_group TEXT DEFAULT NULL, srv_flags TEXT DEFAULT NULL, srv_password TEXT DEFAULT NULL, lastvisit INTEGER "
		"DEFAULT NULL)",
		"CREATE UNIQUE INDEX IF NOT EXISTS idx_{p}_admins_user ON {p}_admins (user)",
		"CREATE TABLE IF NOT EXISTS {p}_srvgroups (id INTEGER PRIMARY KEY AUTOINCREMENT, flags TEXT NOT NULL DEFAULT '', immunity INTEGER NOT NULL "
		"DEFAULT 0, name TEXT NOT NULL DEFAULT '', groups_immune TEXT NOT NULL DEFAULT '')",
		"CREATE TABLE IF NOT EXISTS {p}_srvgroups_overrides (id INTEGER PRIMARY KEY AUTOINCREMENT, group_id INTEGER NOT NULL, type TEXT NOT NULL "
		"DEFAULT 'command', name TEXT NOT NULL DEFAULT '', access TEXT NOT NULL DEFAULT 'allow')",
		"CREATE UNIQUE INDEX IF NOT EXISTS idx_{p}_sgo_gtn ON {p}_srvgroups_overrides (group_id, type, name)",
		"CREATE TABLE IF NOT EXISTS {p}_overrides (id INTEGER PRIMARY KEY AUTOINCREMENT, type TEXT NOT NULL DEFAULT 'command', name TEXT NOT NULL "
		"DEFAULT '', flags TEXT NOT NULL DEFAULT '')",
		"CREATE UNIQUE INDEX IF NOT EXISTS idx_{p}_overrides_tn ON {p}_overrides (type, name)",
		"CREATE TABLE IF NOT EXISTS {p}_admins_servers_groups (admin_id INTEGER NOT NULL DEFAULT 0, group_id INTEGER NOT NULL DEFAULT 0, "
		"srv_group_id INTEGER NOT NULL DEFAULT 0, server_id INTEGER NOT NULL DEFAULT 0)",
		"CREATE TABLE IF NOT EXISTS {p}_servers (sid INTEGER PRIMARY KEY AUTOINCREMENT, ip TEXT NOT NULL DEFAULT '', port INTEGER NOT NULL DEFAULT "
		"0, rcon TEXT NOT NULL DEFAULT '', modid INTEGER NOT NULL DEFAULT 0, enabled INTEGER NOT NULL DEFAULT 1)",
		"CREATE UNIQUE INDEX IF NOT EXISTS idx_{p}_servers_ip_port ON {p}_servers (ip, port)",
		"CREATE TABLE IF NOT EXISTS {p}_servers_groups (server_id INTEGER NOT NULL DEFAULT 0, group_id INTEGER NOT NULL DEFAULT 0, PRIMARY KEY "
		"(server_id, group_id))",
		"CREATE TABLE IF NOT EXISTS {p}_log (lid INTEGER PRIMARY KEY AUTOINCREMENT, type TEXT NOT NULL DEFAULT 'm', title TEXT NOT NULL DEFAULT '', "
		"message TEXT NOT NULL DEFAULT '', function TEXT NOT NULL DEFAULT '', query TEXT NOT NULL DEFAULT '', aid INTEGER NOT NULL DEFAULT 0, host "
		"TEXT NOT NULL DEFAULT '', created INTEGER NOT NULL DEFAULT 0)",
		"CREATE TABLE IF NOT EXISTS {p}_submissions (subid INTEGER PRIMARY KEY AUTOINCREMENT, submitted INTEGER NOT NULL DEFAULT 0, ModID INTEGER "
		"NOT NULL DEFAULT 0, SteamId TEXT NOT NULL DEFAULT '', name TEXT NOT NULL DEFAULT '', email TEXT NOT NULL DEFAULT '', reason TEXT NOT NULL, "
		"ip TEXT NOT NULL DEFAULT '', subname TEXT DEFAULT NULL, sip TEXT DEFAULT NULL, archiv INTEGER DEFAULT 0, archivedby INTEGER DEFAULT NULL, "
		"server INTEGER DEFAULT NULL)",
		"CREATE TABLE IF NOT EXISTS {p}_cs2a_tagprefs (steamid64 INTEGER PRIMARY KEY, tag_id TEXT NOT NULL DEFAULT '', disabled INTEGER NOT NULL "
		"DEFAULT 0)",
	};
	// The exact SBPP schema (2.2.3). The panel's installer keeps tables that exist, so one that lacks a column breaks it.
	static const char *const kMySQL[] = {
		"CREATE TABLE IF NOT EXISTS `{p}_bans` (`bid` int(6) NOT NULL auto_increment, `ip` varchar(32) default NULL, `authid` varchar(64) NOT NULL "
		"default '', `name` varchar(128) NOT NULL default 'unnamed', `created` int(11) NOT NULL default '0', `ends` int(11) NOT NULL default '0', "
		"`length` int(10) NOT NULL default '0', `reason` text NOT NULL, `aid` int(6) NOT NULL default '0', `adminIp` varchar(128) NOT NULL default "
		"'', `sid` int(6) NOT NULL default '0', `country` varchar(4) default NULL, `RemovedBy` int(8) NULL, `RemoveType` VARCHAR(3) NULL, "
		"`RemovedOn` int(10) NULL, `type` TINYINT NOT NULL DEFAULT '0', `ureason` text, PRIMARY KEY (`bid`), KEY `sid` (`sid`), KEY `type_authid` "
		"(`type`,`authid`), KEY `type_ip` (`type`,`ip`), FULLTEXT KEY `reason` (`reason`), FULLTEXT KEY `authid_2` (`authid`)) ENGINE=InnoDB "
		"DEFAULT CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_comms` (`bid` int(6) NOT NULL AUTO_INCREMENT, `authid` varchar(64) NOT NULL, `name` varchar(128) NOT NULL "
		"DEFAULT 'unnamed', `created` int(11) NOT NULL DEFAULT '0', `ends` int(11) NOT NULL DEFAULT '0', `length` int(10) NOT NULL DEFAULT '0', "
		"`reason` text NOT NULL, `aid` int(6) NOT NULL DEFAULT '0', `adminIp` varchar(128) NOT NULL DEFAULT '', `sid` int(6) NOT NULL DEFAULT '0', "
		"`RemovedBy` int(8) DEFAULT NULL, `RemoveType` varchar(3) DEFAULT NULL, `RemovedOn` int(11) DEFAULT NULL, `type` tinyint(4) NOT NULL DEFAULT "
		"'0', `ureason` text, PRIMARY KEY (`bid`), KEY `sid` (`sid`), KEY `type` (`type`), KEY `RemoveType` (`RemoveType`), KEY `authid` (`authid`), "
		"KEY `created` (`created`), KEY `aid` (`aid`)) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_admins` (`aid` int(6) NOT NULL auto_increment, `user` varchar(64) NOT NULL, `authid` varchar(64) NOT NULL "
		"default '', `password` varchar(128) NOT NULL, `gid` int(6) NOT NULL, `email` varchar(128) NOT NULL, `validate` varchar(128) NULL default "
		"NULL, `extraflags` int(10) UNSIGNED NOT NULL, `immunity` int(10) NOT NULL default '0', `srv_group` varchar(128) default NULL, `srv_flags` "
		"varchar(64) default NULL, `srv_password` varchar(128) default NULL, `lastvisit` int(11) NULL, `attempts` int(11) NOT NULL default '0', "
		"`lockout_until` datetime default NULL, PRIMARY KEY (`aid`), UNIQUE KEY `user` (`user`)) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_srvgroups` (`id` int(10) unsigned NOT NULL auto_increment, `flags` varchar(30) NOT NULL, `immunity` int(10) "
		"unsigned NOT NULL, `name` varchar(120) NOT NULL, `groups_immune` varchar(255) NOT NULL, PRIMARY KEY (`id`)) ENGINE=InnoDB DEFAULT "
		"CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_srvgroups_overrides` (`id` int(11) NOT NULL AUTO_INCREMENT, `group_id` smallint(5) unsigned NOT NULL, "
		"`type` enum('command','group') NOT NULL, `name` varchar(32) NOT NULL, `access` enum('allow','deny') NOT NULL, PRIMARY KEY (`id`), UNIQUE "
		"KEY `group_id` (`group_id`,`type`,`name`)) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_overrides` (`id` int(11) NOT NULL AUTO_INCREMENT, `type` enum('command','group') NOT NULL, `name` "
		"varchar(32) NOT NULL, `flags` varchar(30) NOT NULL, PRIMARY KEY (`id`), UNIQUE KEY `type` (`type`,`name`)) ENGINE=InnoDB DEFAULT "
		"CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_admins_servers_groups` (`admin_id` int(10) NOT NULL, `group_id` int(10) NOT NULL, `srv_group_id` int(10) "
		"NOT NULL, `server_id` int(10) NOT NULL) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_servers` (`sid` int(6) NOT NULL auto_increment, `ip` varchar(64) NOT NULL, `port` int(5) NOT NULL, `rcon` "
		"varchar(64) NOT NULL, `modid` int(10) NOT NULL, `enabled` TINYINT NOT NULL DEFAULT '1', PRIMARY KEY (`sid`), UNIQUE KEY `ip` (`ip`,`port`)) "
		"ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_servers_groups` (`server_id` int(10) NOT NULL, `group_id` int(10) NOT NULL, PRIMARY KEY "
		"(`server_id`,`group_id`)) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_log` (`lid` int(11) NOT NULL auto_increment, `type` enum('m','w','e') NOT NULL, `title` varchar(512) NOT "
		"NULL, `message` text NOT NULL, `function` text NOT NULL, `query` text NOT NULL, `aid` int(11) NOT NULL, `host` text NOT NULL, `created` "
		"int(11) NOT NULL, PRIMARY KEY (`lid`)) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_submissions` (`subid` int(6) NOT NULL auto_increment, `submitted` int(11) NOT NULL, `ModID` int(6) NOT "
		"NULL, `SteamId` varchar(64) NOT NULL default 'unnamed', `name` varchar(128) NOT NULL, `email` varchar(128) NOT NULL, `reason` text NOT "
		"NULL, `ip` varchar(64) NOT NULL, `subname` varchar(128) default NULL, `sip` varchar(64) default NULL, `archiv` tinyint(1) default '0', "
		"`archivedby` INT(11) NULL, `server` tinyint(3) default NULL, PRIMARY KEY (`subid`)) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",
		"CREATE TABLE IF NOT EXISTS `{p}_mods` (`mid` int(11) NOT NULL auto_increment, `name` varchar(128) NOT NULL, `icon` varchar(128) NOT NULL, "
		"`modfolder` varchar(64) NOT NULL, `steam_universe` TINYINT NOT NULL DEFAULT '0', `enabled` TINYINT NOT NULL DEFAULT '1', PRIMARY KEY "
		"(`mid`), UNIQUE (`modfolder`), UNIQUE (`name`), INDEX (`steam_universe`)) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",
		// Ours, not SBPP's.
		"CREATE TABLE IF NOT EXISTS `{p}_cs2a_tagprefs` (`steamid64` BIGINT UNSIGNED NOT NULL PRIMARY KEY, `tag_id` VARCHAR(64) NOT NULL DEFAULT '', "
		"`disabled` TINYINT NOT NULL DEFAULT 0) ENGINE=InnoDB DEFAULT CHARSET=utf8mb4",
	};

	std::vector<std::string> statements;
	for (const char *sql : IsSQLite() ? std::vector<const char *>(std::begin(kSQLite), std::end(kSQLite))
									  : std::vector<const char *>(std::begin(kMySQL), std::end(kMySQL)))
	{
		std::string statement = sql;
		for (size_t pos; (pos = statement.find("{p}")) != std::string::npos;)
		{
			statement.replace(pos, 3, g_CS2AConfig.database.prefix);
		}
		statements.push_back(std::move(statement));
	}

	auto failed = std::make_shared<int>(0);
	for (size_t i = 0; i < statements.size(); i++)
	{
		// Answers come in order, so the last one knows them all.
		Query(statements[i].c_str(),
			  [failed, last = i + 1 == statements.size()](ISQLQuery *q)
			  {
				  *failed += q ? 0 : 1;
				  if (last && *failed == 0)
				  {
					  MMU_LOG_INFO("Database schema created/verified.\n");
				  }
				  else if (last)
				  {
					  MMU_LOG_WARN("%d database schema statement(s) failed, tables may be missing.\n", *failed);
				  }
			  });
	}
}
