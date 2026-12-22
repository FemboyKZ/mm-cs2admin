#include "comm_manager.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/admin/admin_manager.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/db/sourcebans.h"
#include "src/forwards/forwards.h"
#include "src/player/player_manager.h"
#include "src/queue/offline_queue.h"
#include "src/lang/translations.h"
#include "src/utils/duration.h"
#include "src/utils/history.h"
#include "src/utils/print_utils.h"
#include "src/utils/discord_notify.h"

#include "interfaces/sql_mm/sql_mm.h"
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <ctime>
#include <sstream>

CS2ACommManager g_CS2ACommManager;

// Bypasses MaxMinutes and the unblock immunity check, as in SourceComms.
static const uint32_t COMM_BYPASS_FLAG = CS2ADMIN_FLAG_CHEATS;

namespace
{
	CommBlock &Block(PlayerInfo &player, int type)
	{
		return type == COMM_MUTE ? player.mute : player.gag;
	}

	struct BlockPhrases
	{
		const char *self;
		const char *selfPermanent;
		const char *selfSession;
		const char *all;
		const char *allPermanent;
		const char *allSession;
		const char *selfLift;
		const char *allLift;
	};

	// Indexed by the COMM_MUTE/COMM_GAG bits minus one: mute, gag, silence.
	const BlockPhrases kPhrases[] = {
		{"You have been muted for %s. Reason: %s\n", "You have been permanently muted. Reason: %s\n", "You have been muted for this session.\n",
		 "%s muted %s for %s. Reason: %s\n", "%s permanently muted %s. Reason: %s\n", "%s session-muted %s.\n", "You have been unmuted.\n",
		 "%s unmuted %s.\n"},
		{"You have been gagged for %s. Reason: %s\n", "You have been permanently gagged. Reason: %s\n", "You have been gagged for this session.\n",
		 "%s gagged %s for %s. Reason: %s\n", "%s permanently gagged %s. Reason: %s\n", "%s session-gagged %s.\n", "You have been ungagged.\n",
		 "%s ungagged %s.\n"},
		{"You have been silenced for %s. Reason: %s\n", "You have been permanently silenced. Reason: %s\n",
		 "You have been silenced for this session.\n", "%s silenced %s for %s. Reason: %s\n", "%s permanently silenced %s. Reason: %s\n",
		 "%s session-silenced %s.\n", "You have been unsilenced.\n", "%s unsilenced %s.\n"},
	};

	void RecordIssuer(int adminSlot, CommBlock &block)
	{
		if (adminSlot < 0)
		{
			block.issuerImmunity = g_CS2AConfig.comms.consoleImmunity;
			block.issuerSteamid64 = 0;
			return;
		}
		const AdminEntry *admin = g_CS2AAdminManager.GetPlayerAdmin(adminSlot);
		PlayerInfo *player = g_CS2APlayerManager.Get(adminSlot);
		block.issuerImmunity = admin ? admin->immunity : 0;
		block.issuerSteamid64 = player ? player->steamid64 : 0;
	}

	void FireLift(int slot, int type, int adminSlot)
	{
		if (type == COMM_MUTE)
		{
			g_CS2AForwards.FireOnUnmutePlayer(slot, adminSlot);
		}
		else
		{
			g_CS2AForwards.FireOnUngagPlayer(slot, adminSlot);
		}
	}

	std::string IssuerKey(const std::string &authSuffix, int type)
	{
		return authSuffix + "\t" + std::to_string(type) + "\t";
	}

	// Null when nothing applied.
	const char *ActionName(int bits, const char *both, const char *mute, const char *gag)
	{
		return bits == COMM_SILENCE ? both : bits == COMM_MUTE ? mute : bits == COMM_GAG ? gag : nullptr;
	}
} // namespace

