#include "manager.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/admin/manager.h"
#include "src/chat/print.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/player/manager.h"

#include "interfaces/sql_mm/sql_mm.h"

#include <algorithm>
#include <climits>
#include <ctime>

void CS2ABanManager::CheckSleuth(int slot, uint64_t steamid64, const char *ip)
{
	if (!g_CS2ADatabase.IsConnected() || g_CS2AConfig.sleuth.action <= 0 || !ip || !*ip)
	{
		return;
	}

	// Not PlayerHasFlag, those rights wait for !adminpass.
	AdminEntry admin;
	if (g_CS2AConfig.sleuth.adminBypass && g_CS2AAdminManager.LookupAdmin(SteamID64ToAuthId(steamid64).c_str(), admin)
		&& CS2AAdminManager::HasFlag(admin.flags, CS2ADMIN_FLAG_BAN))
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
							 player->sleuthChecked = true;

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

							 int action = g_CS2AConfig.sleuth.action;

							 if (action == 4)
							 {
								 if (!player->sleuthShown)
								 {
									 player->sleuthShown = true;
									 CS2A_ChatToAdminsT("WARNING: Player \"%s\" (%s) has %d matching IP ban(s).\n", player->name.c_str(),
														player->authid.c_str(), count);
								 }
								 return;
							 }

							 if (action == 5)
							 {
								 MMU_LOG_INFO("Sleuth: kicking \"%s\" - %d IP bans found.\n", player->name.c_str(), count);
								 g_CS2ABanManager.KickPlayer(slot, -1, str::Format("Sleuth: %d matching IP ban(s)", count).c_str());
								 return;
							 }

							 int banTime = 0;
							 // Under a minute must not become 0, which is permanent.
							 const int minutes = originalLength == 0 ? 0 : std::max(1, originalLength / 60);
							 if (action == 1)
							 {
								 banTime = minutes; // original length
							 }
							 else if (action == 2)
							 {
								 banTime = g_CS2AConfig.sleuth.banMinutes;
							 }
							 else if (action == 3)
							 {
								 // double, permanent once that no longer fits
								 banTime = minutes > INT_MAX / 120 ? 0 : minutes * 2;
							 }

							 const std::string name = player->name;
							 const std::string authid = player->authid;
							 const std::string reason = str::Format("Sleuth auto-ban: %d matching IP ban(s)", count);
							 if (!g_CS2ABanManager.BanPlayer(slot, banTime, reason.c_str(), -1))
							 {
								 return;
							 }
							 CS2A_ChatToAdminsT("Sleuth auto-banned \"%s\" (%s) - %d IP ban(s) found.\n", name.c_str(), authid.c_str(), count);
						 });
}
