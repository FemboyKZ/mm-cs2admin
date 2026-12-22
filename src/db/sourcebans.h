#ifndef _INCLUDE_CS2A_SOURCEBANS_H_
#define _INCLUDE_CS2A_SOURCEBANS_H_

#include <cstdint>
#include <functional>
#include <string>

// False when the hostip/hostport convars are missing.
bool CS2A_GetServerAddress(std::string &ip, int &port);

// This server's sid as SQL. With ServerId -1 a lookup by address, run when the row is written, 0 when not listed.
std::string CS2A_ServerIdSql();

// Logs this server's sid, and with allowAutoAdd (AutoAddServer) adds the row when none matches.
void CS2A_LookupServer(bool allowAutoAdd);

// The issuing admin's aid as SQL, 0 for one not in <prefix>_admins.
std::string CS2A_AdminAidSql(int adminSlot);

// A ban or comms row's time columns for a length in minutes, 0 for permanent.
struct CS2ARowTimes
{
	long long created;
	long long ends;
	int length; // seconds
};

CS2ARowTimes CS2A_RowTimes(int minutes);

// Get admin's IP for DB logging (returns "" for console)
std::string CS2A_GetAdminIP(int adminSlot);

// The rows a lift covers as SQL, since the queue may send it when a newer ban or block is in place.
// Up to `bid`, else those made until `asked`, the time of the lift, which misses rows from a clock running ahead.
std::string CS2A_LiftBound(long long bid, long long asked);

// To the server log and <prefix>_log. The row is dropped while the database is unreachable, the queue's room is for bans and blocks.
void CS2A_LogAction(int adminSlot, const char *message, const char *title = "Admin Command");

// Nothing is called back without a database.
void CS2A_CheckHistory(uint64_t steamid64, const char *ip, std::function<void(int banCount, int muteCount, int gagCount)> callback);

#endif // _INCLUDE_CS2A_SOURCEBANS_H_