bool CS2ACommManager::CanLiftBlock(int callerSlot, int targetSlot, int type) const
{
	if (callerSlot < 0)
	{
		return true;
	}

	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!target)
	{
		return true;
	}

	const CommBlock &block = Block(*target, type);
	if (!block.active)
	{
		return true;
	}

	PlayerInfo *caller = g_CS2APlayerManager.Get(callerSlot);
	if (caller && block.issuerSteamid64 != 0 && caller->steamid64 == block.issuerSteamid64)
	{
		return true;
	}

	if (g_CS2AAdminManager.PlayerHasFlag(callerSlot, COMM_BYPASS_FLAG))
	{
		return true;
	}

	if (g_CS2AConfig.comms.disableUnblockImmunityCheck)
	{
		return false;
	}

	const AdminEntry *admin = g_CS2AAdminManager.GetPlayerAdmin(callerSlot);
	// At least equal rather than SourceComms' strictly higher, so peers at the same level can lift each other's blocks.
	return (admin ? admin->immunity : 0) >= block.issuerImmunity;
}

bool CS2ACommManager::IsAllowedLength(int callerSlot, int minutes) const
{
	int maxLength = g_CS2AConfig.comms.maxMinutes;
	if (maxLength <= 0 || callerSlot < 0 || g_CS2AAdminManager.PlayerHasFlag(callerSlot, COMM_BYPASS_FLAG))
	{
		return true;
	}
	return minutes != 0 && minutes <= maxLength;
}

void CS2ACommManager::ApplyStoredBlock(int slot, int type, int remaining, const char *reason, int issuerImmunity, uint64_t issuerSteamid64)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player)
	{
		return;
	}
	const bool mute = type == COMM_MUTE;
	CommBlock &block = Block(*player, type);

	// A reload re-verifies everyone, so only announce a block the player didn't already have.
	const bool announce = !block.active;
	block.active = true;
	block.session = false;
	block.reason = reason ? reason : "";
	block.expires = remaining > 0 ? Plat_FloatTime() + remaining : 0.0;
	block.bid = 0;
	block.issuerImmunity = issuerImmunity;
	block.issuerSteamid64 = issuerSteamid64;
	if (!announce)
	{
		return;
	}

	if (remaining <= 0)
	{
		CS2A_PrintToChatT(slot, mute ? "You are permanently muted. Reason: %s\n" : "You are permanently gagged. Reason: %s\n",
						  CS2A_TranslateReason(slot, block.reason).c_str());
	}
	else
	{
		CS2A_PrintToChatT(slot, mute ? "You are muted (%s remaining). Reason: %s\n" : "You are gagged (%s remaining). Reason: %s\n",
						  CS2A_FormatRemaining(slot, remaining).c_str(), CS2A_TranslateReason(slot, block.reason).c_str());
	}
	MMU_LOG_INFO("Player \"%s\" has active %s. Reason: %s\n", player->name.c_str(), mute ? "mute" : "gag", block.reason.c_str());
}

