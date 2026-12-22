#include "history.h"
#include "src/db/database.h"
#include "src/lang/translations.h"
#include "src/player/player_manager.h"
#include "src/utils/print_utils.h"

#include "interfaces/sql_mm/sql_mm.h"

#include <ctime>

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
