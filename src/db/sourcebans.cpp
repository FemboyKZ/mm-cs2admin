#include "sourcebans.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/lang/translations.h"
#include "src/player/player_manager.h"
#include "src/utils/print_utils.h"

#include "interfaces/sql_mm/sql_mm.h"

#include <cstdio>
#include <ctime>

bool CS2A_GetServerAddress(std::string &ip, int &port)
{
	ConVarRefAbstract hostip("hostip");
	ConVarRefAbstract hostport("hostport");
	if (!hostip.IsValidRef() || !hostport.IsValidRef())
	{
		return false;
	}
	const int addr = hostip.GetInt();
	char buffer[32];
	snprintf(buffer, sizeof(buffer), "%d.%d.%d.%d", (addr >> 24) & 0xFF, (addr >> 16) & 0xFF, (addr >> 8) & 0xFF, addr & 0xFF);
	ip = buffer;
	port = hostport.GetInt();
	return true;
}

std::string CS2A_ServerIdSql()
{
	if (g_CS2AConfig.general.serverId != -1)
	{
		return std::to_string(g_CS2AConfig.general.serverId);
	}
	std::string ip;
	int port = 0;
	if (!CS2A_GetServerAddress(ip, port))
	{
		return "0";
	}
	return str::Format("IFNULL((SELECT sid FROM %s_servers WHERE ip = '%s' AND port = %d LIMIT 1), 0)", g_CS2AConfig.database.prefix.c_str(),
					   g_CS2ADatabase.Escape(ip.c_str()).c_str(), port);
}

static void AddServerRow(const std::string &ip, int port)
{
	MMU_LOG_INFO("Server %s:%d not in database, adding it (AutoAddServer).\n", ip.c_str(), port);

	// The panel's mod folder may be cs2 or csgo. No match leaves modid 0.
	const char *prefix = g_CS2AConfig.database.prefix.c_str();
	const std::string query = str::Format(
		"INSERT INTO %s_servers (ip, port, rcon, modid, enabled) "
		"VALUES ('%s', %d, '', IFNULL((SELECT mid FROM %s_mods WHERE modfolder IN ('cs2', 'csgo') ORDER BY modfolder = 'cs2' DESC LIMIT 1), 0), 1)",
		prefix, g_CS2ADatabase.Escape(ip.c_str()).c_str(), port, prefix);

	g_CS2ADatabase.Query(query.c_str(),
						 [](ISQLQuery *result)
						 {
							 if (!result)
							 {
								 MMU_LOG_WARN("Could not add this server to the database.\n");
								 return;
							 }
							 // Re-read the row rather than trust an insert id. false so it never inserts twice.
							 CS2A_LookupServer(false);
						 });
}

void CS2A_LookupServer(bool allowAutoAdd)
{
	std::string ipStr;
	int hostport = 0;
	if (!CS2A_GetServerAddress(ipStr, hostport))
	{
		MMU_LOG_WARN("Cannot auto-detect server ID: hostip/hostport cvars not available.\n");
		return;
	}

	std::string query = str::Format("SELECT sid FROM %s_servers WHERE ip = '%s' AND port = %d LIMIT 1", g_CS2AConfig.database.prefix.c_str(),
									g_CS2ADatabase.Escape(ipStr.c_str()).c_str(), hostport);

	g_CS2ADatabase.Query(query.c_str(),
						 [ipStr, hostport, allowAutoAdd](ISQLQuery *result)
						 {
							 if (!result)
							 {
								 return;
							 }

							 bool found = false;
							 mmu::sql::ForEachRow(result,
												  [&](ISQLResult *rs)
												  {
													  found = true;
													  MMU_LOG_INFO("This server is sid %d in the panel.\n", rs->GetInt(0));
												  });
							 if (found)
							 {
								 return;
							 }
							 // hostip 0 is no usable address to register.
							 if (allowAutoAdd && ipStr != "0.0.0.0")
							 {
								 AddServerRow(ipStr, hostport);
							 }
							 else
							 {
								 MMU_LOG_WARN("Server not found in database (%s:%d), new rows carry sid 0 until it is added.\n", ipStr.c_str(),
											  hostport);
							 }
						 });
}

std::string CS2A_AdminAidSql(int adminSlot)
{
	PlayerInfo *admin = g_CS2APlayerManager.Get(adminSlot);
	const std::string match = admin ? g_CS2ADatabase.MatchAuth("authid", admin->authid) : "authid = 'STEAM_ID_SERVER'";
	// LIMIT 1: authid is not unique, and MySQL fails the whole write on a subquery that returns two rows.
	return str::Format("IFNULL((SELECT aid FROM %s_admins WHERE %s LIMIT 1), 0)", g_CS2AConfig.database.prefix.c_str(), match.c_str());
}