void CS2ACommManager::VerifyComms(int slot, uint64_t steamid64, bool liftMissing)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player)
	{
		return;
	}

	// Blocks the database does not have yet.
	const std::string ownSuffix = SteamID64ToSuffix(steamid64);
	long long now = (long long)std::time(nullptr);
	m_pendingComms.ForEach(
		[&](const PendingComm &comm)
		{
			if (comm.authSuffix == ownSuffix && (comm.ends == 0 || comm.ends > now))
			{
				ApplyStoredBlock(slot, comm.type, comm.ends == 0 ? 0 : static_cast<int>(comm.ends - now), comm.reason.c_str(), comm.issuerImmunity,
								 comm.issuerSteamid64);
			}
		});

	if (!g_CS2ADatabase.IsConnected())
	{
		return;
	}

	const char *prefix = g_CS2AConfig.database.prefix.c_str();
	const std::string authCond = g_CS2ADatabase.MatchAuth("c.authid", steamid64);
	std::string notLifted;
	for (int type : {COMM_MUTE, COMM_GAG})
	{
		const std::string lifted = g_CS2AOfflineQueue.NotLifted("uncomm\t" + ownSuffix + "\t" + std::to_string(type) + "\t");
		if (!lifted.empty())
		{
			notLifted += " AND (c.type != " + std::to_string(type) + " OR (1 = 1" + lifted + "))";
		}
	}

	std::string query = str::Format(
		"SELECT (c.ends - %lld) AS remaining, c.length, c.type, c.reason, "
		// Without IFNULL an admin with no group compares against NULL and loses their own immunity.
		"CASE WHEN IFNULL(a.immunity, 0) >= IFNULL(g.immunity, 0) THEN IFNULL(a.immunity, 0) ELSE g.immunity END AS immunity, "
		"c.aid, a.authid, c.adminIp, c.created, c.bid "
		"FROM %s_comms AS c "
		"LEFT JOIN %s_admins AS a ON a.aid = c.aid "
		"LEFT JOIN %s_srvgroups AS g ON g.name = a.srv_group "
		"WHERE c.RemoveType IS NULL "
		"AND %s "
		"AND (c.length = '0' OR c.ends > %lld)%s "
		// The loop below keeps the last row of each type, so order the strongest last: a permanent row wins, otherwise the one ending last.
		"ORDER BY CASE WHEN c.length = '0' THEN 1 ELSE 0 END ASC, c.ends ASC",
		now, prefix, prefix, prefix, authCond.c_str(), now, notLifted.c_str());

	g_CS2ADatabase.Query(
		query.c_str(),
		[this, slot, steamid64, ownSuffix, liftMissing, generation = m_commGeneration[slot]](ISQLQuery *result)
		{
			PlayerInfo *player = g_CS2APlayerManager.GetHeldBy(slot, steamid64);
			if (!player)
			{
				return;
			}
			if (!result)
			{
				player->checkFailed = true;
				return;
			}

			// An admin changed this player's blocks while the query was in flight, so this answer is already out of date.
			if (generation != m_commGeneration[slot])
			{
				return;
			}

			struct Stored
			{
				int remaining = 0;
				std::string reason;
				int issuerImmunity = 0;
				uint64_t issuerSteamid64 = 0;
				long long bid = 0; // 0 for none
			};

			Stored stored[2];
			mmu::sql::ForEachRow(result,
								 [&](ISQLResult *rs)
								 {
									 int remaining = rs->GetInt(0);
									 int length = rs->GetInt(1);
									 int type = rs->GetInt(2);
									 const char *reason = rs->GetString(3);
									 int issuerImmunity = rs->GetInt(4);
									 bool noAid = rs->GetInt(5) == 0;
									 const char *issuerAuth = rs->GetString(6);
									 const char *issuerIP = rs->GetString(7);

									 // aid 0 is also any admin missing from the admins table, like a flat-file one. Only the console has no IP.
									 bool byConsole = noAid && (!issuerIP || !*issuerIP);
									 if (byConsole && g_CS2AConfig.comms.consoleImmunity > issuerImmunity)
									 {
										 issuerImmunity = g_CS2AConfig.comms.consoleImmunity;
									 }
									 uint64_t issuerSteamid64 = (noAid || !issuerAuth) ? 0 : ParseSteamID64(issuerAuth);
									 if (noAid && !byConsole)
									 {
										 auto it = m_issuers.find(IssuerKey(ownSuffix, type) + std::to_string(rs->GetInt64(8)));
										 // Unknown issuer, so any admin may lift it.
										 issuerImmunity = it != m_issuers.end() ? it->second.immunity : -1;
										 issuerSteamid64 = it != m_issuers.end() ? it->second.steamid64 : 0;
									 }

									 if (type != COMM_MUTE && type != COMM_GAG)
									 {
										 return;
									 }
									 stored[type - 1] = {length == 0 ? 0 : remaining, reason ? reason : "", issuerImmunity, issuerSteamid64,
														 std::max<long long>(stored[type - 1].bid, rs->GetInt64(9))};
								 });

			// A block lifted elsewhere (web panel, another server) has no row any more.
			// Session blocks never had one, so they stay.
			// Nor has a block whose insert is still queued.
			for (int type : {COMM_MUTE, COMM_GAG})
			{
				CommBlock &block = Block(*player, type);
				if (const Stored &row = stored[type - 1]; row.bid)
				{
					ApplyStoredBlock(slot, type, row.remaining, row.reason.c_str(), row.issuerImmunity, row.issuerSteamid64);
					block.bid = row.bid;
					continue;
				}
				if (!liftMissing || !block.active || block.session || HasPendingComm(steamid64, type))
				{
					continue;
				}
				block = CommBlock();
				FireLift(slot, type, -1);
				CS2A_PrintToChatT(slot, kPhrases[type - 1].selfLift);
				MMU_LOG_INFO("%s for \"%s\" no longer in the database, lifted.\n", type == COMM_MUTE ? "Mute" : "Gag", player->name.c_str());
			}
		});
}

