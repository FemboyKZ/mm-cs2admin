#include "admin_manager.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/forwards/forwards.h"
#include "src/player/player_manager.h"
#include "src/tags/tag_manager.h"

#include <algorithm>
#include <cstring>
#include <cstdio>

CS2AAdminManager g_CS2AAdminManager;

uint32_t CS2AAdminManager::FlagsFromString(const char *flagStr)
{
	if (!flagStr)
	{
		return ADMFLAG_NONE;
	}

	uint32_t flags = 0;
	for (const char *p = flagStr; *p; ++p)
	{
		char c = *p;
		if (c >= 'a' && c <= 't')
		{
			flags |= (1u << (c - 'a'));
		}
		else if (c == 'z')
		{
			flags |= ADMFLAG_ROOT;
		}
	}
	return flags;
}

std::string CS2AAdminManager::FlagsToString(uint32_t flags)
{
	std::string result;
	for (int i = 0; i < 20; i++) // a-t
	{
		if (flags & (1u << i))
		{
			result += static_cast<char>('a' + i);
		}
	}
	if (flags & ADMFLAG_ROOT)
	{
		result += 'z';
	}
	return result;
}

bool CS2AAdminManager::HasFlag(uint32_t playerFlags, uint32_t requiredFlag)
{
	if (playerFlags & ADMFLAG_ROOT)
	{
		return true;
	}
	return (playerFlags & requiredFlag) != 0;
}

std::string CS2AAdminManager::CommandOverrideKey(const std::string &name)
{
	std::string lower = str::ToLower(name);
	if (lower.size() > 3 && (lower.compare(0, 3, "sm_") == 0 || lower.compare(0, 3, "mm_") == 0))
	{
		lower.erase(0, 3);
	}
	return "cmd:" + lower;
}

std::string CS2AAdminManager::GroupOverrideKey(const std::string &name)
{
	return "grp:" + str::ToLower(name);
}

void CS2AAdminManager::AddGroup(std::vector<std::string> &groups, const std::string &name)
{
	if (!name.empty() && std::find(groups.begin(), groups.end(), name) == groups.end())
	{
		groups.push_back(name);
	}
}

// Flat file loading is in admin_flatfile.cpp
// Database loading is in admin_db.cpp

void CS2AAdminManager::ReloadAdmins()
{
	// Startup fires this from both the DB connect callback and the first level init,
	// and a map change can land on top of an mm_admin_reload. Run one chain at a time.
	double now = Plat_FloatTime();
	if (m_reloadInFlight)
	{
		if (now - m_reloadStartTime < RELOAD_TIMEOUT)
		{
			m_reloadPending = true;
			return;
		}
		// A failed query with nothing sent after it is never answered, so the lock was never released.
		MMU_LOG_WARN("Admin reload stuck for %.0f seconds, abandoning it and starting over.\n", now - m_reloadStartTime);
		m_reloadGeneration++;
	}
	m_reloadInFlight = true;
	m_reloadStartTime = now;
	uint32_t generation = m_reloadGeneration;

	// Per-player admin state is left alone until the commit below, so admins keep their rights for the duration.

	m_loadingDbAdmins.clear();
	m_loadingGroups.clear();
	m_loadingGroupIdToName.clear();
	m_loadingGlobalOverrides.clear();
	m_loadingDbFailed = false;

	if (g_CS2AConfig.general.adminsEnabled && g_CS2ADatabase.IsConnected())
	{
		LoadDatabaseAdmins(generation,
						   [this]()
						   {
							   MMU_LOG_INFO("Admin reload complete.\n");
							   FinishReload();
						   });
	}
	else
	{
		// DB configured but unreachable, so use the last good load.
		if (g_CS2AConfig.general.adminsEnabled && g_CS2ADatabase.IsInitialized())
		{
			UseLastGoodDbData();
		}

		ApplyLoadedData();
		MMU_LOG_INFO("Admin reload complete (flat file only).\n");
		FinishReload();
	}
}

void CS2AAdminManager::CommitLoadedData()
{
	// DB-only copies, for a reload whose DB half fails.
	m_dbGroups = m_loadingGroups;
	m_dbGlobalOverrides = m_loadingGlobalOverrides;
	// One read of the flat files per reload.
	LoadFlatFileAdmins();
	LoadSimpleAdmins();
	LoadFlatFileGroups();
	LoadFlatFileOverrides();

	m_dbAdmins = std::move(m_loadingDbAdmins);
	m_groups = std::move(m_loadingGroups);
	m_globalOverrides = std::move(m_loadingGlobalOverrides);

	m_loadingDbAdmins.clear();
	m_loadingGroups.clear();
	m_loadingGroupIdToName.clear();
	m_loadingGlobalOverrides.clear();

	for (const auto &[identity, admin] : m_flatFileAdmins)
	{
		for (const std::string &groupName : admin.groups)
		{
			if (m_groups.find(groupName) == m_groups.end())
			{
				MMU_LOG_WARN("Admin \"%s\" references group \"%s\", which does not exist.\n", identity.c_str(), groupName.c_str());
			}
		}
	}
}

