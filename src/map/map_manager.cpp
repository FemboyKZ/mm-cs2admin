#include "map_manager.h"
#include "utils/str.h"
#include "utils/log.h"
#include "utils/maplist.h"
#include "src/common.h"
#include "game/workshop.h"
#include "interfaces/cs2rockthevote/ics2rtv.h"
#include "src/config/config.h"
#include "src/forwards/forwards.h"
#include "src/lang/translations.h"
#include "src/utils/print_utils.h"

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <sstream>
#include <string>
#include <system_error>

namespace fs = std::filesystem;

CS2AMapManager g_CS2AMapManager;

static std::string AmbiguousMaps(int slot, const std::string &input, const std::vector<std::string> &names)
{
	std::string error = CS2A_Format(slot, "Multiple maps match '%s':", input.c_str());
	for (size_t i = 0; i < names.size() && i < 5; i++)
	{
		error += " " + names[i];
	}
	if (names.size() > 5)
	{
		error += " ...";
	}
	return error;
}

// The exact match when there is one, else every partial one.
template<typename T, typename Exact, typename Partial>
static std::vector<T> MatchNames(const std::vector<T> &items, Exact exact, Partial partial)
{
	for (const T &item : items)
	{
		if (exact(item))
		{
			return {item};
		}
	}
	std::vector<T> matches;
	for (const T &item : items)
	{
		if (partial(item))
		{
			matches.push_back(item);
		}
	}
	return matches;
}

// Scan <gamedir>/maps for *.vpk map files.
// These are not necessarily in the maplist but can still be changed to via ChangeLevel,
// so we keep them for the same partial-name matching.
void CS2AMapManager::ScanLocalMaps()
{
	m_localMaps.clear();

	char path[512];
	snprintf(path, sizeof(path), "%s/maps", g_SMAPI->GetBaseDir());

	std::error_code ec;
	fs::directory_iterator it(fs::path(path), ec);
	if (ec)
	{
		MMU_LOG_WARN("Could not scan maps folder: %s\n", path);
		return;
	}

	for (const fs::directory_iterator end; !ec && it != end; it.increment(ec))
	{
		const fs::directory_entry &entry = *it;
		std::error_code ec2;
		if (!entry.is_regular_file(ec2))
		{
			continue;
		}

		const fs::path &p = entry.path();
		if (!p.has_extension() || p.extension() != ".vpk")
		{
			continue;
		}

		std::string name = p.stem().string();

		// Skip non-playable vpks
		if (name.find("_vanity") != std::string::npos || name.find("workshop_preview") != std::string::npos || name == "graphics_settings"
			|| name == "lobby_mapveto")
		{
			continue;
		}

		m_localMaps.push_back(name);
	}

	MMU_LOG_INFO("Found %d local map(s) in maps folder\n", (int)m_localMaps.size());
}

std::string CS2AMapManager::MatchLocalMap(int slot, const std::string &input, bool exactOnly, std::string &error) const
{
	const std::string search = str::ToLower(input);
	std::vector<std::string> matches = MatchNames(
		m_localMaps, [&search](const std::string &name) { return str::ToLower(name) == search; },
		[&](const std::string &name) { return !exactOnly && str::ToLower(name).find(search) != std::string::npos; });

	if (matches.size() == 1)
	{
		return matches[0];
	}

	if (matches.size() > 1)
	{
		error = AmbiguousMaps(slot, input, matches);
	}

	return "";
}

ICS2RTV *CS2AMapManager::Rtv()
{
	return static_cast<ICS2RTV *>(g_SMAPI->MetaFactory(CS2RTV_INTERFACE, nullptr, nullptr));
}

std::vector<MapEntry> CS2AMapManager::Maps() const
{
	ICS2RTV *rtv = Rtv();
	if (!rtv)
	{
		return m_maps;
	}

	std::vector<MapEntry> maps;
	const int count = rtv->GetMapCount();
	for (int i = 0; i < count; i++)
	{
		MapEntry entry;
		entry.displayName = rtv->GetMapDisplayName(i);
		entry.mapName = rtv->GetMapName(i);
		entry.workshopId = rtv->GetMapWorkshopId(i);
		entry.isWorkshop = !entry.workshopId.empty();
		maps.push_back(std::move(entry));
	}
	return maps;
}

std::vector<MapEntry> CS2AMapManager::GetSortedMaps() const
{
	std::vector<MapEntry> sorted = Maps();
	std::stable_sort(sorted.begin(), sorted.end(), [](const MapEntry &a, const MapEntry &b) { return mmu::MapNameLess(a.Label(), b.Label()); });
	return sorted;
}