bool CS2ACommManager::IsGagged(int slot) const
{
	return ActiveBlocks(slot) & COMM_GAG;
}

bool CS2ACommManager::IsMuted(int slot) const
{
	return ActiveBlocks(slot) & COMM_MUTE;
}

int CS2ACommManager::ActiveBlocks(int slot) const
{
	const PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	return player ? (player->mute.active ? COMM_MUTE : 0) | (player->gag.active ? COMM_GAG : 0) : 0;
}

void CS2ACommManager::InsertComm(const char *authid, const char *name, int timeMinutes, const char *reason, int adminSlot, int type)
{
	if (!g_CS2ADatabase.IsInitialized())
	{
		MMU_LOG_WARN("Cannot insert comm: no database configured.\n");
		return;
	}

	int lengthSec = (timeMinutes > 0 && timeMinutes <= INT_MAX / 60) ? timeMinutes * 60 : 0;
	long long now = (long long)std::time(nullptr);
	// As in CS2ABanManager::InsertBan.
	const long long ends = std::min<long long>(now + lengthSec, INT_MAX);

	std::string query =
		str::Format("INSERT INTO %s_comms (authid, name, created, ends, length, reason, aid, adminIp, sid, type) "
					"VALUES ('%s', '%s', %lld, %lld, %d, '%s', %s, '%s', %s, %d)",
					g_CS2AConfig.database.prefix.c_str(), g_CS2ADatabase.Escape(authid).c_str(), g_CS2ADatabase.Escape(name ? name : "").c_str(), now,
					ends, lengthSec, g_CS2ADatabase.Escape(reason ? reason : "").c_str(), CS2A_AdminAidSql(adminSlot).c_str(),
					g_CS2ADatabase.Escape(CS2A_GetAdminIP(adminSlot).c_str()).c_str(), CS2A_ServerIdSql().c_str(), type);

	PendingComm pending;
	pending.authSuffix = ExtractAuthSuffix(authid);
	pending.type = type;
	pending.ends = lengthSec > 0 ? ends : 0;
	pending.reason = reason ? reason : "";
	CommBlock issuer;
	RecordIssuer(adminSlot, issuer);
	pending.issuerImmunity = issuer.issuerImmunity;
	pending.issuerSteamid64 = issuer.issuerSteamid64;
	std::erase_if(m_issuers, [now](const auto &entry) { return entry.second.ends != 0 && entry.second.ends <= now; });
	if (adminSlot >= 0)
	{
		m_issuers[IssuerKey(pending.authSuffix, type) + std::to_string(now)] = {issuer.issuerImmunity, issuer.issuerSteamid64, pending.ends};
	}

	const std::string note = "comm\t" + pending.authSuffix + "\t" + std::to_string(type) + "\t" + std::to_string(pending.ends) + "\t"
							 + std::to_string(pending.issuerImmunity) + "\t" + std::to_string(pending.issuerSteamid64) + "\t" + pending.reason;

	// Otherwise the block only lives until the player reconnects.
	g_CS2AOfflineQueue.Submit(query, m_pendingComms.Add(std::move(pending)), note);
}

