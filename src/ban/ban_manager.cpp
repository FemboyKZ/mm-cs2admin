#include "ban_manager.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/player/player_manager.h"
#include "src/forwards/forwards.h"
#include "src/queue/offline_queue.h"
#include "src/admin/admin_manager.h"
#include "src/lang/translations.h"
#include "src/utils/duration.h"
#include "src/utils/print_utils.h"
#include "src/utils/discord_notify.h"

#include "interfaces/sql_mm/sql_mm.h"
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <ctime>
#include <sstream>
#include <vector>

CS2ABanManager g_CS2ABanManager;

void CS2ABanManager::PrintBanNotice(int slot, const char *reason)
{
	CS2A_PrintToClientT(slot, "[ADMIN] You are banned from this server. Reason: %s\n", reason ? reason : "Banned");
	if (!g_CS2AConfig.general.website.empty())
	{
		CS2A_PrintToClientT(slot, "[ADMIN] Visit %s for more information.\n", g_CS2AConfig.general.website.c_str());
	}
}

std::function<void()> CS2ABanManager::TrackPending(PendingBan ban)
{
	const uint64_t id = m_nextPendingId++;
	ban.id = id;
	m_pendingBans.push_back(std::move(ban));
	return [this, id]()
	{
		m_pendingBans.erase(std::remove_if(m_pendingBans.begin(), m_pendingBans.end(), [id](const PendingBan &b) { return b.id == id; }),
							m_pendingBans.end());
	};
}

std::function<void()> CS2ABanManager::RestorePending(const std::string &note)
{
	std::stringstream ss(note);
	std::string kind, ends;
	PendingBan ban;
	std::getline(ss, kind, '\t');

	// Notes replay in queue order, so a later unban undoes its ban.
	if (kind == "unban" || kind == "unbanip")
	{
		std::string target;
		std::getline(ss, target);
		m_pendingBans.erase(std::remove_if(m_pendingBans.begin(), m_pendingBans.end(),
										   [&](const PendingBan &b) { return !target.empty() && (kind == "unban" ? b.authSuffix : b.ip) == target; }),
							m_pendingBans.end());
		return nullptr;
	}

	if (kind != "ban" || !std::getline(ss, ban.authSuffix, '\t') || !std::getline(ss, ban.ip, '\t') || !std::getline(ss, ends, '\t'))
	{
		return nullptr;
	}
	std::getline(ss, ban.reason);
	ban.ends = std::atoll(ends.c_str());
	return TrackPending(std::move(ban));
}

void CS2ABanManager::RunFrame()
{
	// An answer can kick, and the kick can ask again.
	std::vector<std::function<void()>> due;
	due.swap(m_dueAnswers);
	for (const auto &answer : due)
	{
		answer();
	}
}

void CS2ABanManager::VerifyBan(int slot, uint64_t steamid64, const char *ip, std::function<void(bool banned, const std::string &reason)> callback)
{
	const std::string ownSuffix = SteamID64ToSuffix(steamid64);
	long long now = (long long)std::time(nullptr);
	for (const PendingBan &ban : m_pendingBans)
	{
		if (ban.ends != 0 && ban.ends <= now)
		{
			continue;
		}
		if (ban.authSuffix == ownSuffix || (!ban.ip.empty() && ip && ban.ip == ip))
		{
			// Next frame: this runs inside ClientPutInServer, and the answer kicks the client the engine is still setting up.
			if (callback)
			{
				m_dueAnswers.push_back([callback, reason = ban.reason]() { callback(true, reason); });
			}
			return;
		}
	}

	if (!g_CS2ADatabase.IsConnected())
	{
		if (callback)
		{
			callback(false, "");
		}
		return;
	}

	std::string suffix = g_CS2ADatabase.Escape(ownSuffix.c_str());
	std::string escapedIP = ip ? g_CS2ADatabase.Escape(ip) : "";
	std::string authCond = CS2ADatabase::AuthMatch("authid", suffix);

	std::string query = str::Format("SELECT reason FROM %s_bans "
									"WHERE ((type = 0 AND %s) "
									"OR (type = 1 AND ip = '%s')) "
									"AND (length = '0' OR ends > %lld) "
									"AND RemoveType IS NULL LIMIT 1",
									g_CS2AConfig.database.prefix.c_str(), authCond.c_str(), escapedIP.c_str(), now);

	g_CS2ADatabase.Query(query.c_str(),
						 [callback](ISQLQuery *result)
						 {
							 bool banned = false;
							 std::string reason;
							 mmu::sql::ForEachRow(result,
												  [&](ISQLResult *rs)
												  {
													  banned = true;
													  const char *text = rs->GetString(0);
													  reason = text ? text : "Banned";
												  });
							 if (callback)
							 {
								 callback(banned, reason);
							 }
						 });
}

