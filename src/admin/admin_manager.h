#ifndef _INCLUDE_CS2A_ADMIN_MANAGER_H_
#define _INCLUDE_CS2A_ADMIN_MANAGER_H_

#include <string>
#include <vector>
#include <unordered_map>
#include <functional>
#include <cstdint>
#include "src/common.h"

class ISQLQuery;

// Admin flag bits, mirrors SourceMod's admin flag letters a-z
enum AdminFlag : uint32_t
{
	ADMFLAG_NONE = 0,
	ADMFLAG_RESERVATION = (1 << 0), // a - Reserved slot
	ADMFLAG_GENERIC = (1 << 1),     // b - Generic admin
	ADMFLAG_KICK = (1 << 2),        // c - Kick
	ADMFLAG_BAN = (1 << 3),         // d - Ban
	ADMFLAG_UNBAN = (1 << 4),       // e - Unban
	ADMFLAG_SLAY = (1 << 5),        // f - Slay
	ADMFLAG_CHANGEMAP = (1 << 6),   // g - Map change
	ADMFLAG_CONVARS = (1 << 7),     // h - ConVar access
	ADMFLAG_CONFIG = (1 << 8),      // i - Config
	ADMFLAG_CHAT = (1 << 9),        // j - Chat commands
	ADMFLAG_VOTE = (1 << 10),       // k - Vote
	ADMFLAG_PASSWORD = (1 << 11),   // l - Password
	ADMFLAG_RCON = (1 << 12),       // m - RCON
	ADMFLAG_CHEATS = (1 << 13),     // n - Cheats
	ADMFLAG_CUSTOM1 = (1 << 14),    // o - Custom 1
	ADMFLAG_CUSTOM2 = (1 << 15),    // p - Custom 2
	ADMFLAG_CUSTOM3 = (1 << 16),    // q - Custom 3
	ADMFLAG_CUSTOM4 = (1 << 17),    // r - Custom 4
	ADMFLAG_CUSTOM5 = (1 << 18),    // s - Custom 5
	ADMFLAG_CUSTOM6 = (1 << 19),    // t - Custom 6
	ADMFLAG_ROOT = (1 << 25),       // z - Root (all access)
};

// Override rule, mirrors SourceMod's OverrideRule
enum OverrideRule
{
	Command_Allow = 0,
	Command_Deny = 1,
};

// Info about a single admin entry (from DB or flat file)
struct AdminEntry
{
	std::string identity; // SteamID "STEAM_0:X:Y"
	uint64_t steamid64 = 0;
	int adminId = 0; // SBPP database admin ID (aid)
	std::string name;
	std::vector<std::string> groups; // Override precedence order, flat-file groups before DB ones
	uint32_t flags = 0;              // Bitfield of AdminFlag
	int immunity = 0;
	std::string password;
};

// Info about a server group
struct AdminGroup
{
	int id = 0; // DB primary key (sb_srvgroups.id)
	std::string name;
	uint32_t flags = 0;
	int immunity = 0;

	// Per group command overrides: key = "cmd:<name>" or "grp:<name>", value = allow/deny
	std::unordered_map<std::string, OverrideRule> overrides;
};

class CS2AAdminManager
{
public:
	// Convert a flag string like "abcde" to a bitmask
	static uint32_t FlagsFromString(const char *flagStr);

	// Convert a bitmask to a flag string like "abcde"
	static std::string FlagsToString(uint32_t flags);

	// Lowercased. Commands also drop an sm_/mm_ prefix.
	static std::string CommandOverrideKey(const std::string &name);
	static std::string GroupOverrideKey(const std::string &name);

	// Skips duplicates.
	static void AddGroup(std::vector<std::string> &groups, const std::string &name);

	// Flags add up, the higher immunity wins, groups and overrides join, the first password set stays.
	static void MergeInto(AdminEntry &into, const AdminEntry &from);
	static void MergeInto(AdminGroup &into, const AdminGroup &from);

	// Check if a flag set includes a specific flag (root always passes)
	static bool HasFlag(uint32_t playerFlags, uint32_t requiredFlag);

	// Reload everything (flatfile + DB). Called on mm_admin_reload, map change, etc.
	void ReloadAdmins();

	// Apply loaded admin data to a connected player by slot.
	// Merges DB + flat-file entries for the same SteamID.
	void AssignAdminToPlayer(int slot);

	// Forget a slot's admin state, so the next player to take it does not inherit it.
	void ClearPlayerAdmin(int slot);

	enum class PasswordResult
	{
		// The slot has admin rights afterwards.
		Unlocked,
		Wrong,
		LockedOut,
	};

	// !adminpass.
	PasswordResult SubmitPassword(int slot, const std::string &password);

	// Merge the flat-file, DB and group data for a SteamID that need not be connected.
	// False when it is not an admin, in which case `out` still carries the normalized identity.
	bool LookupAdmin(const char *authid, AdminEntry &out) const;

	// Check if a connected player has a specific admin flag.
	bool PlayerHasFlag(int slot, uint32_t flag) const;

	// The console and root may target anyone, immunity 0 is open to all, otherwise strictly higher.
	bool CanTarget(int callerSlot, int targetImmunity) const;
	// Acting on yourself passes too.
	bool CanTargetSlot(int callerSlot, int targetSlot) const;

	// Check if a player can use a specific command, considering:
	// 1. Group overrides (sb_srvgroups_overrides), per-group allow/deny
	// 2. Global overrides (sb_overrides), redefine required flags
	// 3. Default flag check
	// commandName should be the command without prefix (e.g. "ban", "mute").
	// commandGroup is an optional command group name (e.g. "basebans").
	// defaultFlag is the default required flag if no override applies.
	bool CanPlayerUseCommand(int slot, const char *commandName, const char *commandGroup, uint32_t defaultFlag) const;