void CS2AMapManager::ReloadRtvMaps()
{
	if (ICS2RTV *rtv = Rtv())
	{
		rtv->ReloadMaps();
	}
}

const char *CS2AMapManager::NoMapsPhrase() const
{
	return Rtv() ? "No maps loaded. mm-cs2rockthevote's map list is empty or still loading.\n" : "No maps loaded. Check cfg/maplist.txt\n";
}

void CS2AMapManager::LoadMapList()
{
	m_maps.clear();

	ScanLocalMaps();

	char path[512];
	snprintf(path, sizeof(path), "%s/cfg/maplist.txt", g_SMAPI->GetBaseDir());

	std::ifstream file(path);
	if (!file.is_open())
	{
		// rtv's list stands in.
		if (!Rtv())
		{
			MMU_LOG_WARN("Could not open maplist file: %s\n", path);
		}
		return;
	}

	std::string line;
	while (std::getline(file, line))
	{
		mmu::MapListEntry parsed;
		if (!mmu::ParseMapListLine(line, parsed))
		{
			continue;
		}

		MapEntry entry;
		entry.displayName = parsed.displayName;
		entry.mapName = parsed.mapName;
		entry.workshopId = parsed.workshopId;
		entry.isWorkshop = parsed.isWorkshop;

		if (!entry.mapName.empty())
		{
			m_maps.push_back(entry);
		}
	}

	MMU_LOG_INFO("Loaded %d maps from maplist\n", (int)m_maps.size());
}

bool CS2AMapManager::FindMap(int slot, const std::string &input, MapEntry &out, std::string &error, std::vector<MapEntry> *outMatches) const
{
	if (input.empty())
	{
		error = CS2A_Translate(slot, "No map specified.");
		return false;
	}

	const std::string search = str::ToLower(input);
	std::vector<MapEntry> matches = MatchNames(
		Maps(),
		[&](const MapEntry &entry)
		{
			return str::ToLower(entry.mapName) == search || str::ToLower(entry.displayName) == search
				   || (entry.isWorkshop && entry.workshopId == input);
		},
		[&search](const MapEntry &entry)
		{
			return str::ToLower(entry.mapName).find(search) != std::string::npos || str::ToLower(entry.displayName).find(search) != std::string::npos;
		});

	if (matches.size() == 1)
	{
		out = std::move(matches[0]);
		return true;
	}

	if (matches.size() > 1)
	{
		std::vector<std::string> names;
		for (const MapEntry &entry : matches)
		{
			names.push_back(entry.mapName);
		}
		error = AmbiguousMaps(slot, input, names);
		if (outMatches)
		{
			*outMatches = std::move(matches);
		}
		return false;
	}

	error = CS2A_Format(slot, "No map found matching '%s'.", input.c_str());
	return false;
}

bool CS2AMapManager::ResolveMap(int slot, const std::string &input, MapEntry &out, std::string &error, std::vector<MapEntry> *outMatches) const
{
	bool isRawWorkshopId = input.length() >= 6 && std::all_of(input.begin(), input.end(), [](unsigned char c) { return std::isdigit(c) != 0; });

	if (isRawWorkshopId)
	{
		if (!FindMap(slot, input, out, error) || !out.isWorkshop)
		{
			out = MapEntry();
			out.workshopId = input;
			out.isWorkshop = true;
		}
		error.clear();
		return true;
	}

	std::vector<MapEntry> listed;
	if (FindMap(slot, input, out, error, &listed))
	{
		// A maplist typo would otherwise be announced as a change.
		if (!out.isWorkshop && !g_pEngine->IsMapValid(out.mapName.c_str()))
		{
			error = CS2A_Format(slot, "Map '%s' is not installed on this server.", out.mapName.c_str());
			return false;
		}
		return true;
	}

	// Several listed maps matched, so a partial file name must not settle it.
	std::string resolved = MatchLocalMap(slot, input, !listed.empty(), error);
	if (outMatches)
	{
		*outMatches = std::move(listed);
	}
	// error is the ambiguous list, or FindMap's "No map found"
	if (resolved.empty() || !g_pEngine->IsMapValid(resolved.c_str()))
	{
		return false;
	}
	error.clear();
	out = MapEntry();
	out.mapName = resolved;
	return true;
}