std::string CS2A_GetAdminIP(int adminSlot)
{
	const PlayerInfo *admin = g_CS2APlayerManager.Get(adminSlot);
	return admin ? admin->ip : "";
}

std::string CS2A_LiftBound(long long bid)
{
	return bid != 0 ? "bid <= " + std::to_string(bid) : "created <= " + std::to_string((long long)std::time(nullptr));
}

void CS2A_LogAction(int adminSlot, const char *message, const char *title)
{
	MMU_LOG_INFO("%s: %s\n", g_CS2APlayerManager.GetAdminName(adminSlot).c_str(), message ? message : "");
	if (!g_CS2ADatabase.IsConnected())
	{
		return;
	}

	long long now = (long long)std::time(nullptr);
	// `function` is a reserved word in MySQL 8.
	std::string query = str::Format("INSERT INTO %s_log (type, title, message, `function`, query, aid, host, created) "
									"VALUES ('m', '%s', '%s', 'cs2admin', '', %s, '', %lld)",
									g_CS2AConfig.database.prefix.c_str(), g_CS2ADatabase.Escape(title).c_str(),
									g_CS2ADatabase.Escape(message ? message : "").c_str(), CS2A_AdminAidSql(adminSlot).c_str(), now);

	g_CS2ADatabase.Query(query.c_str(), nullptr);
}

// The caller's slot can change hands while a list query is in flight, and the output would then go to whoever took it.
// The server console (slot -1) always prints.
static bool CallerStillThere(int callerSlot, uint64_t callerSteamid64)
{
	return callerSlot < 0 || g_CS2APlayerManager.GetHeldBy(callerSlot, callerSteamid64);
}

void CS2A_ListHistory(int callerSlot, const std::string &query, std::function<void()> header, std::function<void(ISQLResult *row)> row,
					  std::function<void()> none)
{
	if (!g_CS2ADatabase.IsConnected())
	{
		CS2A_ReplyToCommandT(callerSlot, "Database not connected.\n");
		return;
	}
	PlayerInfo *caller = g_CS2APlayerManager.Get(callerSlot);
	g_CS2ADatabase.Query(query.c_str(),
						 [callerSlot, callerId = caller ? caller->steamid64 : 0, header, row, none](ISQLQuery *result)
						 {
							 if (!CallerStillThere(callerSlot, callerId))
							 {
								 return;
							 }
							 if (!result)
							 {
								 CS2A_ReplyToCommandT(callerSlot, "Query failed.\n");
								 return;
							 }
							 bool any = false;
							 mmu::sql::ForEachRow(result,
												  [&](ISQLResult *rs)
												  {
													  if (!any)
													  {
														  any = true;
														  header();
													  }
													  row(rs);
												  });
							 if (!any)
							 {
								 none();
							 }
						 });
}

std::string CS2A_HistoryAdmin(int viewerSlot, const char *user, int aid, const char *adminIp)
{
	if (aid != 0 && user)
	{
		return user;
	}
	return CS2A_Translate(viewerSlot, aid == 0 && (!adminIp || !*adminIp) ? "Console" : "Unknown");
}

const char *CS2A_HistoryStatus(const char *removeType, int length, long long ends)
{
	if (removeType && *removeType)
	{
		return removeType;
	}
	return length != 0 && ends <= static_cast<long long>(std::time(nullptr)) ? "E" : " ";
}

void CS2A_CheckHistory(uint64_t steamid64, const char *ip, std::function<void(int banCount, int muteCount, int gagCount)> callback)
{
	if (!g_CS2ADatabase.IsConnected())
	{
		return;
	}

	std::string escapedIP = ip ? g_CS2ADatabase.Escape(ip) : "";
	const char *prefix = g_CS2AConfig.database.prefix.c_str();
	const std::string authCond = g_CS2ADatabase.MatchAuth("authid", steamid64);

	// All three count every record, lifted and expired included, so the numbers read as one history.
	std::string query = str::Format("SELECT "
									"(SELECT COUNT(*) FROM %s_bans WHERE (type=0 AND %s) OR (type=1 AND ip='%s')) AS ban_count, "
									"(SELECT COUNT(*) FROM %s_comms WHERE %s AND type=1) AS mute_count, "
									"(SELECT COUNT(*) FROM %s_comms WHERE %s AND type=2) AS gag_count",
									prefix, authCond.c_str(), escapedIP.c_str(), prefix, authCond.c_str(), prefix, authCond.c_str());

	g_CS2ADatabase.Query(query.c_str(), [callback](ISQLQuery *result)
						 { mmu::sql::ForEachRow(result, [&](ISQLResult *rs) { callback(rs->GetInt(0), rs->GetInt(1), rs->GetInt(2)); }); });
}
