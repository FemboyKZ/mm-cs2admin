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

bool CS2ABanManager::ParseBanNote(const std::string &note, PendingBan &out)
{
	std::stringstream ss(note);
	std::string kind, ends;
	if (!std::getline(ss, kind, '\t') || kind != "ban" || !std::getline(ss, out.authSuffix, '\t') || !std::getline(ss, out.ip, '\t')
		|| !std::getline(ss, ends, '\t'))
	{
		return false;
	}
	std::getline(ss, out.reason);
	out.ends = std::atoll(ends.c_str());
	return true;
}

void CS2ABanManager::ForgetPending(const std::function<bool(const PendingBan &)> &matches)
{
	m_pendingBans.EraseIf(matches);
	g_CS2AOfflineQueue.Cancel(
		[&matches](const std::string &note)
		{
			PendingBan ban;
			return ParseBanNote(note, ban) && matches(ban);
		});
}

std::function<void()> CS2ABanManager::RestorePending(const std::string &note)
{
	std::stringstream ss(note);
	std::string kind;
	std::getline(ss, kind, '\t');

	// Notes replay in queue order, so a later unban undoes its ban.
	if (kind == "unban" || kind == "unbanip")
	{
		std::string target;
		std::getline(ss, target);
		if (!target.empty())
		{
			ForgetPending([&](const PendingBan &b) { return (kind == "unban" ? b.authSuffix : b.ip) == target; });
		}
		return nullptr;
	}

	PendingBan ban;
	if (!ParseBanNote(note, ban))
	{
		return nullptr;
	}
	return m_pendingBans.Add(std::move(ban));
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

void CS2ABanManager::VerifyBan(uint64_t steamid64, const char *ip, std::function<void(bool banned, const std::string &reason)> callback)
{
	const std::string ownSuffix = SteamID64ToSuffix(steamid64);
	long long now = (long long)std::time(nullptr);
	std::string pendingReason;
	const bool pending = m_pendingBans.Any(
		[&](const PendingBan &ban)
		{
			if ((ban.ends != 0 && ban.ends <= now) || !(ban.authSuffix == ownSuffix || (!ban.ip.empty() && ip && ban.ip == ip)))
			{
				return false;
			}
			pendingReason = ban.reason;
			return true;
		});
	if (pending)
	{
		// Next frame: this runs inside ClientPutInServer, and the answer kicks the client the engine is still setting up.
		if (callback)
		{
			m_dueAnswers.push_back([callback, pendingReason]() { callback(true, pendingReason); });
		}
		return;
	}

	if (!g_CS2ADatabase.IsConnected())
	{
		if (callback)
		{
			callback(false, "");
		}
		return;
	}

	std::string escapedIP = ip ? g_CS2ADatabase.Escape(ip) : "";
	std::string query =
		str::Format("SELECT reason FROM %s_bans "
					"WHERE ((type = 0 AND %s) "
					"OR (type = 1 AND ip = '%s')) "
					"AND (length = '0' OR ends > %lld) "
					"AND RemoveType IS NULL LIMIT 1",
					g_CS2AConfig.database.prefix.c_str(), g_CS2ADatabase.MatchAuth("authid", steamid64).c_str(), escapedIP.c_str(), now);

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
	VerifyBan(steamid64, ip,
			  [slot, steamid64, onClear](bool banned, const std::string &reason)
			  {
				  PlayerInfo *p = g_CS2APlayerManager.GetHeldBy(slot, steamid64);
				  if (!p)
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

// Lengths are stored in seconds.
static bool ValidBanLength(int minutes)
{
	if (minutes < 0 || minutes > INT_MAX / 60)
	{
		MMU_LOG_WARN("Ban length %d min is out of range, ban not added.\n", minutes);
		return false;
	}
	return true;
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
	if (target->fakePlayer || !ValidBanLength(time))
	{
		return false;
	}

	// With no ban row the kick alone lets the player straight back in.
	if (!g_CS2ADatabase.IsInitialized())
	{
		MMU_LOG_WARN("Cannot insert ban: no database configured.\n");
		return false;
	}

	const std::string why = CS2A_CleanReason(reason, "Banned");
	if (g_CS2AForwards.FireOnBanPlayer(targetSlot, adminSlot, time, why.c_str()))
	{
		return false;
	}

	// Capture player info before the kick, DisconnectClient triggers
	// Hook_ClientDisconnect synchronously which resets the PlayerInfo.
	const CS2ADiscord::Subject subject = CS2ADiscord::Capture(adminSlot, targetSlot);
	std::string targetName = target->name;
	std::string targetAuth = target->authid;
	std::string targetIP = target->ip;

	InsertBan(targetIP.c_str(), targetAuth.c_str(), targetName.c_str(), time, why.c_str(), adminSlot);

	// Console, not chat. The kick below comes before a chat line would render.
	PrintBanNotice(targetSlot, why.c_str());

	std::string adminName = g_CS2APlayerManager.GetAdminName(adminSlot);
	if (time == 0)
	{
		CS2A_ChatToAllT("%s permanently banned %s. Reason: %s\n", adminName.c_str(), targetName.c_str(), why.c_str());
	}
	else
	{
		CS2A_ChatToAllT("%s banned %s for %s. Reason: %s\n", adminName.c_str(), targetName.c_str(), CS2A_FormatDuration(-1, time).c_str(),
						why.c_str());
	}

	CS2A_LogAction(adminSlot,
				   str::Format("Banned \"%s\" (%s) for %d min. Reason: %s", targetName.c_str(), targetAuth.c_str(), time, why.c_str()).c_str());

	g_pEngine->DisconnectClient(CPlayerSlot(targetSlot), NETWORK_DISCONNECT_KICKED_CONVICTEDACCOUNT);
	MMU_LOG_INFO("Banned player \"%s\" (%s) for %d min. Reason: %s\n", targetName.c_str(), targetAuth.c_str(), time, why.c_str());
	g_CS2ADiscord.NotifyOnPlayer("Ban", subject, why.c_str(), time);
	return true;
}

bool CS2ABanManager::AddBan(const char *authid, int time, const char *reason, int adminSlot)
{
	if (!g_CS2ADatabase.IsInitialized() || !authid)
	{
		MMU_LOG_WARN("Cannot insert ban: no database configured.\n");
		return false;
	}
	if (!ValidBanLength(time))
	{
		return false;
	}

	const std::string why = CS2A_CleanReason(reason, "Banned");
	if (g_CS2AForwards.FireOnAddBan(authid, adminSlot, time, why.c_str()))
	{
		return false;
	}

	InsertBan("", authid, "", time, why.c_str(), adminSlot);

	CS2A_LogAction(adminSlot, str::Format("Added offline ban for %s (%d min). Reason: %s", authid, time, why.c_str()).c_str());

	MMU_LOG_INFO("Added ban for %s, %d min. Reason: %s\n", authid, time, why.c_str());
	g_CS2ADiscord.NotifyOnText(adminSlot, "AddBan", authid, why.c_str(), time);
	return true;
}

bool CS2ABanManager::BanIP(const char *ip, int time, const char *reason, int adminSlot)
{
	if (!g_CS2ADatabase.IsInitialized() || !ip)
	{
		MMU_LOG_WARN("Cannot insert IP ban: no database configured.\n");
		return false;
	}
	if (!ValidBanLength(time))
	{
		return false;
	}

	const std::string why = CS2A_CleanReason(reason, "Banned");
	if (g_CS2AForwards.FireOnBanIP(ip, adminSlot, time, why.c_str()))
	{
		return false;
	}

	InsertBan(ip, "", "", time, why.c_str(), adminSlot);

	CS2A_LogAction(adminSlot, str::Format("Banned IP %s for %d min. Reason: %s", ip, time, why.c_str()).c_str());
	g_CS2ADiscord.NotifyOnText(adminSlot, "BanIP", ip, why.c_str(), time);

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
		PrintBanNotice(i, why.c_str());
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

	std::string query =
		str::Format("INSERT INTO %s_bans (ip, authid, name, created, ends, length, reason, aid, adminIp, sid, country, type) "
					"VALUES ('%s', '%s', '%s', %lld, %lld, %d, '%s', %s, '%s', %s, ' ', %d)",
					g_CS2AConfig.database.prefix.c_str(), g_CS2ADatabase.Escape(ip ? ip : "").c_str(),
					g_CS2ADatabase.Escape(authid ? authid : "").c_str(), g_CS2ADatabase.Escape(name ? name : "").c_str(), now, now + lengthSec,
					lengthSec, g_CS2ADatabase.Escape(reason ? reason : "").c_str(), CS2A_AdminAidSql(adminSlot).c_str(),
					g_CS2ADatabase.Escape(CS2A_GetAdminIP(adminSlot).c_str()).c_str(), CS2A_ServerIdSql().c_str(), ipBan ? 1 : 0);

	// Otherwise the kicked player walks straight back in.
	PendingBan ban;
	ban.authSuffix = ipBan ? "" : ExtractAuthSuffix(authid);
	ban.ip = ipBan && ip ? ip : "";
	ban.ends = lengthSec > 0 ? now + lengthSec : 0;
	ban.reason = reason ? reason : "Banned";

	const std::string note = "ban\t" + ban.authSuffix + "\t" + ban.ip + "\t" + std::to_string(ban.ends) + "\t" + ban.reason;
	g_CS2AOfflineQueue.Submit(query, m_pendingBans.Add(std::move(ban)), note);
}

void CS2ABanManager::Lift(const std::string &target, const std::string &where, std::function<bool(const PendingBan &)> matches, std::string note,
						  bool ip, int adminSlot, std::function<void(UnbanResult)> done)
{
	if (!g_CS2ADatabase.IsInitialized())
	{
		done(UnbanResult::NoDatabase);
		return;
	}

	PlayerInfo *admin = g_CS2APlayerManager.Get(adminSlot);
	const uint64_t adminId = admin ? admin->steamid64 : 0;
	auto apply = [this, target, where, matches, note, ip, adminSlot, adminId, done]()
	{
		// The console stands in for an admin who left while the check ran.
		const int by = adminSlot < 0 || g_CS2APlayerManager.GetHeldBy(adminSlot, adminId) ? adminSlot : -1;
		if (ip)
		{
			g_CS2AForwards.FireOnUnbanIP(target.c_str(), by);
		}
		else
		{
			g_CS2AForwards.FireOnUnbanPlayer(target.c_str(), by);
		}

		const long long now = (long long)std::time(nullptr);
		const std::string query = str::Format("UPDATE %s_bans SET RemovedBy = %s, RemoveType = 'U', RemovedOn = %lld "
											  "WHERE %s AND (length = '0' OR ends > %lld) AND RemoveType IS NULL",
											  g_CS2AConfig.database.prefix.c_str(), CS2A_AdminAidSql(by).c_str(), now, where.c_str(), now);

		CS2A_LogAction(by, str::Format(ip ? "Unbanned IP %s" : "Unbanned %s", target.c_str()).c_str());
		ForgetPending(matches);
		g_CS2AOfflineQueue.Submit(query, nullptr, note);
		g_CS2ADiscord.NotifyOnText(by, ip ? "Unban IP" : "Unban", target.c_str(), nullptr, -1, nullptr, CS2ADiscord::kColorLift);
		done(UnbanResult::Unbanned);
	};

	if (m_pendingBans.Any(matches) || !g_CS2ADatabase.IsConnected())
	{
		apply();
		return;
	}

	const std::string query = str::Format("SELECT 1 FROM %s_bans WHERE %s AND (length = '0' OR ends > %lld) AND RemoveType IS NULL LIMIT 1",
										  g_CS2AConfig.database.prefix.c_str(), where.c_str(), (long long)std::time(nullptr));
	g_CS2ADatabase.Query(query.c_str(),
						 [apply, done](ISQLQuery *result)
						 {
							 // A failed check still unbans.
							 bool found = !result;
							 mmu::sql::ForEachRow(result, [&found](ISQLResult *) { found = true; });
							 if (found)
							 {
								 apply();
							 }
							 else
							 {
								 done(UnbanResult::NotBanned);
							 }
						 });
}

void CS2ABanManager::Unban(const std::string &authid, int adminSlot, std::function<void(UnbanResult)> done)
{
	const std::string suffix = ExtractAuthSuffix(authid);
	Lift(
		authid, g_CS2ADatabase.MatchAuth("authid", authid), [suffix](const PendingBan &ban) { return ban.authSuffix == suffix; }, "unban\t" + suffix,
		false, adminSlot, std::move(done));
}

void CS2ABanManager::UnbanIP(const std::string &ip, int adminSlot, std::function<void(UnbanResult)> done)
{
	Lift(
		ip, str::Format("type = 1 AND ip = '%s'", g_CS2ADatabase.Escape(ip.c_str()).c_str()), [ip](const PendingBan &ban) { return ban.ip == ip; },
		"unbanip\t" + ip, true, adminSlot, std::move(done));
}

bool CS2ABanManager::KickPlayer(int targetSlot, int adminSlot, const char *reason)
{
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!target)
	{
		return false;
	}
	const std::string why = CS2A_CleanReason(reason, "Kicked");
	if (g_CS2AForwards.FireOnKickPlayer(targetSlot, adminSlot, why.c_str()))
	{
		return false;
	}

	CS2A_ChatToAllT("%s kicked %s. Reason: %s\n", g_CS2APlayerManager.GetAdminName(adminSlot).c_str(), target->name.c_str(), why.c_str());
	CS2A_LogAction(adminSlot, (std::string("Kicked ") + target->name + ": " + why).c_str());
	CS2A_PrintToClientT(targetSlot, "[ADMIN] You have been kicked. Reason: %s\n", why.c_str());
	const CS2ADiscord::Subject subject = CS2ADiscord::Capture(adminSlot, targetSlot);
	g_pEngine->DisconnectClient(CPlayerSlot(targetSlot), NETWORK_DISCONNECT_KICKED);
	g_CS2ADiscord.NotifyOnPlayer("Kick", subject, why.c_str());
	return true;
}

void CS2ABanManager::CheckHistory(uint64_t steamid64, const char *ip, std::function<void(int banCount, int muteCount, int gagCount)> callback)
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
	std::string ownAuth = g_CS2ADatabase.MatchAuth("authid", steamid64);

	long long now = (long long)std::time(nullptr);

	std::string timeFilter;
	if (g_CS2AConfig.sleuth.excludeOld)
	{
		timeFilter = str::Format(" AND created > %lld", now - (long long)g_CS2AConfig.sleuth.excludeTime);
	}

	std::string typeFilter;
	if (g_CS2AConfig.sleuth.banType == 1)
	{
		typeFilter = " AND length = '0'";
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

							 PlayerInfo *player = g_CS2APlayerManager.GetHeldBy(slot, steamid64);
							 if (!player)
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

							 const std::string reason = str::Format("Sleuth auto-ban: %d matching IP ban(s)", count);
							 if (action == 5)
							 {
								 MMU_LOG_INFO("Sleuth: kicking \"%s\" - %d IP bans found.\n", player->name.c_str(), count);
								 g_CS2ABanManager.KickPlayer(slot, -1, reason.c_str());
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

							 const std::string name = player->name;
							 const std::string authid = player->authid;
							 if (!g_CS2ABanManager.BanPlayer(slot, banTime, reason.c_str(), -1))
							 {
								 return;
							 }
							 CS2A_ChatToAdminsT("Sleuth auto-banned \"%s\" (%s) - %d IP ban(s) found.\n", name.c_str(), authid.c_str(), count);
						 });
}

void CS2ABanManager::ListBans(int callerSlot, const char *authid)
{
	const char *prefix = g_CS2AConfig.database.prefix.c_str();

	std::string query = str::Format("SELECT b.created, a.user, b.length, b.ends, "
									"b.RemoveType, b.reason "
									"FROM %s_bans b LEFT JOIN %s_admins a ON a.aid = b.aid "
									"WHERE %s ORDER BY b.created DESC LIMIT 10",
									prefix, prefix, g_CS2ADatabase.MatchAuth("b.authid", std::string(authid)).c_str());

	const std::string who = authid;
	CS2A_ListHistory(
		callerSlot, query,
		[callerSlot, who]()
		{
			CS2A_ReplyToCommandT(callerSlot, "Ban history for %s (last 10):\n", who.c_str());
			CS2A_ReplyToCommandT(callerSlot, "  %-12s %-16s %-12s %-4s %s\n", CS2A_Translate(callerSlot, "Date").c_str(),
								 CS2A_Translate(callerSlot, "Banned By").c_str(), CS2A_Translate(callerSlot, "Length").c_str(), "R",
								 CS2A_Translate(callerSlot, "Reason").c_str());
		},
		[callerSlot](ISQLResult *rs)
		{
			const char *admin = rs->GetString(1);
			const int length = rs->GetInt(2);
			const char *reason = rs->GetString(5);
			CS2A_ReplyToCommandT(callerSlot, "  %-12s %-16s %-12s %-4s %s\n", CS2A_FormatDate(rs->GetInt64(0)).c_str(),
								 admin ? admin : CS2A_Translate(callerSlot, "Console").c_str(), CS2A_FormatLength(callerSlot, length).c_str(),
								 CS2A_HistoryStatus(rs->GetString(4), length, rs->GetInt64(3)), reason ? reason : "");
		},
		[callerSlot, who]() { CS2A_ReplyToCommandT(callerSlot, "No bans found for %s.\n", who.c_str()); });
}

void CS2ABanManager::SubmitReport(int reporterSlot, int targetSlot, const std::string &reason)
{
	PlayerInfo *reporter = g_CS2APlayerManager.Get(reporterSlot);
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!reporter || !target || !g_CS2ADatabase.IsConnected())
	{
		return;
	}

	// SteamId/name are the suspect and subname/ip the submitter, the way the SourceBans panel writes them.
	// ModID is NOT NULL in both schemas, so leaving it out makes strict mode reject the row.
	std::string submitter = reporter->name + " (" + reporter->authid + ")";
	CS2A_TruncateUtf8(submitter, 128);

	const std::string query =
		str::Format("INSERT INTO %s_submissions (submitted, ModID, SteamId, name, email, reason, ip, subname, sip, server) "
					"VALUES (%lld, 0, '%s', '%s', '', '%s', '%s', '%s', '%s', %s)",
					g_CS2AConfig.database.prefix.c_str(), (long long)std::time(nullptr), g_CS2ADatabase.Escape(target->authid.c_str()).c_str(),
					g_CS2ADatabase.Escape(target->name.c_str()).c_str(), g_CS2ADatabase.Escape(reason.c_str()).c_str(),
					g_CS2ADatabase.Escape(reporter->ip.c_str()).c_str(), g_CS2ADatabase.Escape(submitter.c_str()).c_str(),
					g_CS2ADatabase.Escape(target->ip.c_str()).c_str(), CS2A_ServerIdSql().c_str());
	g_CS2ADatabase.Query(query.c_str(), nullptr);
}
