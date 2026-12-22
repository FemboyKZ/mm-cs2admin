#include "history.h"
#include "utils/str.h"
#include "src/chat/print.h"
#include "src/comm/block.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/lang/translations.h"
#include "src/player/manager.h"
#include "src/utils/duration.h"

#include "interfaces/sql_mm/sql_mm.h"

#include <ctime>
#include <functional>

// The caller's slot can change hands while a list query is in flight, and the output would then go to whoever took it.
// The server console (slot -1) always prints.
static bool CallerStillThere(int callerSlot, uint64_t callerSteamid64)
{
	return callerSlot < 0 || g_CS2APlayerManager.GetHeldBy(callerSlot, callerSteamid64);
}

// Nothing is printed once the caller's slot changed hands.
static void ListHistory(int callerSlot, const std::string &query, std::function<void()> header, std::function<void(ISQLResult *row)> row,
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

// An admin missing from <prefix>_admins has aid 0 like the console, but an IP.
static std::string HistoryAdmin(int viewerSlot, const char *user, int aid, const char *adminIp)
{
	if (aid != 0 && user)
	{
		return user;
	}
	return CS2A_Translate(viewerSlot, aid == 0 && (!adminIp || !*adminIp) ? "Console" : "Unknown");
}

// The R column: its RemoveType, E for one that ran out (as SourceBans marks it), else blank.
static const char *HistoryStatus(const char *removeType, int length, long long ends)
{
	if (removeType && *removeType)
	{
		return removeType;
	}
	return length != 0 && ends <= static_cast<long long>(std::time(nullptr)) ? "E" : " ";
}

void CS2A_ListBans(int callerSlot, const std::string &authid, const std::string &ip)
{
	const std::string who = authid.empty() ? ip : authid;
	const std::string byIP = ip.empty() ? "" : " OR (b.type = 1 AND b.ip = '" + g_CS2ADatabase.Escape(ip.c_str()) + "')";
	const char *prefix = g_CS2AConfig.database.prefix.c_str();

	std::string query = str::Format("SELECT b.created, a.user, b.length, b.ends, "
									"b.RemoveType, b.reason, b.aid, b.adminIp "
									"FROM %s_bans b LEFT JOIN %s_admins a ON a.aid = b.aid "
									"WHERE (%s%s) ORDER BY b.created DESC LIMIT 10",
									prefix, prefix, g_CS2ADatabase.MatchAuth("b.authid", authid).c_str(), byIP.c_str());

	ListHistory(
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
			const std::string admin = HistoryAdmin(callerSlot, rs->GetString(1), rs->GetInt(6), rs->GetString(7));
			const int length = rs->GetInt(2);
			const char *reason = rs->GetString(5);
			CS2A_ReplyToCommandT(callerSlot, "  %-12s %-16s %-12s %-4s %s\n", CS2A_FormatDate(rs->GetInt64(0)).c_str(), admin.c_str(),
								 CS2A_FormatLength(callerSlot, length).c_str(), HistoryStatus(rs->GetString(4), length, rs->GetInt64(3)),
								 CS2A_TranslateReason(callerSlot, reason ? reason : "").c_str());
		},
		[callerSlot, who]() { CS2A_ReplyToCommandT(callerSlot, "No bans found for %s.\n", who.c_str()); });
}

void CS2A_ListComms(int callerSlot, const std::string &authid)
{
	const char *prefix = g_CS2AConfig.database.prefix.c_str();

	std::string query = str::Format("SELECT c.created, a.user, c.length, c.type, "
									"c.RemoveType, c.reason, c.ends, c.aid, c.adminIp "
									"FROM %s_comms c LEFT JOIN %s_admins a ON a.aid = c.aid "
									"WHERE %s ORDER BY c.created DESC LIMIT 10",
									prefix, prefix, g_CS2ADatabase.MatchAuth("c.authid", authid).c_str());

	ListHistory(
		callerSlot, query,
		[callerSlot, authid]()
		{
			CS2A_ReplyToCommandT(callerSlot, "Comm history for %s (last 10):\n", authid.c_str());
			CS2A_ReplyToCommandT(callerSlot, "  %-12s %-16s %-6s %-12s %-4s %s\n", CS2A_Translate(callerSlot, "Date").c_str(),
								 CS2A_Translate(callerSlot, "Admin").c_str(), CS2A_Translate(callerSlot, "Type").c_str(),
								 CS2A_Translate(callerSlot, "Length").c_str(), "R", CS2A_Translate(callerSlot, "Reason").c_str());
		},
		[callerSlot](ISQLResult *rs)
		{
			const std::string admin = HistoryAdmin(callerSlot, rs->GetString(1), rs->GetInt(7), rs->GetString(8));
			const int length = rs->GetInt(2);
			int type = rs->GetInt(3);
			const char *reason = rs->GetString(5);

			const std::string typeStr = (type == COMM_MUTE)  ? CS2A_Translate(callerSlot, "Mute")
										: (type == COMM_GAG) ? CS2A_Translate(callerSlot, "Gag")
															 : "?";
			CS2A_ReplyToCommandT(callerSlot, "  %-12s %-16s %-6s %-12s %-4s %s\n", CS2A_FormatDate(rs->GetInt64(0)).c_str(), admin.c_str(),
								 typeStr.c_str(), CS2A_FormatLength(callerSlot, length).c_str(),
								 HistoryStatus(rs->GetString(4), length, rs->GetInt64(6)),
								 CS2A_TranslateReason(callerSlot, reason ? reason : "").c_str());
		},
		[callerSlot, authid]() { CS2A_ReplyToCommandT(callerSlot, "No comm blocks found for %s.\n", authid.c_str()); });
}
