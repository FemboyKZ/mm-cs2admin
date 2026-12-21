#ifndef _INCLUDE_CS2A_PLAYER_MANAGER_H_
#define _INCLUDE_CS2A_PLAYER_MANAGER_H_

#include "src/common.h"
#include "game/players.h"
#include <string>
#include <vector>

struct CommBlock
{
	bool active = false;
	bool session = false; // Session-only (no DB record)
	double expires = 0.0; // Plat_FloatTime when it expires (0 = permanent/session)
	std::string reason;
	// Who placed it, for the unblock immunity check. A steamid64 of 0 is the console.
	int issuerImmunity = 0;
	uint64_t issuerSteamid64 = 0;
};

struct PlayerInfo : mmu::Player
{
	std::string authid; // "STEAM_0:X:Y"

	CommBlock mute;
	CommBlock gag;

	// Report system
	double lastReportTime = 0.0;

	// Chat flood tracking
	double lastChatTime = 0.0;
	int chatMessageCount = 0;
};

// Disconnected player record for !listdc
struct DisconnectedPlayer
{
	std::string name;
	uint64_t steamid64 = 0;
	std::string ip;
	double disconnectTime = 0.0;
};

class CS2APlayerManager : public mmu::Players<PlayerInfo>
{
public:
	void OnClientConnected(int slot, const char *name, uint64_t xuid, const char *address, bool fakePlayer);
	void OnClientDisconnect(int slot);
	// Players::OnLateLoad, plus what it leaves out: bots, authids and names.
	void OnLateLoad();

	int FindSlotBySteamID64(uint64_t steamid64);

	// The player in `slot` if it is still `steamid64`, for an answer that arrives after the slot may have changed hands.
	PlayerInfo *GetHeldBy(int slot, uint64_t steamid64);

	// Get admin's display name for announcements (returns "Console" for console)
	std::string GetAdminName(int adminSlot);

	// Disconnected player tracking
	void AddDisconnectedPlayer(const PlayerInfo &player);

	const std::vector<DisconnectedPlayer> &GetDisconnectedPlayers() const
	{
		return m_disconnected;
	}

private:
	// The last 20, oldest first.
	std::vector<DisconnectedPlayer> m_disconnected;
	static const int MAX_DISCONNECTED = 20;
};

extern CS2APlayerManager g_CS2APlayerManager;

// The issuing admin's aid as SQL, 0 for one not in <prefix>_admins.
std::string CS2A_AdminAidSql(int adminSlot);

// Shared utility: get admin's IP for DB logging (returns "" for console)
std::string CS2A_GetAdminIP(int adminSlot);

// Target result: a list of matched player slots.
struct TargetResult
{
	std::vector<int> slots;
	std::string error;          // Nonempty if targeting failed
	bool isMultiTarget = false; // True if @all, @t, @ct etc.
};

// Player(s) by pattern, see mmu::FindTargets.
TargetResult CS2A_FindTargets(int callerSlot, const char *pattern);

// Single target function. Returns slot or -1.
int CS2A_FindTarget(int callerSlot, const char *pattern);
// CS2A_FindTarget without the error reply.
int CS2A_ResolveTarget(const char *pattern);
void CS2A_ReplyTargetError(int callerSlot, const std::string &error);

#endif // _INCLUDE_CS2A_PLAYER_MANAGER_H_