void CS2ABanManager::EnforceBan(int slot, uint64_t steamid64, const char *ip, std::function<void()> onClear)
{
	VerifyBan(slot, steamid64, ip,
			  [slot, steamid64, onClear](bool banned, const std::string &reason)
			  {
				  PlayerInfo *p = g_CS2APlayerManager.Get(slot);
				  if (!p || !p->connected || p->steamid64 != steamid64)
				  {
					  return;
				  }
				  if (!banned)
				  {
					  if (onClear)
					  {
						  onClear();
					  }
					  return;
				  }
				  PrintBanNotice(slot, reason.c_str());
				  MMU_LOG_INFO("Kicking banned player \"%s\" (%s). Reason: %s\n", p->name.c_str(), p->authid.c_str(), reason.c_str());
				  g_pEngine->DisconnectClient(CPlayerSlot(slot), NETWORK_DISCONNECT_KICKED_CONVICTEDACCOUNT);
			  });
}

bool CS2ABanManager::BanPlayer(int targetSlot, int time, const char *reason, int adminSlot)
{
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!target)
	{
		MMU_LOG_WARN("BanPlayer: invalid target slot %d\n", targetSlot);
		return false;
	}

	// A bot has no real SteamID or IP.
	if (target->fakePlayer)
	{
		return false;
	}

	// With no ban row the kick alone lets the player straight back in.
	if (!g_CS2ADatabase.IsInitialized())
	{
		MMU_LOG_WARN("Cannot insert ban: no database configured.\n");
		return false;
	}

	if (g_CS2AForwards.FireOnBanPlayer(targetSlot, adminSlot, time, reason))
	{
		return false;
	}

	// Capture player info before the kick, DisconnectClient triggers
	// Hook_ClientDisconnect synchronously which resets the PlayerInfo.
	std::string targetName = target->name;
	std::string targetAuth = target->authid;
	std::string targetIP = target->ip;

	InsertBan(targetIP.c_str(), targetAuth.c_str(), targetName.c_str(), time, reason, adminSlot);

	// Console, not chat. The kick below comes before a chat line would render.
	PrintBanNotice(targetSlot, reason);

	std::string adminName = g_CS2APlayerManager.GetAdminName(adminSlot);
	if (time == 0)
	{
		CS2A_ChatToAllT("%s permanently banned %s. Reason: %s\n", adminName.c_str(), targetName.c_str(), reason ? reason : "No reason");
	}
	else
	{
		CS2A_ChatToAllT("%s banned %s for %s. Reason: %s\n", adminName.c_str(), targetName.c_str(), CS2A_FormatDuration(-1, time).c_str(),
						reason ? reason : "No reason");
	}

	CS2A_LogAction(adminSlot, str::Format("Banned \"%s\" (%s) for %d min. Reason: %s", targetName.c_str(), targetAuth.c_str(), time,
										  reason ? reason : "No reason")
								  .c_str());

	g_pEngine->DisconnectClient(CPlayerSlot(targetSlot), NETWORK_DISCONNECT_KICKED_CONVICTEDACCOUNT);
	MMU_LOG_INFO("Banned player \"%s\" (%s) for %d min. Reason: %s\n", targetName.c_str(), targetAuth.c_str(), time, reason ? reason : "No reason");
	return true;
}

bool CS2ABanManager::AddBan(const char *authid, int time, const char *reason, int adminSlot)
{
	if (!g_CS2ADatabase.IsInitialized() || !authid)
	{
		MMU_LOG_WARN("Cannot insert ban: no database configured.\n");
		return false;
	}

	if (g_CS2AForwards.FireOnAddBan(authid, adminSlot, time, reason))
	{
		return false;
	}

	InsertBan("", authid, "", time, reason, adminSlot);

	CS2A_LogAction(adminSlot, str::Format("Added offline ban for %s (%d min). Reason: %s", authid, time, reason ? reason : "No reason").c_str());

	MMU_LOG_INFO("Added ban for %s, %d min. Reason: %s\n", authid, time, reason ? reason : "No reason");
	return true;
}

