#ifndef _INCLUDE_CS2A_TAG_MANAGER_H_
#define _INCLUDE_CS2A_TAG_MANAGER_H_

#include "src/common.h"

#include <cstdint>
#include <string>
#include <vector>

// What a tag matches a player on.
enum class TagMatch
{
	SteamID,  // exact SteamID, given in any format
	IP,       // exact IP, no mask support
	Flag,     // holds any one of the admin flags in the value
	Group,    // admin's group name
	Immunity, // immunity at or above the value
};

struct TagDef
{
	std::string id;  // section name, what !tag takes and what the DB stores
	std::string key; // id lowercased, for lookups
	TagMatch match = TagMatch::Flag;
	// Highest wins when a player matches several tags and hasn't picked one.
	int priority = 0;

	// Parsed match value. Only the field matching `match` is meaningful.
	uint64_t steamid64 = 0;
	std::string ip;
	uint32_t flags = 0;
	std::string group; // lowercased
	int immunity = 0;

	std::string chatTag;   // {tag}, color tags allowed
	std::string nameColor; // {namecolor}, empty falls back to the player's team color
	std::string msgColor;  // {msgcolor}, empty falls back to {default}
	std::string boardTag;  // scoreboard clan tag
};

class CS2ATagManager
{
public:
	// Registers on our own forwards, whose Shutdown undoes it.
	void Init();

	// Load cfg/cs2admin/tags.cfg, replacing whatever was loaded before.
	void LoadTags();

	// Tags this player matches, best first. Empty when they match none.
	std::vector<const TagDef *> EligibleFor(int slot) const;

	// The tag to show for this player, or null for none.
	// Honours their pick when they have one, else the highest priority match.
	const TagDef *Resolve(int slot) const;

	// Look up a loaded tag by id, or null.
	const TagDef *FindTag(const char *id) const;

	// Pick a tag by id, or "" to show none. Returns false when the player isn't eligible for it.
	// Persists the pick and refreshes the scoreboard tag.
	bool SelectTag(int slot, const char *id);

	// Load this player's stored pick. Call once they have a SteamID.
	void LoadPlayerPref(int slot, uint64_t steamid64);

	// Push the resolved tag to the scoreboard. No-op unless LeaderboardTags is on.
	void UpdateClanTag(int slot);

	// Re-apply every connected player's clan tag, e.g. after a reload.
	void UpdateAllClanTags();

	// Put our tag back wherever the engine replaced it. Call every frame.
	void ReassertClanTags();

	// Drop every cs2kz clan tag override we set, so its rank tags come back once we unload.
	void ReleaseClanTags();

	void OnClientDisconnect(int slot);

private:
	void ApplyLoadedPref(int slot, const char *tagId, bool disabled);
	// Put the pre-override clan symbol back, see m_originalClan.
	void RestoreClan(int slot);
	// UpdateClanTag without the scoreboard refresh.
	void ApplyClanTag(int slot);

	bool PlayerMatches(int slot, const TagDef &tag) const;
	void SavePlayerPref(int slot);

	std::vector<TagDef> m_tags;

	// Per slot pick. Empty means unset, so Resolve falls back to priority.
	std::string m_selected[MAXPLAYERS];
	// Player explicitly chose to show no tag, which is not the same as unset.
	bool m_tagDisabled[MAXPLAYERS] = {};

	// Bumped so an older LoadPlayerPref answer can be dropped.
	uint32_t m_prefGeneration[MAXPLAYERS] = {};
	// Picked while the database was down.
	bool m_prefUnsaved[MAXPLAYERS] = {};

	// Backing storage for the clan tag. See CCSPlayerController::SetClan.
	char m_clanTag[MAXPLAYERS][64] = {};

	// The clan symbol the controller carried before our first override.
	// m_szClan keeps the bare pointer it is handed, so clearing a tag has to restore this engine-owned one.
	// Anything of ours, an empty literal included, would dangle the moment this plugin unloads.
	CUtlSymbolLarge m_originalClan[MAXPLAYERS] = {};
	bool m_clanCaptured[MAXPLAYERS] = {};
};

extern CS2ATagManager g_CS2ATagManager;

// Whether tags actually reach players right now, rather than merely being asked for in the config.
// Each is off when another plugin owns that surface, and the two answer separately because a plugin can own one without the other.
bool CS2A_ChatTagsActive();
bool CS2A_BoardTagsActive();

#endif // _INCLUDE_CS2A_TAG_MANAGER_H_