void CS2ACommManager::ForgetPending(const std::string &authSuffix, int type)
{
	m_pendingComms.EraseIf([&](const PendingComm &c) { return c.type == type && c.authSuffix == authSuffix; });
	const std::string prefix = "comm\t" + authSuffix + "\t" + std::to_string(type) + "\t";
	g_CS2AOfflineQueue.Cancel([&prefix](const std::string &note) { return note.compare(0, prefix.size(), prefix) == 0; });
}

std::function<void()> CS2ACommManager::RestorePending(const std::string &note)
{
	std::stringstream ss(note);
	std::string kind, type, ends, immunity, issuer;
	PendingComm comm;
	if (!std::getline(ss, kind, '\t') || (kind != "comm" && kind != "uncomm") || !std::getline(ss, comm.authSuffix, '\t')
		|| !std::getline(ss, type, '\t'))
	{
		return nullptr;
	}
	comm.type = std::atoi(type.c_str());

	// Notes replay in queue order, so a later unblock undoes its block.
	if (kind == "uncomm")
	{
		ForgetPending(comm.authSuffix, comm.type);
		return nullptr;
	}

	if (!std::getline(ss, ends, '\t') || !std::getline(ss, immunity, '\t') || !std::getline(ss, issuer, '\t'))
	{
		return nullptr;
	}
	std::getline(ss, comm.reason);
	comm.ends = std::atoll(ends.c_str());
	comm.issuerImmunity = std::atoi(immunity.c_str());
	comm.issuerSteamid64 = std::strtoull(issuer.c_str(), nullptr, 10);
	return m_pendingComms.Add(std::move(comm));
}

bool CS2ACommManager::HasPendingComm(uint64_t steamid64, int type) const
{
	const std::string suffix = SteamID64ToSuffix(steamid64);
	return m_pendingComms.Any([&](const PendingComm &c) { return c.type == type && c.authSuffix == suffix; });
}

void CS2ACommManager::RemoveComm(const char *authid, int adminSlot, int type, long long bid)
{
	if (!g_CS2ADatabase.IsInitialized() || !authid)
	{
		return;
	}

	const std::string rawSuffix = ExtractAuthSuffix(std::string(authid));
	long long now = (long long)std::time(nullptr);
	const std::string targetMatch = g_CS2ADatabase.MatchAuth("authid", std::string(authid));

	const std::string bound = CS2A_LiftBound(bid);
	std::string query =
		str::Format("UPDATE %s_comms SET RemovedBy = %s, RemoveType = 'U', RemovedOn = %lld "
					"WHERE %s AND type = %d AND %s AND (length = '0' OR ends > %lld) AND RemoveType IS NULL",
					g_CS2AConfig.database.prefix.c_str(), CS2A_AdminAidSql(adminSlot).c_str(), now, targetMatch.c_str(), type, bound.c_str(), now);

	ForgetPending(rawSuffix, type);
	const std::string issuerKey = IssuerKey(rawSuffix, type);
	std::erase_if(m_issuers, [&issuerKey](const auto &entry) { return entry.first.compare(0, issuerKey.size(), issuerKey) == 0; });

	// Otherwise the next reload or reconnect reads the row back and puts the block on again.
	g_CS2AOfflineQueue.Submit(query, nullptr, "uncomm\t" + rawSuffix + "\t" + std::to_string(type) + "\t" + bound);
}

