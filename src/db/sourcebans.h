#ifndef _INCLUDE_CS2A_SOURCEBANS_H_
#define _INCLUDE_CS2A_SOURCEBANS_H_

#include <cstdint>
#include <functional>
#include <string>

class ISQLResult;

// False when the hostip/hostport convars are missing.
bool CS2A_GetServerAddress(std::string &ip, int &port);

// This server's sid as SQL. With ServerId -1 a lookup by address, run when the row is written, 0 when not listed.
std::string CS2A_ServerIdSql();

// Logs this server's sid, and with allowAutoAdd (AutoAddServer) adds the row when none matches.
void CS2A_LookupServer(bool allowAutoAdd);

// The issuing admin's aid as SQL, 0 for one not in <prefix>_admins.
std::string CS2A_AdminAidSql(int adminSlot);

// Get admin's IP for DB logging (returns "" for console)
std::string CS2A_GetAdminIP(int adminSlot);

// The rows a lift covers as SQL, since the queue may send it when a newer ban or block is in place.
// Up to `bid`, else those made until now, which misses rows from a clock running ahead.
std::string CS2A_LiftBound(long long bid);

// To the server log and <prefix>_log.
void CS2A_LogAction(int adminSlot, const char *message, const char *title = "Admin Command");

// Nothing is called back without a database.
void CS2A_CheckHistory(uint64_t steamid64, const char *ip, std::function<void(int banCount, int muteCount, int gagCount)> callback);

// Nothing is printed once the caller's slot changed hands.
void CS2A_ListHistory(int callerSlot, const std::string &query, std::function<void()> header, std::function<void(ISQLResult *row)> row,
					  std::function<void()> none);

// Who placed a history row. An admin missing from <prefix>_admins has aid 0 like the console, but an IP.
std::string CS2A_HistoryAdmin(int viewerSlot, const char *user, int aid, const char *adminIp);

// A history row's R column: its RemoveType, E for one that ran out (as SourceBans marks it), else blank.
const char *CS2A_HistoryStatus(const char *removeType, int length, long long ends);

#endif // _INCLUDE_CS2A_SOURCEBANS_H_
