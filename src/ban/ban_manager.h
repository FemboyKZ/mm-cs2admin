#ifndef _INCLUDE_CS2A_BAN_MANAGER_H_
#define _INCLUDE_CS2A_BAN_MANAGER_H_

#include "src/common.h"
#include <string>
#include <functional>
#include <vector>

class ISQLQuery;

class CS2ABanManager
{
public:
	// Check if a connecting player is banned. Called from OnClientConnected.
	// Callback receives (isBanned, banReason).
	void VerifyBan(int slot, uint64_t steamid64, const char *ip, std::function<void(bool banned, const std::string &reason)> callback);

	// VerifyBan, kicking a banned player. onClear runs for one who is not and still holds the slot.
	void EnforceBan(int slot, uint64_t steamid64, const char *ip, std::function<void()> onClear = nullptr);

	// Call every frame.
	void RunFrame();

	// Ban a player by SteamID.
	// time = ban duration in minutes (0 = permanent).
	// adminSlot = slot of admin issuing ban (-1 for console/rcon).
	// Returns false when the target is gone or a forward blocked the ban.
	bool BanPlayer(int targetSlot, int time, const char *reason, int adminSlot);

	// Ban by SteamID string (for offline bans / addban).
	// Returns false when there is no database to write to or a forward blocked it.
	bool AddBan(const char *authid, int time, const char *reason, int adminSlot);

	// Ban by IP address. Returns false when there is no database to write to or a forward blocked it.
	bool BanIP(const char *ip, int time, const char *reason, int adminSlot);

	// Unban by SteamID. Returns false when there is no database to write to.
	bool Unban(const char *authid, int adminSlot);

	// Unban by IP. Returns false when there is no database to write to.
	bool UnbanIP(const char *ip, int adminSlot);

	// Returns false when the target is gone or a forward blocked it.
	bool KickPlayer(int targetSlot, int adminSlot, const char *reason);

	// Console notice before a ban kick, plus the website when set.
	static void PrintBanNotice(int slot, const char *reason);

	// Check player's ban/comm history for connect-time admin notifications.
	void CheckHistory(uint64_t steamid64, const char *ip, std::function<void(int banCount, int muteCount, int gagCount)> callback);

	// IP sleuth: check if connecting player's IP matches banned IPs.
	void CheckSleuth(int slot, uint64_t steamid64, const char *ip);

	// Display ban history for a player ingame (!listbans)
	void ListBans(int callerSlot, const char *authid);

	// Rebuilds a pending ban from its queue note, null for other notes.
	std::function<void()> RestorePending(const std::string &note);

private:
	// Insert a ban row into the database.
	void InsertBan(const char *ip, const char *authid, const char *name, int timeMinutes, const char *reason, int adminSlot);

	// A ban the database has not confirmed writing. VerifyBan answers from these first,
	// so a ban holds while the DB is down or its row is still in the offline queue.
	struct PendingBan
	{
		uint64_t id = 0;
		// "Y:Z", empty for an IP ban.
		std::string authSuffix;
		// Empty for a SteamID ban.
		std::string ip;
		// Unix time, 0 for permanent.
		long long ends = 0;
		std::string reason;
	};

	// Returns the callback that drops it once written.
	std::function<void()> TrackPending(PendingBan ban);

	std::vector<PendingBan> m_pendingBans;
	uint64_t m_nextPendingId = 1;
	// VerifyBan answers held for RunFrame.
	std::vector<std::function<void()>> m_dueAnswers;
};

extern CS2ABanManager g_CS2ABanManager;

std::string CS2A_FormatDate(long long unixTime);
std::string CS2A_FormatLength(int slot, int seconds);
// Nothing is printed once the caller's slot changed hands.
void CS2A_ListHistory(int callerSlot, const std::string &query, std::function<void(ISQLQuery *result)> print);

#endif // _INCLUDE_CS2A_BAN_MANAGER_H_