bool CS2ABanManager::BanIP(const char *ip, int time, const char *reason, int adminSlot)
{
	if (!g_CS2ADatabase.IsInitialized())
	{
		MMU_LOG_WARN("Cannot insert IP ban: no database configured.\n");
		return false;
	}

	if (g_CS2AForwards.FireOnBanIP(ip, adminSlot, time, reason))
	{
		return false;
	}

	InsertBan(ip, "", "", time, reason, adminSlot);

	CS2A_LogAction(adminSlot, str::Format("Banned IP %s for %d min. Reason: %s", ip, time, reason ? reason : "No reason").c_str());

	// Anyone already on that IP would otherwise stay until they reconnect.
	// Collected first, since DisconnectClient resets the PlayerInfo synchronously.
	std::vector<int> targets;
	for (int i = 0; i < MAXPLAYERS; i++)
	{
		PlayerInfo *player = g_CS2APlayerManager.Get(i);
		if (player && !player->fakePlayer && i != adminSlot && player->ip == ip)
		{
			targets.push_back(i);
		}
	}
	for (int i : targets)
	{
		PlayerInfo *player = g_CS2APlayerManager.Get(i);
		if (!player)
		{
			continue;
		}
		MMU_LOG_INFO("Kicking \"%s\" (%s), IP %s was banned.\n", player->name.c_str(), player->authid.c_str(), ip);
		PrintBanNotice(i, reason);
		g_pEngine->DisconnectClient(CPlayerSlot(i), NETWORK_DISCONNECT_KICKED_CONVICTEDACCOUNT);
	}
	return true;
}

// An empty authid makes an IP ban, an empty ip a SteamID one.
void CS2ABanManager::InsertBan(const char *ip, const char *authid, const char *name, int timeMinutes, const char *reason, int adminSlot)
{
	const bool ipBan = !authid || !*authid;
	int lengthSec = (timeMinutes > 0 && timeMinutes <= INT_MAX / 60) ? timeMinutes * 60 : 0;
	long long now = (long long)std::time(nullptr);

	std::string query = str::Format(
		"INSERT INTO %s_bans (ip, authid, name, created, ends, length, reason, aid, adminIp, sid, country, type) "
		"VALUES ('%s', '%s', '%s', %lld, %lld, %d, '%s', %s, '%s', %d, ' ', %d)",
		g_CS2AConfig.database.prefix.c_str(), g_CS2ADatabase.Escape(ip ? ip : "").c_str(), g_CS2ADatabase.Escape(authid ? authid : "").c_str(),
		g_CS2ADatabase.Escape(name ? name : "").c_str(), now, now + lengthSec, lengthSec, g_CS2ADatabase.Escape(reason ? reason : "").c_str(),
		CS2A_AdminAidSql(adminSlot).c_str(), g_CS2ADatabase.Escape(GetAdminIP(adminSlot).c_str()).c_str(), CS2A_RowServerId(), ipBan ? 1 : 0);

	// Otherwise the kicked player walks straight back in.
	PendingBan ban;
	ban.authSuffix = ipBan ? "" : ExtractAuthSuffix(authid);
	ban.ip = ipBan && ip ? ip : "";
	ban.ends = lengthSec > 0 ? now + lengthSec : 0;
	ban.reason = reason ? reason : "Banned";

	const std::string note = "ban\t" + ban.authSuffix + "\t" + ban.ip + "\t" + std::to_string(ban.ends) + "\t" + ban.reason;
	g_CS2AOfflineQueue.Submit(query, TrackPending(std::move(ban)), note);
}