bool CS2ACommManager::Apply(int targetSlot, int type, int minutes, const char *reason, int adminSlot, bool persist)
{
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!target)
	{
		return false;
	}

	const bool mute = type == COMM_MUTE;
	const bool session = minutes < 0;
	const char *why = session ? (mute ? "Session mute" : "Session gag") : reason;
	if (mute ? g_CS2AForwards.FireOnMutePlayer(targetSlot, adminSlot, minutes, why)
			 : g_CS2AForwards.FireOnGagPlayer(targetSlot, adminSlot, minutes, why))
	{
		return false;
	}

	BumpGeneration(targetSlot);
	CommBlock &block = Block(*target, type);
	block.active = true;
	block.session = session;
	block.reason = why;
	block.expires = minutes > 0 ? Plat_FloatTime() + minutes * 60.0 : 0.0;
	block.bid = 0;
	RecordIssuer(adminSlot, block);

	if (persist && !session)
	{
		InsertComm(target->authid.c_str(), target->name.c_str(), minutes, reason, adminSlot, type);
	}

	const std::string logMsg = session
								   ? str::Format("Session-%s \"%s\" (%s)", mute ? "muted" : "gagged", target->name.c_str(), target->authid.c_str())
								   : str::Format("%s \"%s\" (%s) for %d min. Reason: %s", mute ? "Muted" : "Gagged", target->name.c_str(),
												 target->authid.c_str(), minutes, reason);
	CS2A_LogAction(adminSlot, logMsg.c_str());
	return true;
}

bool CS2ACommManager::Lift(int targetSlot, int type, int adminSlot, bool persist)
{
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!target)
	{
		return false;
	}

	CommBlock &block = Block(*target, type);
	// A row this server never loaded has no known issuer, so load it and let the next unblock check it.
	if (!block.active)
	{
		if (persist)
		{
			VerifyComms(targetSlot, target->steamid64);
		}
		return false;
	}

	FireLift(targetSlot, type, adminSlot);

	BumpGeneration(targetSlot);
	const long long bid = block.bid;
	block = CommBlock();

	if (persist)
	{
		RemoveComm(target->authid.c_str(), adminSlot, type, bid);
	}

	CS2A_LogAction(adminSlot,
				   str::Format("%s \"%s\" (%s)", type == COMM_MUTE ? "Unmuted" : "Ungagged", target->name.c_str(), target->authid.c_str()).c_str());
	return true;
}

int CS2ACommManager::BlockPlayer(int targetSlot, int types, int minutes, const char *reason, int adminSlot, bool persist)
{
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	types &= COMM_SILENCE & ~ActiveBlocks(targetSlot);
	// A bot has no SteamID for the comms row.
	if (!target || target->fakePlayer || !types)
	{
		return 0;
	}
	// Lengths are stored in seconds.
	if (minutes > INT_MAX / 60)
	{
		MMU_LOG_WARN("Block length %d min is out of range, block not added.\n", minutes);
		return 0;
	}

	const std::string why = CS2A_CleanReason(reason, ActionName(types, "Silenced", "Muted", "Gagged"));
	if (types == COMM_SILENCE && g_CS2AForwards.FireOnSilencePlayer(targetSlot, adminSlot, minutes, minutes < 0 ? "Session silence" : why.c_str()))
	{
		return 0;
	}

	int applied = 0;
	for (int type : {COMM_MUTE, COMM_GAG})
	{
		if ((types & type) && Apply(targetSlot, type, minutes, why.c_str(), adminSlot, persist))
		{
			applied |= type;
		}
	}
	if (!applied)
	{
		return 0;
	}

	const BlockPhrases &phrases = kPhrases[applied - 1];
	auto adminName = [adminSlot](int viewer) { return g_CS2APlayerManager.GetAdminName(adminSlot, viewer); };
	if (minutes < 0)
	{
		CS2A_PrintToChatT(targetSlot, phrases.selfSession);
		CS2A_ChatToAllEach([&](int s) { CS2A_PrintToChatT(s, phrases.allSession, adminName(s).c_str(), target->name.c_str()); });
	}
	else if (minutes == 0)
	{
		CS2A_PrintToChatT(targetSlot, phrases.selfPermanent, CS2A_TranslateReason(targetSlot, why).c_str());
		CS2A_ChatToAllEach(
			[&](int s)
			{ CS2A_PrintToChatT(s, phrases.allPermanent, adminName(s).c_str(), target->name.c_str(), CS2A_TranslateReason(s, why).c_str()); });
	}
	else
	{
		CS2A_PrintToChatT(targetSlot, phrases.self, CS2A_FormatDuration(targetSlot, minutes).c_str(), CS2A_TranslateReason(targetSlot, why).c_str());
		CS2A_ChatToAllEach(
			[&](int s)
			{
				CS2A_PrintToChatT(s, phrases.all, adminName(s).c_str(), target->name.c_str(), CS2A_FormatDuration(s, minutes).c_str(),
								  CS2A_TranslateReason(s, why).c_str());
			});
	}
	const char *action =
		minutes < 0 ? ActionName(applied, "Session Silence", "Session Mute", "Session Gag") : ActionName(applied, "Silence", "Mute", "Gag");
	g_CS2ADiscord.NotifyOnPlayer(action, CS2ADiscord::Capture(adminSlot, targetSlot), minutes < 0 ? nullptr : why.c_str(), minutes < 0 ? -1 : minutes,
								 CS2ADiscord::kColorRestrict);
	return applied;
}