void CS2AAdminManager::ApplyLoadedData()
{
	CommitLoadedData();
	MergeAndApplyAll();
	g_CS2ATagManager.UpdateAllClanTags();
	g_CS2AForwards.FireOnAdminsReloaded();
}

void CS2AAdminManager::UseLastGoodDbData()
{
	m_loadingDbAdmins.clear();
	m_loadingGroups.clear();
	m_loadingGlobalOverrides.clear();
	if (g_CS2AConfig.general.backupConfigs && LoadBackup())
	{
		return;
	}
	m_loadingDbAdmins = m_dbAdmins;
	m_loadingGroups = m_dbGroups;
	m_loadingGlobalOverrides = m_dbGlobalOverrides;
}

void CS2AAdminManager::FinishReload()
{
	m_reloadInFlight = false;

	if (m_reloadPending)
	{
		m_reloadPending = false;
		ReloadAdmins();
	}
}

// Merging and assignment

void CS2AAdminManager::MergeAndApplyAll()
{
	// Apply to all currently connected players
	for (int i = 0; i < MAXPLAYERS; i++)
	{
		PlayerInfo *p = g_CS2APlayerManager.Get(i);
		if (p && p->connected)
		{
			AssignAdminToPlayer(i);
		}
	}
}

bool CS2AAdminManager::LookupAdmin(const char *authid, AdminEntry &merged) const
{
	std::string normalized = NormalizeAuthId(authid);
	if (normalized.empty())
	{
		return false;
	}

	merged = AdminEntry {};
	merged.identity = normalized;
	merged.steamid64 = ParseSteamID64(normalized);
	bool found = false;

	// Check flatfile admins
	auto flatIt = m_flatFileAdmins.find(normalized);
	if (flatIt != m_flatFileAdmins.end())
	{
		merged.flags |= flatIt->second.flags;
		merged.password = flatIt->second.password;
		if (flatIt->second.immunity > merged.immunity)
		{
			merged.immunity = flatIt->second.immunity;
		}
		for (const std::string &groupName : flatIt->second.groups)
		{
			AddGroup(merged.groups, groupName);
			// Resolve group flags
			auto grpIt = m_groups.find(groupName);
			if (grpIt != m_groups.end())
			{
				merged.flags |= grpIt->second.flags;
				if (grpIt->second.immunity > merged.immunity)
				{
					merged.immunity = grpIt->second.immunity;
				}
			}
		}
		found = true;
	}

	// Check DB admins (additive merge)
	auto dbIt = m_dbAdmins.find(normalized);
	if (dbIt != m_dbAdmins.end())
	{
		merged.flags |= dbIt->second.flags;
		if (merged.password.empty())
		{
			merged.password = dbIt->second.password;
		}
		if (dbIt->second.immunity > merged.immunity)
		{
			merged.immunity = dbIt->second.immunity;
		}
		for (const std::string &groupName : dbIt->second.groups)
		{
			AddGroup(merged.groups, groupName);
			auto grpIt = m_groups.find(groupName);
			if (grpIt != m_groups.end())
			{
				merged.flags |= grpIt->second.flags;
				if (grpIt->second.immunity > merged.immunity)
				{
					merged.immunity = grpIt->second.immunity;
				}
			}
		}
		merged.adminId = dbIt->second.adminId;
		found = true;
	}

	return found;
}

void CS2AAdminManager::AssignAdminToPlayer(int slot)
{
	if (!mmu::ValidSlot(slot))
	{
		return;
	}

	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player || !player->connected || !player->authenticated)
	{
		return;
	}

	std::string normalized = SteamID64ToAuthId(player->steamid64);
	if (normalized.empty())
	{
		return;
	}

	AdminEntry merged;
	bool found = LookupAdmin(normalized.c_str(), merged);
	merged.name = player->name;

	if (found && !merged.password.empty() && merged.password != m_playerPassword[slot])
	{
		MMU_LOG_INFO("Admin \"%s\" (%s) has not given their password, no rights assigned.\n", player->name.c_str(), normalized.c_str());
		found = false;
	}

	// A reload re-assigns everyone, so only a change is worth a line.
	const bool changed =
		found != m_playerHasAdmin[slot] || merged.flags != m_playerAdmins[slot].flags || merged.immunity != m_playerAdmins[slot].immunity;
	m_playerHasAdmin[slot] = found;
	m_playerAdmins[slot] = merged;

	if (found && changed)
	{
		MMU_LOG_INFO("Admin assigned: \"%s\" (%s) flags=%s immunity=%d\n", player->name.c_str(), normalized.c_str(),
					 FlagsToString(merged.flags).c_str(), merged.immunity);
	}
}

void CS2AAdminManager::ClearPlayerAdmin(int slot)
{
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	m_playerHasAdmin[slot] = false;
	m_playerAdmins[slot] = {};
	m_playerPassword[slot].clear();
}