bool CS2ABanManager::Unban(const char *authid, int adminSlot)
{
	if (!g_CS2ADatabase.IsInitialized() || !authid)
	{
		return false;
	}

	g_CS2AForwards.FireOnUnbanPlayer(authid, adminSlot);

	const std::string rawSuffix = ExtractAuthSuffix(std::string(authid));
	long long now = (long long)std::time(nullptr);
	std::string targetMatch = CS2ADatabase::AuthMatch("authid", g_CS2ADatabase.Escape(rawSuffix.c_str()));

	std::string query = str::Format("UPDATE %s_bans SET RemovedBy = %s, RemoveType = 'U', RemovedOn = %lld "
									"WHERE %s AND (length = '0' OR ends > %lld) AND RemoveType IS NULL",
									g_CS2AConfig.database.prefix.c_str(), CS2A_AdminAidSql(adminSlot).c_str(), now, targetMatch.c_str(), now);

	CS2A_LogAction(adminSlot, str::Format("Unbanned %s", authid).c_str());

	m_pendingBans.erase(
		std::remove_if(m_pendingBans.begin(), m_pendingBans.end(), [&rawSuffix](const PendingBan &ban) { return ban.authSuffix == rawSuffix; }),
		m_pendingBans.end());

	g_CS2AOfflineQueue.Submit(query, nullptr, "unban\t" + rawSuffix);
	return true;
}

bool CS2ABanManager::UnbanIP(const char *ip, int adminSlot)
{
	if (!g_CS2ADatabase.IsInitialized() || !ip)
	{
		return false;
	}

	g_CS2AForwards.FireOnUnbanIP(ip, adminSlot);

	long long now = (long long)std::time(nullptr);
	std::string query =
		str::Format("UPDATE %s_bans SET RemovedBy = %s, RemoveType = 'U', RemovedOn = %lld "
					"WHERE type = 1 AND ip = '%s' AND (length = '0' OR ends > %lld) AND RemoveType IS NULL",
					g_CS2AConfig.database.prefix.c_str(), CS2A_AdminAidSql(adminSlot).c_str(), now, g_CS2ADatabase.Escape(ip).c_str(), now);

	CS2A_LogAction(adminSlot, str::Format("Unbanned IP %s", ip).c_str());

	m_pendingBans.erase(std::remove_if(m_pendingBans.begin(), m_pendingBans.end(), [ip](const PendingBan &ban) { return ban.ip == ip; }),
						m_pendingBans.end());

	g_CS2AOfflineQueue.Submit(query, nullptr, std::string("unbanip\t") + ip);
	return true;
}

bool CS2ABanManager::KickPlayer(int targetSlot, int adminSlot, const char *reason)
{
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!target || !target->connected)
	{
		return false;
	}
	const char *why = reason ? reason : "Kicked";
	if (g_CS2AForwards.FireOnKickPlayer(targetSlot, adminSlot, why))
	{
		return false;
	}

	CS2A_ChatToAllT("%s kicked %s. Reason: %s\n", g_CS2APlayerManager.GetAdminName(adminSlot).c_str(), target->name.c_str(), why);
	CS2A_LogAction(adminSlot, (std::string("Kicked ") + target->name + ": " + why).c_str());
	CS2A_PrintToClientT(targetSlot, "[ADMIN] You have been kicked. Reason: %s\n", why);
	g_pEngine->DisconnectClient(CPlayerSlot(targetSlot), NETWORK_DISCONNECT_KICKED);
	return true;
}

void CS2ABanManager::CheckHistory(uint64_t steamid64, const char *ip, std::function<void(int banCount, int muteCount, int gagCount)> callback)
{
	if (!g_CS2ADatabase.IsConnected())
	{
		return;
	}

	std::string suffix = g_CS2ADatabase.Escape(SteamID64ToSuffix(steamid64).c_str());
	std::string escapedIP = ip ? g_CS2ADatabase.Escape(ip) : "";
	const char *prefix = g_CS2AConfig.database.prefix.c_str();

	std::string authCond = CS2ADatabase::AuthMatch("authid", suffix);

	// All three count every record, lifted and expired included, so the numbers read as one history.
	std::string query = str::Format("SELECT "
									"(SELECT COUNT(*) FROM %s_bans WHERE (type=0 AND %s) OR (type=1 AND ip='%s')) AS ban_count, "
									"(SELECT COUNT(*) FROM %s_comms WHERE %s AND type=1) AS mute_count, "
									"(SELECT COUNT(*) FROM %s_comms WHERE %s AND type=2) AS gag_count",
									prefix, authCond.c_str(), escapedIP.c_str(), prefix, authCond.c_str(), prefix, authCond.c_str());

	g_CS2ADatabase.Query(query.c_str(), [callback](ISQLQuery *result)
						 { mmu::sql::ForEachRow(result, [&](ISQLResult *rs) { callback(rs->GetInt(0), rs->GetInt(1), rs->GetInt(2)); }); });
}