int CS2ACommManager::UnblockPlayer(int targetSlot, int types, int adminSlot, bool persist)
{
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!target || !(types & COMM_SILENCE))
	{
		return 0;
	}

	if (types == COMM_SILENCE && (target->mute.active || target->gag.active))
	{
		g_CS2AForwards.FireOnUnsilencePlayer(targetSlot, adminSlot);
	}

	int lifted = 0;
	for (int type : {COMM_MUTE, COMM_GAG})
	{
		if ((types & type) && Lift(targetSlot, type, adminSlot, persist))
		{
			lifted |= type;
		}
	}
	if (lifted)
	{
		CS2A_PrintToChatT(targetSlot, kPhrases[lifted - 1].selfLift);
		CS2A_ChatToAllEach(
			[&](int s)
			{ CS2A_PrintToChatT(s, kPhrases[lifted - 1].allLift, g_CS2APlayerManager.GetAdminName(adminSlot, s).c_str(), target->name.c_str()); });
		g_CS2ADiscord.NotifyOnPlayer(ActionName(lifted, "Unsilence", "Unmute", "Ungag"), CS2ADiscord::Capture(adminSlot, targetSlot), nullptr, -1,
									 CS2ADiscord::kColorLift);
	}
	return lifted;
}

void CS2ACommManager::CheckExpiredComms()
{
	double curtime = Plat_FloatTime();

	for (int i = 0; i < MAXPLAYERS; i++)
	{
		PlayerInfo *player = g_CS2APlayerManager.Get(i);
		if (!player)
		{
			continue;
		}

		for (int type : {COMM_MUTE, COMM_GAG})
		{
			CommBlock &block = Block(*player, type);
			if (!block.active || block.session || block.expires <= 0.0 || curtime < block.expires)
			{
				continue;
			}
			block = CommBlock();
			FireLift(i, type, -1);
			const bool mute = type == COMM_MUTE;
			CS2A_PrintToChatT(i, mute ? "Your mute has expired.\n" : "Your gag has expired.\n");
			MMU_LOG_INFO("%s expired for \"%s\" (%s).\n", mute ? "Mute" : "Gag", player->name.c_str(), player->authid.c_str());
		}
	}
}

