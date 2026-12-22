#ifndef _INCLUDE_CS2A_HISTORY_H_
#define _INCLUDE_CS2A_HISTORY_H_

#include <functional>
#include <string>

class ISQLResult;

// Nothing is printed once the caller's slot changed hands.
void CS2A_ListHistory(int callerSlot, const std::string &query, std::function<void()> header, std::function<void(ISQLResult *row)> row,
					  std::function<void()> none);

// Who placed a history row. An admin missing from <prefix>_admins has aid 0 like the console, but an IP.
std::string CS2A_HistoryAdmin(int viewerSlot, const char *user, int aid, const char *adminIp);

// A history row's R column: its RemoveType, E for one that ran out (as SourceBans marks it), else blank.
const char *CS2A_HistoryStatus(const char *removeType, int length, long long ends);

#endif // _INCLUDE_CS2A_HISTORY_H_