bool CS2AMapManager::AllowedByForwards(int slot, const MapEntry &map, std::string &error) const
{
	if (!g_CS2AForwards.FireOnMapChange(map.mapName.empty() ? map.workshopId.c_str() : map.mapName.c_str(), slot))
	{
		return true;
	}
	error = CS2A_Translate(slot, "The map change was blocked.");
	return false;
}

bool CS2AMapManager::ChangeMap(int slot, const MapEntry &map, std::string &error)
{
	if (!g_pEngine)
	{
		error = CS2A_Translate(slot, "Engine not available.");
		return false;
	}

	if (map.isWorkshop)
	{
		return BeginWorkshopChange(slot, map, error);
	}
	if (!AllowedByForwards(slot, map, error))
	{
		return false;
	}

	// A workshop change still waiting on its download would otherwise fire later on top of this one.
	ClearPendingChange();
	g_pEngine->ChangeLevel(map.mapName.c_str(), nullptr);
	return true;
}

bool CS2AMapManager::BeginWorkshopChange(int slot, const MapEntry &map, std::string &error)
{
	const std::string &workshopId = map.workshopId;
	const std::string &label = map.Label().empty() ? workshopId : map.Label();
	uint64_t fileId = std::strtoull(workshopId.c_str(), nullptr, 10);

	if (m_pending.Busy())
	{
		error = CS2A_Format(slot, "Already working on '%s', try again once it is loaded.", m_pendingLabel.c_str());
		return false;
	}

	if (fileId == 0 || mmu::workshop::IsReady(fileId))
	{
		if (!AllowedByForwards(slot, map, error))
		{
			return false;
		}
		mmu::ChangeToWorkshopMap(workshopId);
		m_pending.WatchEngine(fileId);
		m_pendingWorkshopId = workshopId;
		m_pendingLabel = label;
		return true;
	}

	ICS2RTV *rtv = Rtv();
	const int timeout = rtv ? rtv->GetWorkshopDownloadTimeout() : g_CS2AConfig.general.workshopDownloadTimeout;
	if (timeout <= 0)
	{
		error = CS2A_Format(slot, "Map '%s' is not installed on this server.", label.c_str());
		return false;
	}

	// The download itself starts from Tick, once Steam has confirmed the id is a CS2 map.
	if (!m_pending.Begin(fileId, static_cast<float>(timeout)))
	{
		error = CS2A_Format(slot, "Map '%s' is not installed and no download could be started.", label.c_str());
		return false;
	}
	if (!AllowedByForwards(slot, map, error))
	{
		m_pending.Clear();
		return false;
	}
	m_pendingWorkshopId = workshopId;
	m_pendingLabel = label;
	return true;
}

void CS2AMapManager::ClearPendingChange()
{
	m_pending.Clear();
	m_pendingWorkshopId.clear();
	m_pendingLabel.clear();
}

void CS2AMapManager::OnMapStart()
{
	ClearPendingChange();
}

void CS2AMapManager::CancelRtvVote()
{
	if (ICS2RTV *rtv = Rtv())
	{
		rtv->CancelVote();
	}
}

void CS2AMapManager::RefreshRtv(PluginId unloading)
{
	int ret = META_IFACE_FAILED;
	PluginId id = 0;
	void *iface = g_SMAPI->MetaFactory(CS2RTV_FORWARDS_INTERFACE, &ret, &id);
	bool usable = iface && ret == META_IFACE_OK && (unloading == 0 || id != unloading);
	ICS2RTVForwards *forwards = usable ? static_cast<ICS2RTVForwards *>(iface) : nullptr;
	if (forwards == m_rtvForwards)
	{
		return;
	}

	// An rtv that went away took its forward list with it, so there is nothing to unregister on the old one.
	m_rtvForwards = forwards;
	m_rtvVoteStartHandle = kInvalidRTVForwardHandle;
	if (forwards)
	{
		auto onVoteStart = [](bool)
		{
			if (!g_CS2AMapManager.m_pending.Busy())
			{
				return false;
			}
			CS2A_ChatToAllT("Vote skipped, the map is already changing to %s.\n", g_CS2AMapManager.m_pendingLabel.c_str());
			return true;
		};
		m_rtvVoteStartHandle = forwards->RegisterOnMapVoteStart(g_PLID, onVoteStart);
	}
}

void CS2AMapManager::ShutdownRtv()
{
	if (m_rtvForwards)
	{
		m_rtvForwards->UnregisterOnMapVoteStart(m_rtvVoteStartHandle);
	}
	m_rtvForwards = nullptr;
	m_rtvVoteStartHandle = kInvalidRTVForwardHandle;

	// StartMapFlow's map menu pick.
	if (ICS2RTV *rtv = Rtv())
	{
		rtv->CloseMapMenus(g_PLID);
	}
}