void CS2ACommManager::PrintCommsStatus(int targetSlot, int callerSlot)
{
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!target)
	{
		CS2A_ReplyToCommandT(callerSlot, "Invalid target.\n");
		return;
	}

	CS2A_ReplyToCommandT(callerSlot, "Comm status for \"%s\" (%s):\n", target->name.c_str(), target->authid.c_str());

	struct StatusPhrases
	{
		const char *session;
		const char *timed;
		const char *permanent;
		const char *none;
	};

	static const StatusPhrases kStatus[] = {
		{"  Muted: Session only\n", "  Muted: %s remaining. Reason: %s\n", "  Muted: Permanent. Reason: %s\n", "  Muted: No\n"},
		{"  Gagged: Session only\n", "  Gagged: %s remaining. Reason: %s\n", "  Gagged: Permanent. Reason: %s\n", "  Gagged: No\n"},
	};

	for (int type : {COMM_MUTE, COMM_GAG})
	{
		const CommBlock &block = Block(*target, type);
		const StatusPhrases &phrases = kStatus[type - 1];
		if (!block.active)
		{
			CS2A_ReplyToCommandT(callerSlot, phrases.none);
		}
		else if (block.session)
		{
			CS2A_ReplyToCommandT(callerSlot, phrases.session);
		}
		else if (block.expires > 0.0)
		{
			CS2A_ReplyToCommandT(callerSlot, phrases.timed, CS2A_FormatRemaining(callerSlot, block.expires - Plat_FloatTime()).c_str(),
								 CS2A_TranslateReason(callerSlot, block.reason).c_str());
		}
		else
		{
			CS2A_ReplyToCommandT(callerSlot, phrases.permanent, CS2A_TranslateReason(callerSlot, block.reason).c_str());
		}
	}
}

void CS2ACommManager::ListComms(int callerSlot, const char *authid)
{
	const char *prefix = g_CS2AConfig.database.prefix.c_str();

	std::string query = str::Format("SELECT c.created, a.user, c.length, c.type, "
									"c.RemoveType, c.reason, c.ends, c.aid, c.adminIp "
									"FROM %s_comms c LEFT JOIN %s_admins a ON a.aid = c.aid "
									"WHERE %s ORDER BY c.created DESC LIMIT 10",
									prefix, prefix, g_CS2ADatabase.MatchAuth("c.authid", std::string(authid)).c_str());

	const std::string who = authid;
	CS2A_ListHistory(
		callerSlot, query,
		[callerSlot, who]()
		{
			CS2A_ReplyToCommandT(callerSlot, "Comm history for %s (last 10):\n", who.c_str());
			CS2A_ReplyToCommandT(callerSlot, "  %-12s %-16s %-6s %-12s %-4s %s\n", CS2A_Translate(callerSlot, "Date").c_str(),
								 CS2A_Translate(callerSlot, "Admin").c_str(), CS2A_Translate(callerSlot, "Type").c_str(),
								 CS2A_Translate(callerSlot, "Length").c_str(), "R", CS2A_Translate(callerSlot, "Reason").c_str());
		},
		[callerSlot](ISQLResult *rs)
		{
			const std::string admin = CS2A_HistoryAdmin(callerSlot, rs->GetString(1), rs->GetInt(7), rs->GetString(8));
			const int length = rs->GetInt(2);
			int type = rs->GetInt(3);
			const char *reason = rs->GetString(5);

			const std::string typeStr = (type == COMM_MUTE)  ? CS2A_Translate(callerSlot, "Mute")
										: (type == COMM_GAG) ? CS2A_Translate(callerSlot, "Gag")
															 : "?";
			CS2A_ReplyToCommandT(callerSlot, "  %-12s %-16s %-6s %-12s %-4s %s\n", CS2A_FormatDate(rs->GetInt64(0)).c_str(), admin.c_str(),
								 typeStr.c_str(), CS2A_FormatLength(callerSlot, length).c_str(),
								 CS2A_HistoryStatus(rs->GetString(4), length, rs->GetInt64(6)), reason ? reason : "");
		},
		[callerSlot, who]() { CS2A_ReplyToCommandT(callerSlot, "No comm blocks found for %s.\n", who.c_str()); });
}