void CS2ABanManager::CheckSleuth(int slot, uint64_t steamid64, const char *ip)
{
	if (!g_CS2ADatabase.IsConnected() || g_CS2AConfig.sleuth.action <= 0 || !ip || !*ip)
	{
		return;
	}

	if (g_CS2AConfig.sleuth.adminBypass && g_CS2AAdminManager.PlayerHasFlag(slot, ADMFLAG_BAN))
	{
		return;
	}

	std::string escapedIP = g_CS2ADatabase.Escape(ip);
	std::string ownAuth = CS2ADatabase::AuthMatch("authid", g_CS2ADatabase.Escape(SteamID64ToSuffix(steamid64).c_str()));

	long long now = (long long)std::time(nullptr);

	std::string timeFilter;
	if (g_CS2AConfig.sleuth.excludeOld)
	{
		timeFilter = str::Format(" AND created > %lld", now - (long long)g_CS2AConfig.sleuth.excludeTime);
	}

	std::string typeFilter;
	if (g_CS2AConfig.sleuth.banType == 1)
	{
		typeFilter = " AND length = 0";
	}

	// Other accounts' SteamID bans only.
	// VerifyBan already enforces the player's own and IP bans, and counting them would re-ban the player on every reconnect.
	std::string query =
		str::Format("SELECT COUNT(*), MAX(length), MIN(length) FROM %s_bans WHERE type = 0 AND ip = '%s' AND NOT (%s) AND RemoveType IS NULL "
					"AND (length = '0' OR ends > %lld)%s%s",
					g_CS2AConfig.database.prefix.c_str(), escapedIP.c_str(), ownAuth.c_str(), now, typeFilter.c_str(), timeFilter.c_str());

	g_CS2ADatabase.Query(query.c_str(),
						 [slot, steamid64](ISQLQuery *result)
						 {
							 int count = 0;
							 int originalLength = 0;
							 mmu::sql::ForEachRow(result,
												  [&](ISQLResult *rs)
												  {
													  count = rs->GetInt(0);
													  // A length of 0 means permanent, so one such row outranks any finite MAX(length).
													  originalLength = rs->GetInt(2) == 0 ? 0 : rs->GetInt(1);
												  });

							 if (count <= g_CS2AConfig.sleuth.maxBans)
							 {
								 return;
							 }

							 PlayerInfo *player = g_CS2APlayerManager.Get(slot);
							 if (!player || !player->connected || player->steamid64 != steamid64)
							 {
								 return;
							 }

							 int action = g_CS2AConfig.sleuth.action;

							 if (action == 4)
							 {
								 CS2A_ChatToAdminsT("WARNING: Player \"%s\" (%s) has %d matching IP ban(s).\n", player->name.c_str(),
													player->authid.c_str(), count);
								 return;
							 }

							 if (action == 5)
							 {
								 MMU_LOG_INFO("Sleuth: kicking \"%s\" - %d IP bans found.\n", player->name.c_str(), count);
								 g_pEngine->DisconnectClient(CPlayerSlot(slot), NETWORK_DISCONNECT_KICKED_CONVICTEDACCOUNT);
								 return;
							 }

							 int banTime = 0;
							 if (action == 1)
							 {
								 banTime = originalLength / 60; // original length
							 }
							 else if (action == 2)
							 {
								 banTime = g_CS2AConfig.sleuth.banMinutes;
							 }
							 else if (action == 3)
							 {
								 banTime = (originalLength / 60) * 2; // double
							 }

							 const std::string reason = str::Format("Sleuth auto-ban: %d matching IP ban(s)", count);
							 const std::string name = player->name;
							 const std::string authid = player->authid;
							 if (!g_CS2ABanManager.BanPlayer(slot, banTime, reason.c_str(), -1))
							 {
								 return;
							 }
							 CS2A_ChatToAdminsT("Sleuth auto-banned \"%s\" (%s) - %d IP ban(s) found.\n", name.c_str(), authid.c_str(), count);
							 g_CS2ADiscord.NotifyAdminAction("Sleuth", "Ban", name.c_str(), reason.c_str(), banTime, 0, steamid64);
						 });
}