void CS2AMapManager::Tick()
{
	int percent = 0;

	switch (m_pending.Poll())
	{
		case mmu::workshop::PendingDownload::Status::Started:
			// A raw id from the command has no name of its own.
			if (m_pendingLabel == m_pendingWorkshopId && !m_pending.Title().empty())
			{
				m_pendingLabel = m_pending.Title();
			}
			// Held back until here so a mistyped id does not cost the players their vote.
			CancelRtvVote();
			MMU_LOG_INFO("Downloading workshop map '%s' (%s) before changing.\n", m_pendingLabel.c_str(), m_pendingWorkshopId.c_str());
			CS2A_ChatToAllT("Downloading %s, the map will change once it finishes.\n", m_pendingLabel.c_str());
			break;
		case mmu::workshop::PendingDownload::Status::Settled:
			// The id and label stay for the engine watch that takes over from here.
			mmu::ChangeToWorkshopMap(m_pendingWorkshopId);
			m_pending.WatchEngine(std::strtoull(m_pendingWorkshopId.c_str(), nullptr, 10));
			break;
		case mmu::workshop::PendingDownload::Status::Rejected:
			MMU_LOG_WARN("Workshop item %s was not found or is not a CS2 map.\n", m_pendingWorkshopId.c_str());
			CS2A_ChatToAllT("Workshop item %s was not found or is not a CS2 map.\n", m_pendingLabel.c_str());
			ClearPendingChange();
			break;
		case mmu::workshop::PendingDownload::Status::StartFailed:
			MMU_LOG_WARN("Workshop map '%s' (%s) is not installed and no download could be started.\n", m_pendingLabel.c_str(),
						 m_pendingWorkshopId.c_str());
			CS2A_ChatToAllT("%s is not installed and no download could be started.\n", m_pendingLabel.c_str());
			ClearPendingChange();
			break;
		case mmu::workshop::PendingDownload::Status::DownloadFailed:
			MMU_LOG_WARN("Workshop map '%s' (%s) failed to download, staying on the current map.\n", m_pendingLabel.c_str(),
						 m_pendingWorkshopId.c_str());
			CS2A_ChatToAllT("%s could not be downloaded. Staying on the current map.\n", m_pendingLabel.c_str());
			ClearPendingChange();
			break;
		case mmu::workshop::PendingDownload::Status::ChangeFailed:
			MMU_LOG_WARN("The engine dropped the change to workshop map '%s' (%s).\n", m_pendingLabel.c_str(), m_pendingWorkshopId.c_str());
			CS2A_ChatToAllT("Map change to %s failed.\n", m_pendingLabel.c_str());
			ClearPendingChange();
			break;
		case mmu::workshop::PendingDownload::Status::TimedOut:
			MMU_LOG_WARN("Workshop map '%s' (%s) did not download in time, staying on the current map.\n", m_pendingLabel.c_str(),
						 m_pendingWorkshopId.c_str());
			CS2A_ChatToAllT("%s could not be downloaded in time. Staying on the current map.\n", m_pendingLabel.c_str());
			ClearPendingChange();
			break;
		case mmu::workshop::PendingDownload::Status::SteamWaiting:
			MMU_LOG_WARN("Workshop map '%s' (%s) waits for the server to reach Steam again.\n", m_pendingLabel.c_str(), m_pendingWorkshopId.c_str());
			CS2A_ChatToAllT("The server lost its connection to Steam, %s will download once it is back.\n", m_pendingLabel.c_str());
			break;
		case mmu::workshop::PendingDownload::Status::SteamUnavailable:
			MMU_LOG_WARN("Workshop map '%s' (%s) could not be downloaded, the server could not reach Steam.\n", m_pendingLabel.c_str(),
						 m_pendingWorkshopId.c_str());
			CS2A_ChatToAllT("%s could not be downloaded, the server has no connection to Steam. Staying on the current map.\n",
							m_pendingLabel.c_str());
			ClearPendingChange();
			break;
		case mmu::workshop::PendingDownload::Status::Announce:
			if (m_pending.Percent(percent))
			{
				CS2A_ChatToAllT("Downloading %s... %d%%\n", m_pendingLabel.c_str(), percent);
			}
			break;
		case mmu::workshop::PendingDownload::Status::Waiting:
		case mmu::workshop::PendingDownload::Status::Idle:
			break;
	}
}
