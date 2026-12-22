#ifndef _INCLUDE_CS2A_COMM_MANAGER_H_
#define _INCLUDE_CS2A_COMM_MANAGER_H_

#include "src/common.h"
#include "src/utils/pending_store.h"

#include <string>
#include <functional>
#include <unordered_map>

// Comm punishment types for mute/gag DB entries
enum CommPunishType
{
	COMM_NONE = 0,
	COMM_MUTE = 1, // Voice mute
	COMM_GAG = 2,  // Chat gag
	COMM_SILENCE = COMM_MUTE | COMM_GAG,
};

class ISQLQuery;

class CS2ACommManager
{
public:
	// Check if a connecting player has active mute/gag.
	// Called after player is connected and DB is available.
	// liftMissing false keeps a block that has no row.
	void VerifyComms(int slot, uint64_t steamid64, bool liftMissing = true);

	// minutes 0 is permanent, -1 a session block (no DB record, ends on disconnect).
	// persist false skips the DB write, for web panel commands whose row already exists.
	// A block the player already has is left as it is, as in SourceComms.
	// Returns the COMM_MUTE/COMM_GAG bits that applied, since a forward can block either half.
	int BlockPlayer(int targetSlot, int types, int minutes, const char *reason, int adminSlot, bool persist = true);

	// Returns the bits that were lifted.
	int UnblockPlayer(int targetSlot, int types, int adminSlot, bool persist = true);

	// Rebuilds a pending block from its queue note, null for other notes.
	std::function<void()> RestorePending(const std::string &note);

	// SourceComms' unblock rule. The issuer, the console, the cheats flag,
	// or at least the issuer's immunity unless DisableUnblockImmunityCheck is set.
	bool CanLiftBlock(int callerSlot, int targetSlot, int type) const;

	// MaxMinutes check, 0 = permanent. The console and the cheats flag are exempt.
	bool IsAllowedLength(int callerSlot, int minutes) const;

	// Check and auto-expire timed comm blocks. Called periodically from GameFrame.
	void CheckExpiredComms();

	// Print comm status for a player (used by !comms command)
	void PrintCommsStatus(int targetSlot, int callerSlot);

	// Display comm history for a player ingame (!listcomms)
	void ListComms(int callerSlot, const char *authid);

	bool IsGagged(int slot) const;
	bool IsMuted(int slot) const;
	int ActiveBlocks(int slot) const;

private:
	void BumpGeneration(int slot)
	{
		if (mmu::ValidSlot(slot))
		{
			m_commGeneration[slot]++;
		}
	}

	// Apply or lift one block without announcing. Apply returns false when a forward blocked it.
	bool Apply(int targetSlot, int type, int minutes, const char *reason, int adminSlot, bool persist);
	bool Lift(int targetSlot, int type, int adminSlot, bool persist);

	void InsertComm(const char *authid, const char *name, int timeMinutes, const char *reason, int adminSlot, int type);
	void RemoveComm(const char *authid, int adminSlot, int type, long long bid);

	// A block from a comms row or a pending write. remaining is in seconds, 0 for permanent.
	static void ApplyStoredBlock(int slot, int type, int remaining, const char *reason, int issuerImmunity, uint64_t issuerSteamid64);

	// A block the database has not confirmed writing, like PendingBan.
	struct PendingComm
	{
		std::string authSuffix;
		int type = COMM_NONE;
		// Unix time, 0 for permanent.
		long long ends = 0;
		std::string reason;
		int issuerImmunity = 0;
		uint64_t issuerSteamid64 = 0;
	};

	bool HasPendingComm(uint64_t steamid64, int type) const;
	// Drops pending and queued blocks of `type`, like CS2ABanManager::ForgetPending.
	void ForgetPending(const std::string &authSuffix, int type);

	PendingStore<PendingComm> m_pendingComms;

	struct Issuer
	{
		int immunity = 0;
		uint64_t steamid64 = 0;
		long long ends = 0; // 0 for permanent
	};

	// Who placed a block, by authid suffix, type and created. A row has no aid for a flat-file admin.
	std::unordered_map<std::string, Issuer> m_issuers;

	// Bumped whenever an admin applies or lifts a block, so an older VerifyComms answer can be dropped.
	uint32_t m_commGeneration[MAXPLAYERS] = {};
};

extern CS2ACommManager g_CS2ACommManager;

#endif // _INCLUDE_CS2A_COMM_MANAGER_H_
