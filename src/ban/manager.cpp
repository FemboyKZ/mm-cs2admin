#include "manager.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/db/sourcebans.h"
#include "src/player/manager.h"
#include "src/forwards/forwards.h"
#include "src/queue/offline.h"
#include "src/lang/translations.h"
#include "src/utils/duration.h"
#include "src/chat/print.h"
#include "src/discord/notify.h"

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
	CS2A_PrintToClientT(slot, "[ADMIN] You are banned from this server. Reason: %s\n",
						CS2A_TranslateReason(slot, reason ? reason : "Banned").c_str());
	if (!g_CS2AConfig.general.website.empty())
	{
		CS2A_PrintToClientT(slot, "[ADMIN] Visit %s for more information.\n", g_CS2AConfig.general.website.c_str());
	}
}

std::string CS2ABanManager::BanNote(const PendingBan &ban)
{
	return "ban\t" + ban.authSuffix + "\t" + ban.ip + "\t" + std::to_string(ban.ends) + "\t" + ban.reason;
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
		std::getline(ss, target, '\t');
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

void CS2ABanManager::VerifyBan(uint64_t steamid64, const char *ip, std::function<void(BanCheck result, const std::string &reason)> callback)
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
		m_dueAnswers.push_back([callback, pendingReason]() { callback(BanCheck::Banned, pendingReason); });
		return;
	}

	if (!g_CS2ADatabase.IsConnected())
	{
		callback(BanCheck::Clear, "");
		return;
	}

	std::string escapedIP = ip ? g_CS2ADatabase.Escape(ip) : "";
	std::string query = str::Format("SELECT reason FROM %s_bans "
									"WHERE ((type = 0 AND %s%s) "
									"OR (type = 1 AND ip = '%s'%s)) "
									"AND (length = '0' OR ends > %lld) "
									"AND RemoveType IS NULL LIMIT 1",
									g_CS2AConfig.database.prefix.c_str(), g_CS2ADatabase.MatchAuth("authid", steamid64).c_str(),
									g_CS2AOfflineQueue.NotLifted("unban\t" + ownSuffix + "\t").c_str(), escapedIP.c_str(),
									g_CS2AOfflineQueue.NotLifted("unbanip\t" + std::string(ip ? ip : "") + "\t").c_str(), now);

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
							 callback(!result ? BanCheck::Failed : banned ? BanCheck::Banned : BanCheck::Clear, reason);
						 });
}