bool CS2AAdminManager::SubmitPassword(int slot, const std::string &password)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player || !mmu::ValidSlot(slot))
	{
		return false;
	}
	const double now = Plat_FloatTime();
	PasswordFailures &failures = m_passwordFailures[player->steamid64];
	if (now - failures.last >= PASSWORD_LOCKOUT)
	{
		failures.count = 0;
	}
	if (failures.count >= MAX_PASSWORD_TRIES)
	{
		return false;
	}

	// Checked first, so a typo keeps rights already held.
	AdminEntry admin;
	if (!LookupAdmin(SteamID64ToAuthId(player->steamid64).c_str(), admin) || admin.password != password)
	{
		if (m_playerHasAdmin[slot] && admin.password.empty())
		{
			return true;
		}
		failures.count++;
		failures.last = now;
		return false;
	}

	m_playerPassword[slot] = password;
	AssignAdminToPlayer(slot);
	m_passwordFailures.erase(player->steamid64);
	g_CS2AForwards.FireOnClientPostAdminCheck(slot);
	return true;
}

bool CS2AAdminManager::PlayerHasFlag(int slot, uint32_t flag)
{
	if (!mmu::ValidSlot(slot))
	{
		return false;
	}

	if (!m_playerHasAdmin[slot])
	{
		return false;
	}

	return HasFlag(m_playerAdmins[slot].flags, flag);
}

bool CS2AAdminManager::CanTarget(int callerSlot, int targetImmunity)
{
	if (callerSlot < 0 || targetImmunity <= 0 || PlayerHasFlag(callerSlot, ADMFLAG_ROOT))
	{
		return true;
	}
	const AdminEntry *caller = GetPlayerAdmin(callerSlot);
	return caller && caller->immunity > targetImmunity;
}

bool CS2AAdminManager::CanTargetSlot(int callerSlot, int targetSlot)
{
	if (callerSlot == targetSlot)
	{
		return true;
	}
	const AdminEntry *target = GetPlayerAdmin(targetSlot);
	return CanTarget(callerSlot, target ? target->immunity : 0);
}

bool CS2AAdminManager::CanPlayerUseCommand(int slot, const char *commandName, const char *commandGroup, uint32_t defaultFlag)
{
	// Server console always has full access
	if (slot < 0)
	{
		return true;
	}

	if (slot >= MAXPLAYERS)
	{
		return false;
	}

	// A required flag of 0 means the command is open to everyone.
	auto flagPasses = [](uint32_t flags, uint32_t req) -> bool { return req == 0 ? true : CS2AAdminManager::HasFlag(flags, req); };

	// Non-admins have no flags, but global overrides and open commands (defaultFlag 0) can still apply.
	const AdminEntry &admin = m_playerAdmins[slot];
	uint32_t playerFlags = m_playerHasAdmin[slot] ? admin.flags : 0u;

	// Root flag always passes
	if (playerFlags & ADMFLAG_ROOT)
	{
		return true;
	}

	// Step 1: Check per group overrides (sb_srvgroups_overrides)
	// First group with a matching override decides, as in SourceMod.
	const std::string cmdKey = (commandName && *commandName) ? CommandOverrideKey(commandName) : std::string();
	const std::string grpKey = (commandGroup && *commandGroup) ? GroupOverrideKey(commandGroup) : std::string();
	if (m_playerHasAdmin[slot])
	{
		for (const std::string &groupName : admin.groups)
		{
			auto grpIt = m_groups.find(groupName);
			if (grpIt == m_groups.end())
			{
				continue;
			}
			const auto &overrides = grpIt->second.overrides;

			// Check command level override first (more specific)
			if (!cmdKey.empty())
			{
				auto ovIt = overrides.find(cmdKey);
				if (ovIt != overrides.end())
				{
					return ovIt->second == Command_Allow;
				}
			}

			// Check command group override
			if (!grpKey.empty())
			{
				auto ovIt = overrides.find(grpKey);
				if (ovIt != overrides.end())
				{
					return ovIt->second == Command_Allow;
				}
			}
		}
	}

	// Step 2: Check global overrides (sb_overrides)
	if (!cmdKey.empty())
	{
		auto ovIt = m_globalOverrides.find(cmdKey);
		if (ovIt != m_globalOverrides.end())
		{
			return flagPasses(playerFlags, ovIt->second);
		}
	}

	if (!grpKey.empty())
	{
		auto ovIt = m_globalOverrides.find(grpKey);
		if (ovIt != m_globalOverrides.end())
		{
			return flagPasses(playerFlags, ovIt->second);
		}
	}

	// Step 3: Fall back to default flag check. defaultFlag 0 = open to all.
	return flagPasses(playerFlags, defaultFlag);
}

const AdminEntry *CS2AAdminManager::GetPlayerAdmin(int slot)
{
	if (!mmu::ValidSlot(slot))
	{
		return nullptr;
	}

	if (!m_playerHasAdmin[slot])
	{
		return nullptr;
	}

	return &m_playerAdmins[slot];
}