// The caller's slot can change hands while a list query is in flight, and the output would then go to whoever took it.
// The server console (slot -1) always prints.
static bool CallerStillThere(int callerSlot, uint64_t callerSteamid64)
{
	if (callerSlot < 0)
	{
		return true;
	}
	PlayerInfo *caller = g_CS2APlayerManager.Get(callerSlot);
	return caller && caller->steamid64 == callerSteamid64;
}

static uint64_t CallerSteamID(int callerSlot)
{
	PlayerInfo *caller = g_CS2APlayerManager.Get(callerSlot);
	return caller ? caller->steamid64 : 0;
}

// UTC, since the server's local zone means nothing to an admin elsewhere.
std::string CS2A_FormatDate(long long unixTime)
{
	time_t t = static_cast<time_t>(unixTime);
	const std::tm *tm = std::gmtime(&t);
	char buf[16];
	if (!tm || !std::strftime(buf, sizeof(buf), "%Y-%m-%d", tm))
	{
		return "?";
	}
	return buf;
}

// Rows store the length in seconds.
std::string CS2A_FormatLength(int slot, int seconds)
{
	return seconds == 0 ? CS2A_Translate(slot, "permanent") : CS2A_FormatDuration(slot, seconds / 60 > 0 ? seconds / 60 : 1);
}

void CS2A_ListHistory(int callerSlot, const std::string &query, std::function<void(ISQLQuery *result)> print)
{
	if (!g_CS2ADatabase.IsConnected())
	{
		CS2A_ReplyToCommandT(callerSlot, "Database not connected.\n");
		return;
	}
	g_CS2ADatabase.Query(query.c_str(),
						 [callerSlot, callerId = CallerSteamID(callerSlot), print](ISQLQuery *result)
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
							 print(result);
						 });
}

void CS2ABanManager::ListBans(int callerSlot, const char *authid)
{
	std::string suffix = g_CS2ADatabase.Escape(ExtractAuthSuffix(std::string(authid)).c_str());
	const char *prefix = g_CS2AConfig.database.prefix.c_str();

	std::string query = str::Format("SELECT b.created, IFNULL(a.user, 'Console'), b.length, b.ends, "
									"b.RemoveType, b.reason "
									"FROM %s_bans b LEFT JOIN %s_admins a ON a.aid = b.aid "
									"WHERE %s ORDER BY b.created DESC LIMIT 10",
									prefix, prefix, CS2ADatabase::AuthMatch("b.authid", suffix).c_str());

	CS2A_ListHistory(callerSlot, query,
					 [callerSlot, authid = std::string(authid)](ISQLQuery *result)
					 {
						 const long long now = (long long)std::time(nullptr);
						 bool header = false;
						 mmu::sql::ForEachRow(
							 result,
							 [&](ISQLResult *rs)
							 {
								 if (!header)
								 {
									 header = true;
									 CS2A_ReplyToCommandT(callerSlot, "Ban history for %s (last 10):\n", authid.c_str());
									 CS2A_ReplyToCommandT(callerSlot, "  %-12s %-16s %-12s %-4s %s\n", CS2A_Translate(callerSlot, "Date").c_str(),
														  CS2A_Translate(callerSlot, "Banned By").c_str(),
														  CS2A_Translate(callerSlot, "Length").c_str(), "R",
														  CS2A_Translate(callerSlot, "Reason").c_str());
								 }
								 const char *admin = rs->GetString(1);
								 const int length = rs->GetInt(2);
								 const char *removeType = rs->GetString(4);
								 const char *reason = rs->GetString(5);
								 // E for a ban that ran out, as SourceBans marks it.
								 const char *status = (removeType && *removeType) ? removeType : (length != 0 && rs->GetInt64(3) <= now) ? "E" : " ";

								 CS2A_ReplyToCommandT(callerSlot, "  %-12s %-16s %-12s %-4s %s\n", CS2A_FormatDate(rs->GetInt64(0)).c_str(),
													  admin ? admin : CS2A_Translate(callerSlot, "Unknown").c_str(),
													  CS2A_FormatLength(callerSlot, length).c_str(), status, reason ? reason : "");
							 });
						 if (!header)
						 {
							 CS2A_ReplyToCommandT(callerSlot, "No bans found for %s.\n", authid.c_str());
						 }
					 });
}