void CS2ABanManager::EnforceBan(int slot, uint64_t steamid64, const char *ip, std::function<void()> onClear)
{
	VerifyBan(steamid64, ip,
			  [slot, steamid64, onClear](BanCheck result, const std::string &reason)
			  {
				  PlayerInfo *p = g_CS2APlayerManager.GetHeldBy(slot, steamid64);
				  if (!p)
				  {
					  return;
				  }
				  if (result == BanCheck::Failed)
				  {
					  p->checkFailed = true;
					  return;
				  }
				  if (result == BanCheck::Clear)
				  {
					  if (onClear)
					  {
						  onClear();
					  }
					  return;
				  }
				  PrintBanNotice(slot, reason.c_str());
				  MMU_LOG_INFO("Kicking banned player \"%s\" (%s). Reason: %s\n", p->name.c_str(), p->authid.c_str(), reason.c_str());
				  g_pEngine->DisconnectClient(CPlayerSlot(slot), NETWORK_DISCONNECT_REJECT_BANNED);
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
	if (!g_CS2ADatabase.AcceptsWrites())
	{
		MMU_LOG_WARN("Cannot insert ban: no database configured.\n");
		return false;
	}

	// Capture player info before a forward or the kick below can disconnect them.
	// DisconnectClient triggers Hook_ClientDisconnect synchronously, which resets the PlayerInfo.
	const CS2ADiscord::Subject subject = CS2ADiscord::Capture(adminSlot, targetSlot);
	std::string targetName = target->name;
	std::string targetAuth = target->authid;
	std::string targetIP = target->ip;

	const std::string why = CS2A_CleanReason(reason, "Banned");
	if (g_CS2AForwards.FireOnBanPlayer(targetSlot, adminSlot, time, why.c_str()))
	{
		return false;
	}

	InsertBan(targetIP.c_str(), targetAuth.c_str(), targetName.c_str(), time, why.c_str(), adminSlot);

	// Console, not chat. The kick below comes before a chat line would render.
	PrintBanNotice(targetSlot, why.c_str());

	CS2A_ChatToAllEach(
		[&](int s)
		{
			const std::string adminName = g_CS2APlayerManager.GetAdminName(adminSlot, s);
			const std::string shown = CS2A_TranslateReason(s, why);
			if (time == 0)
			{
				CS2A_PrintToChatT(s, "%s permanently banned %s. Reason: %s\n", adminName.c_str(), targetName.c_str(), shown.c_str());
			}
			else
			{
				CS2A_PrintToChatT(s, "%s banned %s for %s. Reason: %s\n", adminName.c_str(), targetName.c_str(), CS2A_FormatDuration(s, time).c_str(),
								  shown.c_str());
			}
		});

	CS2A_LogAction(adminSlot,
				   str::Format("Banned \"%s\" (%s) for %d min. Reason: %s", targetName.c_str(), targetAuth.c_str(), time, why.c_str()).c_str());

	if (g_CS2APlayerManager.Get(targetSlot))
	{
		g_pEngine->DisconnectClient(CPlayerSlot(targetSlot), NETWORK_DISCONNECT_KICKBANADDED);
	}
	g_CS2ADiscord.NotifyOnPlayer("Ban", subject, why.c_str(), time);
	return true;
}

bool CS2ABanManager::AddBan(const char *authid, const char *name, const char *ip, int time, const char *reason, int adminSlot)
{
	if (!g_CS2ADatabase.AcceptsWrites() || !authid)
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

	InsertBan(ip, authid, name, time, why.c_str(), adminSlot);

	CS2A_LogAction(adminSlot, str::Format("Added offline ban for %s (%d min). Reason: %s", authid, time, why.c_str()).c_str());
	g_CS2ADiscord.NotifyOnText(adminSlot, "AddBan", authid, why.c_str(), time);
	return true;
}

bool CS2ABanManager::BanIP(const char *ip, int time, const char *reason, int adminSlot)
{
	if (!g_CS2ADatabase.AcceptsWrites() || !ip)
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
		g_pEngine->DisconnectClient(CPlayerSlot(i), NETWORK_DISCONNECT_KICKBANADDED);
	}
	return true;
}

// An empty authid makes an IP ban.
void CS2ABanManager::InsertBan(const char *ip, const char *authid, const char *name, int timeMinutes, const char *reason, int adminSlot)
{
	const bool ipBan = !authid || !*authid;
	const CS2ARowTimes times = CS2A_RowTimes(timeMinutes);

	std::string query =
		str::Format("INSERT INTO %s_bans (ip, authid, name, created, ends, length, reason, aid, adminIp, sid, country, type) "
					"VALUES ('%s', '%s', '%s', %lld, %lld, %d, '%s', %s, '%s', %s, ' ', %d)",
					g_CS2AConfig.database.prefix.c_str(), g_CS2ADatabase.Escape(ip ? ip : "").c_str(),
					g_CS2ADatabase.Escape(authid ? authid : "").c_str(), g_CS2ADatabase.Escape(name ? name : "").c_str(), times.created, times.ends,
					times.length, g_CS2ADatabase.Escape(reason ? reason : "").c_str(), CS2A_AdminAidSql(adminSlot).c_str(),
					g_CS2ADatabase.Escape(CS2A_GetAdminIP(adminSlot).c_str()).c_str(), CS2A_ServerIdSql().c_str(), ipBan ? 1 : 0);

	// Otherwise the kicked player walks straight back in.
	PendingBan ban;
	ban.authSuffix = ipBan ? "" : ExtractAuthSuffix(authid);
	ban.ip = ipBan && ip ? ip : "";
	ban.ends = times.length > 0 ? times.ends : 0;
	ban.reason = reason ? reason : "Banned";

	const std::string note = BanNote(ban);
	g_CS2AOfflineQueue.Submit(query, m_pendingBans.Add(std::move(ban)), note);
}

void CS2ABanManager::Lift(const std::string &target, const std::string &where, std::function<bool(const PendingBan &)> matches, std::string note,
						  bool ip, int adminSlot, std::function<void(UnbanResult)> done)
{
	if (!g_CS2ADatabase.AcceptsWrites())
	{
		done(UnbanResult::NoDatabase);
		return;
	}

	PlayerInfo *admin = g_CS2APlayerManager.Get(adminSlot);
	const uint64_t adminId = admin ? admin->steamid64 : 0;
	const long long asked = (long long)std::time(nullptr);
	// `bid` is the newest row to lift, 0 when the database wasn't asked.
	auto apply = [this, target, where, matches, note, ip, adminSlot, adminId, asked, done](UnbanResult result, long long bid)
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
		const std::string bound = CS2A_LiftBound(bid, asked);
		const std::string query =
			str::Format("UPDATE %s_bans SET RemovedBy = %s, RemoveType = 'U', RemovedOn = %lld "
						"WHERE %s AND %s AND (length = '0' OR ends > %lld) AND RemoveType IS NULL",
						g_CS2AConfig.database.prefix.c_str(), CS2A_AdminAidSql(by).c_str(), now, where.c_str(), bound.c_str(), now);

		CS2A_LogAction(by, str::Format(ip ? "Unbanned IP %s" : "Unbanned %s", target.c_str()).c_str());
		// A ban pending by now was made while the check below ran. Without a note this can't undo it after a restart.
		g_CS2AOfflineQueue.Submit(query, nullptr, m_pendingBans.Any(matches) ? "" : note + "\t" + bound);
		g_CS2ADiscord.NotifyOnText(by, ip ? "Unban IP" : "Unban", target.c_str(), nullptr, -1, nullptr, CS2ADiscord::kColorLift);
		done(result);
	};

	if (m_pendingBans.Any(matches))
	{
		ForgetPending(matches);
		apply(UnbanResult::Unbanned, 0);
		return;
	}
	if (!g_CS2ADatabase.IsConnected())
	{
		apply(UnbanResult::Queued, 0);
		return;
	}

	const std::string query =
		str::Format("SELECT bid FROM %s_bans WHERE %s AND (length = '0' OR ends > %lld) AND RemoveType IS NULL ORDER BY bid DESC LIMIT 1",
					g_CS2AConfig.database.prefix.c_str(), where.c_str(), (long long)std::time(nullptr));
	g_CS2ADatabase.Query(query.c_str(),
						 [apply, done](ISQLQuery *result)
						 {
							 // A failed check still unbans.
							 long long bid = 0;
							 mmu::sql::ForEachRow(result, [&bid](ISQLResult *rs) { bid = rs->GetInt64(0); });
							 if (!result || bid != 0)
							 {
								 apply(result ? UnbanResult::Unbanned : UnbanResult::Queued, bid);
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
	if (g_CS2AForwards.FireOnKickPlayer(targetSlot, adminSlot, why.c_str()) || !g_CS2APlayerManager.Get(targetSlot))
	{
		return false;
	}

	CS2A_ChatToAllEach(
		[&](int s)
		{
			CS2A_PrintToChatT(s, "%s kicked %s. Reason: %s\n", g_CS2APlayerManager.GetAdminName(adminSlot, s).c_str(), target->name.c_str(),
							  CS2A_TranslateReason(s, why).c_str());
		});
	CS2A_LogAction(adminSlot, str::Format("Kicked \"%s\" (%s). Reason: %s", target->name.c_str(), target->authid.c_str(), why.c_str()).c_str());
	CS2A_PrintToClientT(targetSlot, "[ADMIN] You have been kicked. Reason: %s\n", CS2A_TranslateReason(targetSlot, why).c_str());
	const CS2ADiscord::Subject subject = CS2ADiscord::Capture(adminSlot, targetSlot);
	g_pEngine->DisconnectClient(CPlayerSlot(targetSlot), NETWORK_DISCONNECT_KICKED);
	g_CS2ADiscord.NotifyOnPlayer("Kick", subject, why.c_str());
	return true;
}
