#ifndef _INCLUDE_CS2A_MAP_MANAGER_H_
#define _INCLUDE_CS2A_MAP_MANAGER_H_

#include "game/workshop.h"
#include "interfaces/cs2rockthevote/forwards.h"

#include <ISmmPlugin.h>

#include <cstdint>
#include <string>
#include <vector>

class ICS2RTV;

struct MapEntry
{
	std::string displayName; // What the user sees (e.g. "de_dust2" or "surf_nyx (Tier 1, Linear)")
	std::string mapName;     // Actual map name for ChangeLevel (e.g. "de_dust2", "surf_nyx")
	std::string workshopId;  // Workshop ID if any (empty for stock maps)
	bool isWorkshop = false;

	const std::string &Label() const
	{
		return displayName.empty() ? mapName : displayName;
	}
};

class CS2AMapManager
{
public:
	// Load maplist from cfg/maplist.txt
	void LoadMapList();
	void ReloadRtvMaps();

	// Find a map by partial map or display name. False if not found or ambiguous, outMatches then gets the ambiguous ones.
	bool FindMap(int slot, const std::string &input, MapEntry &out, std::string &error, std::vector<MapEntry> *outMatches = nullptr) const;

	// What `input` names: a listed map, a workshop id or a map file on disk.
	// error comes back in the language of `slot`, as it does from the lookups below.
	bool ResolveMap(int slot, const std::string &input, MapEntry &out, std::string &error, std::vector<MapEntry> *outMatches = nullptr) const;

	// Execute the map change. Returns true on success.
	// A workshop map that isn't on disk is downloaded first,
	// so success here can mean the change was accepted rather than already issued.
	bool ChangeMap(int slot, const MapEntry &map, std::string &error);

	// Drives a deferred workshop change. Call once per frame.
	void Tick();

	// True while a change is waiting on a workshop download.
	bool IsChangePending() const
	{
		return m_pending.Active();
	}

	// Drops a deferred change. The map already moved, so honouring it would be a surprise.
	void OnMapStart();

	// Also called from Unload.
	void ClearPendingChange();

	// An admin's map change outranks rtv. This drops its running vote or scheduled change,
	// and RefreshRtv's vote start hook keeps a new one from starting while ours is busy.
	void CancelRtvVote();

	// Call from AllPluginsLoaded, OnPluginLoad and, with the departing plugin's id, OnPluginUnload.
	void RefreshRtv(PluginId unloading = 0);

	bool HasRtv() const
	{
		return m_rtvForwards != nullptr;
	}

	// Call from Unload, rtv must not keep a callback into this binary.
	void ShutdownRtv();

	// The maps in menu order, see mmu::MapNameLess.
	std::vector<MapEntry> GetSortedMaps() const;

	// For an empty map list, names the list's source.
	const char *NoMapsPhrase() const;

	// mm-cs2rockthevote's interface. Not cached, rtv may unload.
	static ICS2RTV *Rtv();

private:
	// rtv's list while it is loaded, cfg/maplist.txt otherwise.
	std::vector<MapEntry> Maps() const;

	// Scan <gamedir>/maps for local map files populating m_localMaps.
	// Used as a fallback when the maplist misses.
	void ScanLocalMaps();

	// Partial-match input against m_localMaps, same rules as FindMap unless exactOnly.
	// Returns the full map name, "" if no match.
	std::string MatchLocalMap(int slot, const std::string &input, bool exactOnly, std::string &error) const;

	// host_workshop_map on an addon that isn't on disk drops the server onto the "error" map,
	// so an absent one is downloaded before the change is issued.
	// Refused while an earlier workshop change is still being worked on.
	bool BeginWorkshopChange(int slot, const MapEntry &map, std::string &error);

	// Call last, so nobody hears of a change that was refused.
	bool AllowedByForwards(int slot, const MapEntry &map, std::string &error) const;

	std::vector<MapEntry> m_maps;
	std::vector<std::string> m_localMaps;

	mmu::workshop::PendingDownload m_pending;
	std::string m_pendingWorkshopId;
	std::string m_pendingLabel;

	ICS2RTVForwards *m_rtvForwards = nullptr;
	RTVForwardHandle m_rtvVoteStartHandle = kInvalidRTVForwardHandle;
};

extern CS2AMapManager g_CS2AMapManager;

#endif // _INCLUDE_CS2A_MAP_MANAGER_H_
