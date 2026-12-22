#ifndef _INCLUDE_CS2A_PLAYER_MANAGER_H_
#define _INCLUDE_CS2A_PLAYER_MANAGER_H_

#include "src/common.h"
#include "game/players.h"
#include <string>
#include <unordered_map>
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
	long long bid = 0; // The newest row it came from, 0 when not read from the database
};

struct PlayerInfo : mmu::Player
{
	std::string authid; // "STEAM_0:X:Y"

	CommBlock mute;
	CommBlock gag;

	// Chat flood tracking
	double lastChatTime = 0.0;
	int chatMessageCount = 0;

	bool sleuthChecked = false;
	bool historyShown = false;
	bool sleuthShown = false;
	// A ban, comm or sleuth query failed, CS2APlugin asks again.
	bool checkFailed = false;

	// What they gave to !adminpass.
	std::string adminPassword;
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
	// `left` false for a map change, which disconnects everyone.
	// The player then stays out of !listdc, and gets their comm blocks and admin password back on return.
	void OnClientDisconnect(int slot, bool left);
	// Players::OnLateLoad, plus what it leaves out: bots, authids and names.
	void OnLateLoad();

	int FindSlotBySteamID64(uint64_t steamid64);

	// The player in `slot` if it is still `steamid64`, for an answer that arrives after the slot may have changed hands.
	PlayerInfo *GetHeldBy(int slot, uint64_t steamid64);

	// Get admin's display name for announcements ("Console" for console, in the viewer's language)
	std::string GetAdminName(int adminSlot, int viewerSlot = -1);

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

	struct Carried
	{
		double since = 0.0;
		CommBlock mute;
		CommBlock gag;
		std::string adminPassword;
		bool historyShown = false;
		bool sleuthShown = false;
	};

	// By SteamID64.
	std::unordered_map<uint64_t, Carried> m_carried;
	// Seconds to come back in after a map change, a workshop map may have to download first.
	static constexpr double CARRY_TIME = 600.0;
};

extern CS2APlayerManager g_CS2APlayerManager;

#endif // _INCLUDE_CS2A_PLAYER_MANAGER_H_