	// Get the admin entry for a connected player (merged), or nullptr.
	const AdminEntry *GetPlayerAdmin(int slot) const;

private:
	// The group and override loaders below fill the reload staging set,
	// so they only make sense as part of a ReloadAdmins pass.

	// Load flatfile admins from cfg/cs2admin/admins.cfg
	void LoadFlatFileAdmins();

	// Load SM-compatible admins_simple.ini from cfg/cs2admin/admins_simple.ini
	void LoadSimpleAdmins();

	// Load flat-file groups from cfg/cs2admin/admin_groups.cfg (SM-compatible KeyValues)
	void LoadFlatFileGroups();

	// Load flat-file global overrides from cfg/cs2admin/admin_overrides.cfg (SM-compatible KeyValues)
	void LoadFlatFileOverrides();

	// Load groups from the SBPP database, then load admins.
	// Calls the callback when all DB loading is done.
	void LoadDatabaseAdmins(uint32_t generation, std::function<void()> onComplete = nullptr);

	// Apply loaded admin data to all connected players.
	// Called after loading completes, or when DB is unavailable.
	void MergeAndApplyAll();

	// Each stage drops out without calling onComplete when `generation` is stale,
	// so an abandoned chain cannot write into the staging set a newer reload is filling.
	void LoadGroups(uint32_t generation, std::function<void()> onComplete);
	void LoadGroupOverrides(uint32_t generation, std::function<void()> onComplete);
	void LoadGlobalOverrides(uint32_t generation, std::function<void()> onComplete);
	void LoadAdminsFromDB(uint32_t generation, std::function<void()> onComplete);
	// Shared by the stages. `readRows` walks the result set and onComplete follows it, or a failed query.
	void RunLoadQuery(uint32_t generation, const char *query, const char *what, std::function<void(ISQLQuery *)> readRows,
					  std::function<void()> onComplete);
	// "cmd:<name>" or "grp:<name>" for a DB override row, empty for an unknown type.
	static std::string OverrideKeyForType(const char *type, const char *name);

	// Merge the flat files into the staging set, then swap it into the live set.
	void CommitLoadedData();
	void ApplyLoadedData();
	// The last good DB load, else the backup file.
	void UseLastGoodDbData();
	void MergeFlatFileAdmin(const AdminEntry &entry);

	// Release the reload lock and run a request that arrived mid-reload.
	void FinishReload();

	// BackupConfigs, on the staging set before the flat files merge in. Load is false without a backup file.
	void SaveBackup() const;
	bool LoadBackup();

	// Keeps a partial DB load from overwriting a good backup.
	bool m_loadingDbFailed = false;
	// m_dbAdmins holds a complete DB load or the backup, rather than nothing yet.
	bool m_haveDbData = false;

	// Flatfile admins (keyed by normalized SteamID)
	std::unordered_map<std::string, AdminEntry> m_flatFileAdmins;

	// DB admins (keyed by normalized SteamID)
	std::unordered_map<std::string, AdminEntry> m_dbAdmins;

	// Groups (keyed by group name)
	std::unordered_map<std::string, AdminGroup> m_groups;

	// Global command overrides: key = "cmd:<name>" or "grp:<name>", value = required flags
	std::unordered_map<std::string, uint32_t> m_globalOverrides;

	// m_groups and m_globalOverrides without the flat files.
	std::unordered_map<std::string, AdminGroup> m_dbGroups;
	std::unordered_map<std::string, uint32_t> m_dbGlobalOverrides;

	// Staging set for a reload in progress. Flat-file and DB loads both fill these,
	// and CommitLoadedData swaps them into the live maps above once the DB is done.
	// Permission checks keep reading the previous data until then.
	std::unordered_map<std::string, AdminEntry> m_loadingDbAdmins;
	std::unordered_map<std::string, AdminGroup> m_loadingGroups;
	std::unordered_map<int, std::string> m_loadingGroupIdToName;
	std::unordered_map<std::string, uint32_t> m_loadingGlobalOverrides;

	// A reload spans several async queries. Overlapping requests coalesce into one re-run.
	bool m_reloadInFlight = false;
	bool m_reloadPending = false;
	// Plat_FloatTime when the in-flight chain started. A failed query is only answered once a later one is,
	// so a chain that has been running longer than RELOAD_TIMEOUT is abandoned rather than waited on.
	double m_reloadStartTime = 0.0;
	// Bumped when a chain is abandoned, so its late callbacks cannot commit their staging data.
	uint32_t m_reloadGeneration = 0;

	static constexpr double RELOAD_TIMEOUT = 30.0;

	// What each slot gave to !adminpass.
	std::string m_playerPassword[MAXPLAYERS + 1];

	// Wrong tries by SteamID64, so a reconnect does not reset them. Cleared by a right one.
	struct PasswordFailures
	{
		int count = 0;
		double last = 0.0;
	};

	std::unordered_map<uint64_t, PasswordFailures> m_passwordFailures;
	static constexpr int MAX_PASSWORD_TRIES = 5;
	static constexpr double PASSWORD_LOCKOUT = 900.0;

	// Merged admin entries per connected player slot
	AdminEntry m_playerAdmins[MAXPLAYERS + 1];
	bool m_playerHasAdmin[MAXPLAYERS + 1] = {};
};

extern CS2AAdminManager g_CS2AAdminManager;

#endif // _INCLUDE_CS2A_ADMIN_MANAGER_H_
