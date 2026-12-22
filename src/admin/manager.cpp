#include "manager.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/forwards/forwards.h"
#include "src/player/manager.h"

#include <algorithm>
#include <iterator>

CS2AAdminManager g_CS2AAdminManager;

uint32_t CS2AAdminManager::FlagsFromString(const char *flagStr)
{
	if (!flagStr)
	{
		return CS2ADMIN_FLAG_NONE;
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
			flags |= CS2ADMIN_FLAG_ROOT;
		}
	}
	return flags;
}

uint32_t CS2AAdminManager::CheckedFlags(const char *flagStr, const std::string &where)
{
	for (const char *p = flagStr; *p; ++p)
	{
		if (!((*p >= 'a' && *p <= 't') || *p == 'z'))
		{
			MMU_LOG_WARN("%s has an unknown flag '%c' in \"%s\".\n", where.c_str(), *p, flagStr);
		}
	}
	return FlagsFromString(flagStr);
}

uint32_t CS2AAdminManager::OverrideFlags(const char *flagStr, const std::string &name)
{
	if (!flagStr || !*flagStr)
	{
		return CS2ADMIN_FLAG_NONE;
	}
	const uint32_t flags = CheckedFlags(flagStr, "Override \"" + name + "\"");
	if (flags == 0)
	{
		MMU_LOG_WARN("Override \"%s\" has no known flag, it needs root.\n", name.c_str());
		return CS2ADMIN_FLAG_ROOT;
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
	if (flags & CS2ADMIN_FLAG_ROOT)
	{
		result += 'z';
	}
	return result;
}

bool CS2AAdminManager::HasFlag(uint32_t playerFlags, uint32_t requiredFlag)
{
	if (playerFlags & CS2ADMIN_FLAG_ROOT)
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

void CS2AAdminManager::MergeInto(AdminEntry &into, const AdminEntry &from)
{
	into.flags |= from.flags;
	into.immunity = std::max(into.immunity, from.immunity);
	if (into.password.empty())
	{
		into.password = from.password;
	}
	for (const std::string &groupName : from.groups)
	{
		AddGroup(into.groups, groupName);
	}
}

void CS2AAdminManager::MergeInto(AdminGroup &into, const AdminGroup &from)
{
	into.flags |= from.flags;
	into.immunity = std::max(into.immunity, from.immunity);
	// Insert, so a later source does not clobber an earlier one's rule.
	for (const auto &ov : from.overrides)
	{
		into.overrides.insert(ov);
	}
}

// Flat file loading is in flatfile.cpp
// Database loading is in db.cpp

void CS2AAdminManager::ReloadAdmins()
{
	// Startup fires this from both the DB connect callback and the first level init,
	// and a map change can land on top of an mm_admin_reload. Run one chain at a time.
	double now = Plat_FloatTime();
	if (m_reloadInFlight)
	{
		if (now - m_reloadStartTime < kReloadTimeout)
		{
			m_reloadPending = true;
			return;
		}
		// With sql_mm before 1.4 a failed query with nothing sent after it is never answered, so the lock was never released.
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
	m_loadingServerListed = true;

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
		// DB configured but unreachable or its sql_mm unloaded, so use the last good load.
		if (g_CS2AConfig.general.adminsEnabled && (g_CS2ADatabase.IsInitialized() || m_haveDbData))
		{
			UseLastGoodDbData();
		}
		else
		{
			// The commit below empties the DB set, so a later outage must read the backup file instead.
			m_haveDbData = false;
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
	g_CS2AForwards.FireOnAdminsReloaded();
}

void CS2AAdminManager::UseLastGoodDbData()
{
	m_loadingDbAdmins.clear();
	m_loadingGroups.clear();
	m_loadingGlobalOverrides.clear();
	// Memory first, it keeps the admins with a password, which the backup leaves out.
	if (m_haveDbData)
	{
		m_loadingDbAdmins = m_dbAdmins;
		m_loadingGroups = m_dbGroups;
		m_loadingGlobalOverrides = m_dbGlobalOverrides;
		return;
	}
	m_haveDbData = g_CS2AConfig.general.backupConfigs && LoadBackup();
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

void CS2AAdminManager::RetryStuckReload()
{
	if (m_reloadInFlight && m_reloadPending && Plat_FloatTime() - m_reloadStartTime >= kReloadTimeout)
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
		if (g_CS2APlayerManager.Get(i))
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

	// Flat file first, so its password and group order win.
	auto flatIt = m_flatFileAdmins.find(normalized);
	if (flatIt != m_flatFileAdmins.end())
	{
		MergeInto(merged, flatIt->second);
	}
	auto dbIt = m_dbAdmins.find(normalized);
	if (dbIt != m_dbAdmins.end())
	{
		MergeInto(merged, dbIt->second);
	}

	for (const std::string &groupName : merged.groups)
	{
		auto grpIt = m_groups.find(groupName);
		if (grpIt != m_groups.end())
		{
			merged.flags |= grpIt->second.flags;
			merged.immunity = std::max(merged.immunity, grpIt->second.immunity);
		}
	}

	return flatIt != m_flatFileAdmins.end() || dbIt != m_dbAdmins.end();
}

void CS2AAdminManager::AssignAdminToPlayer(int slot)
{
	if (!mmu::ValidSlot(slot))
	{
		return;
	}

	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player || !player->authenticated)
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

	if (found && !merged.password.empty() && merged.password != player->adminPassword)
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

void CS2AAdminManager::AuthorizePlayer(int slot)
{
	AssignAdminToPlayer(slot);
	g_CS2AForwards.FireOnClientPostAdminCheck(slot);
}

void CS2AAdminManager::ClearPlayerAdmin(int slot)
{
	if (!mmu::ValidSlot(slot))
	{
		return;
	}
	m_playerHasAdmin[slot] = false;
	m_playerAdmins[slot] = {};
}

CS2AAdminManager::PasswordResult CS2AAdminManager::SubmitPassword(int slot, const std::string &password)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player || !mmu::ValidSlot(slot))
	{
		return PasswordResult::Wrong;
	}
	const double now = Plat_FloatTime();
	for (auto it = m_passwordFailures.begin(); it != m_passwordFailures.end();)
	{
		it = now - it->second.last >= kPasswordLockout ? m_passwordFailures.erase(it) : std::next(it);
	}
	PasswordFailures &failures = m_passwordFailures[player->steamid64];
	if (failures.count >= kMaxPasswordTries)
	{
		return PasswordResult::LockedOut;
	}

	// Checked first, so a typo keeps rights already held.
	AdminEntry admin;
	if (!LookupAdmin(SteamID64ToAuthId(player->steamid64).c_str(), admin) || admin.password != password)
	{
		if (m_playerHasAdmin[slot] && admin.password.empty())
		{
			m_passwordFailures.erase(player->steamid64);
			return PasswordResult::Unlocked;
		}
		failures.count++;
		failures.last = now;
		return PasswordResult::Wrong;
	}

	player->adminPassword = password;
	m_passwordFailures.erase(player->steamid64);
	AuthorizePlayer(slot);
	return PasswordResult::Unlocked;
}

bool CS2AAdminManager::PlayerHasFlag(int slot, uint32_t flag) const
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

bool CS2AAdminManager::CanTarget(int callerSlot, int targetImmunity) const
{
	if (callerSlot < 0 || targetImmunity <= 0 || PlayerHasFlag(callerSlot, CS2ADMIN_FLAG_ROOT))
	{
		return true;
	}
	const AdminEntry *caller = GetPlayerAdmin(callerSlot);
	return caller && caller->immunity > targetImmunity;
}

bool CS2AAdminManager::CanTargetSlot(int callerSlot, int targetSlot) const
{
	if (callerSlot == targetSlot)
	{
		return true;
	}
	// Not GetPlayerAdmin, null until Steam confirms an admin and they give their password.
	AdminEntry admin;
	if (const PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot))
	{
		LookupAdmin(target->authid.c_str(), admin);
	}
	return CanTarget(callerSlot, admin.immunity);
}

bool CS2AAdminManager::CanPlayerUseCommand(int slot, const char *commandName, const char *commandGroup, uint32_t defaultFlag) const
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
	// Several flags are all needed, as in SourceMod.
	auto flagPasses = [](uint32_t flags, uint32_t req) -> bool { return (flags & req) == req; };

	// Non-admins have no flags, but global overrides and open commands (defaultFlag 0) can still apply.
	const AdminEntry &admin = m_playerAdmins[slot];
	uint32_t playerFlags = m_playerHasAdmin[slot] ? admin.flags : 0u;

	// Root flag always passes
	if (playerFlags & CS2ADMIN_FLAG_ROOT)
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

const AdminEntry *CS2AAdminManager::GetPlayerAdmin(int slot) const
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
