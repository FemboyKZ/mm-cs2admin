#include <cstdio>
#include "src/cs2admin.h"

#include "src/config/config.h"
#include "src/db/database.h"
#include "src/db/sourcebans.h"
#include "src/player/player_manager.h"
#include "src/ban/ban_manager.h"
#include "src/comm/comm_manager.h"
#include "src/command/command_system.h"
#include "src/map/map_manager.h"
#include "src/chat/chat_processor.h"
#include "src/chat/chat_prompt.h"
#include "src/compat/foreign_plugins.h"
#include "src/lang/translations.h"
#include "src/menu/menu_bridge.h"
#include "src/tags/tag_manager.h"
#include "src/admin/admin_manager.h"
#include "src/forwards/forwards.h"
#include "src/queue/offline_queue.h"
#include "src/utils/print_utils.h"
#include "src/utils/discord_notify.h"

#include "utils/chat_command.h"
#include "game/cvarquery.h"
#include "game/say.h"
#include "sdk/entity/ccsplayercontroller.h"
#include "utils/log.h"
#include "game/voice_block.h"

#include <schemasystem/schemasystem.h>
#include <interfaces/interfaces.h>
#include <entity2/entitysystem.h>
#include <networksystem/inetworkmessages.h>
#include <engine2/igameeventsystem.h>
#include <filesystem/ifilesystem.h>
#include <engine2/inetworkserverservice.h>
#include <tier0/icvar.h>

// Entity system global (declared extern in common.h)
// Note: g_pSchemaSystem and g_pGameResourceServiceServer are already defined by the SDK's interfaces.lib
CGameEntitySystem *g_pEntitySystem = nullptr;

CS2APlugin g_ThisPlugin;
CS2AForwards g_CS2AForwards;

IServerGameDLL *g_pServerGameDLL = nullptr;
IServerGameClients *g_pGameClients = nullptr;
IVEngineServer *g_pEngine = nullptr;
ICvar *g_pICvar = nullptr;
IGameEventSystem *g_pGameEventSystem = nullptr;

// g_pFullFileSystem is defined by interfaces.lib

PLUGIN_EXPOSE(CS2APlugin, g_ThisPlugin);

CS2APlugin::CS2APlugin()
	: m_GameFrame(&IServerGameDLL::GameFrame, this, nullptr, &CS2APlugin::Hook_GameFrame),
	  m_ClientActive(&IServerGameClients::ClientActive, this, nullptr, &CS2APlugin::Hook_ClientActive),
	  m_ClientDisconnect(&IServerGameClients::ClientDisconnect, this, nullptr, &CS2APlugin::Hook_ClientDisconnect),
	  m_ClientPutInServer(&IServerGameClients::ClientPutInServer, this, nullptr, &CS2APlugin::Hook_ClientPutInServer),
	  m_ClientSettingsChanged(&IServerGameClients::ClientSettingsChanged, this, nullptr, &CS2APlugin::Hook_ClientSettingsChanged),
	  m_OnClientConnected(&IServerGameClients::OnClientConnected, this, &CS2APlugin::Hook_OnClientConnected, nullptr),
	  m_DispatchConCommand(&ICvar::DispatchConCommand, this, &CS2APlugin::Hook_DispatchConCommand, &CS2APlugin::Hook_DispatchConCommandPost),
	  m_PostEvent(static_cast<void (IGameEventSystem::*)(CSplitScreenSlot, bool, int, const uint64 *, NetMessageInfo_t *, const CNetMessage *,
														 unsigned long, NetChannelBufType_t)>(&IGameEventSystem::PostEventAbstract),
				  this, &CS2APlugin::Hook_PostEvent, nullptr),
	  m_PostEventFilter(
		  static_cast<void (IGameEventSystem::*)(CSplitScreenSlot, bool, IRecipientFilter *, NetMessageInfo_t *, const CNetMessage *, unsigned long)>(
			  &IGameEventSystem::PostEventAbstract),
		  this, &CS2APlugin::Hook_PostEventFilter, nullptr)
{
}

bool CS2APlugin::Load(PluginId id, ISmmAPI *ismm, char *error, size_t maxlen, bool late)
{
	PLUGIN_SAVEVARS();

	MMU_GET_CORE_INTERFACES();
	GET_V_IFACE_ANY(GetEngineFactory, g_pNetworkServerService, INetworkServerService, NETWORKSERVERSERVICE_INTERFACE_VERSION);
	GET_V_IFACE_ANY(GetEngineFactory, g_pSchemaSystem, ISchemaSystem, SCHEMASYSTEM_INTERFACE_VERSION);
	GET_V_IFACE_ANY(GetEngineFactory, g_pGameResourceServiceServer, IGameResourceService, GAMERESOURCESERVICESERVER_INTERFACE_VERSION);
	GET_V_IFACE_CURRENT(GetFileSystemFactory, g_pFullFileSystem, IFileSystem, FILESYSTEM_INTERFACE_VERSION);

	// After the lookups, a failed Load gets no Unload to remove the log listener.
	mmu::log::Init("CS2Admin", "cs2admin");

	g_SMAPI->AddListener(this, this);

	// Non fatal, translations fall back to the default language.
	mmu::cvarquery::Init(g_pEngine);
	// Non fatal too, it logs and leaves voice mutes unenforced.
	mmu::voiceblock::Init(g_pEngine, [](int slot) { return g_CS2ACommManager.IsMuted(slot); });

	m_bLateLoaded = late;
	m_bSkipLevelInitReload = !late;

	MMU_LOG_INFO("CS2Admin %s loading...%s\n", PLUGIN_FULL_VERSION, late ? " (late)" : "");

	char configPath[512];
	snprintf(configPath, sizeof(configPath), "%s/cfg/cs2admin/core.cfg", g_SMAPI->GetBaseDir());

	if (!CS2A_LoadConfig(configPath, g_CS2AConfig))
	{
		MMU_LOG_ERROR("Could not load config from %s\n", configPath);
		MMU_LOG_WARN("Make sure the file exists at: <game_root>/cfg/cs2admin/core.cfg\n");
		MMU_LOG_WARN("Database features will be disabled. Only flat-file admins will be loaded.\n");
		m_bConfigLoaded = false;
	}
	else
	{
		m_bConfigLoaded = true;
		MMU_LOG_INFO("Config loaded. DB: %s@%s:%d/%s, Prefix: %s\n", g_CS2AConfig.database.user.c_str(), g_CS2AConfig.database.host.c_str(),
					 g_CS2AConfig.database.port, g_CS2AConfig.database.name.c_str(), g_CS2AConfig.database.prefix.c_str());
	}

	CS2A_LoadTranslations();
	g_CS2ATagManager.Init();

	m_GameFrame.Add(g_pServerGameDLL);
	m_ClientActive.Add(g_pGameClients);
	m_ClientDisconnect.Add(g_pGameClients);
	m_ClientPutInServer.Add(g_pGameClients);
	m_ClientSettingsChanged.Add(g_pGameClients);
	m_OnClientConnected.Add(g_pGameClients);
	m_DispatchConCommand.Add(g_pICvar);
	m_PostEvent.Add(g_pGameEventSystem);
	m_PostEventFilter.Add(g_pGameEventSystem);

	g_pCVar = g_pICvar;
	META_CONVAR_REGISTER(FCVAR_RELEASE | FCVAR_GAMEDLL);

	g_CS2AForeignPlugins.Init();

	g_CS2ACommandSystem.RegisterBuiltinCommands();

	// First, so mm_maps is left to a loaded mm-cs2rockthevote.
	RefreshRtv();
	g_CS2ACommandSystem.RegisterConsoleCommands();

	g_CS2AMapManager.LoadMapList();

	g_CS2ADiscord.Init();

	MMU_LOG_INFO("Plugin loaded successfully.\n");
	return true;
}

bool CS2APlugin::Unload(char *error, size_t maxlen)
{
	// Remove all hooks first so no new requests come in.
	m_GameFrame.Remove(g_pServerGameDLL);
	m_ClientActive.Remove(g_pGameClients);
	m_ClientDisconnect.Remove(g_pGameClients);
	m_ClientPutInServer.Remove(g_pGameClients);
	m_ClientSettingsChanged.Remove(g_pGameClients);
	m_OnClientConnected.Remove(g_pGameClients);
	m_DispatchConCommand.Remove(g_pICvar);
	m_PostEvent.Remove(g_pGameEventSystem);
	m_PostEventFilter.Remove(g_pGameEventSystem);

	g_CS2AForeignPlugins.Shutdown();
	g_CS2ATagManager.ReleaseClanTags();

	mmu::voiceblock::Shutdown();

	// Drops pending callbacks pointing into this binary.
	mmu::cvarquery::Shutdown();

	// Cancel any open external menus and drop the ICS2Menus pointer before our code unloads,
	// so mm-cs2menus never invokes a lambda inside this binary.
	g_AdminMenus.Shutdown();
	g_CS2AMapManager.ShutdownRtv();
	g_CS2AMapManager.ClearPendingChange();

	// Unregister and delete all dynamically created mm_* ConCommands.
	g_CS2ACommandSystem.Shutdown();

	ConVar_Unregister();

	// So no other plugin's lambda runs after this.
	g_CS2AForwards.Shutdown();

	// Flush and join the Discord worker thread before touching other state.
	g_CS2ADiscord.Shutdown();

	// Mark DB as shutting down (blocks new Query() calls) then destroy the
	// connection, which cancels any pending sql_mm callbacks in its queue.
	g_CS2ADatabase.Shutdown();

	MMU_LOG_INFO("Plugin unloaded.\n");

	// Last, the engine must not keep a listener pointing into this DLL.
	mmu::log::Shutdown();
	return true;
}

// public ICS2Admin interface
class CS2AdminAPI : public ICS2Admin
{
public:
	bool IsAdmin(int slot) override
	{
		return g_CS2AAdminManager.GetPlayerAdmin(slot) != nullptr;
	}

	uint32_t GetAdminFlags(int slot) override
	{
		const AdminEntry *e = g_CS2AAdminManager.GetPlayerAdmin(slot);
		return e ? e->flags : 0;
	}

	bool HasFlag(int slot, uint32_t flag) override
	{
		return g_CS2AAdminManager.PlayerHasFlag(slot, flag);
	}

	bool CanUseCommand(int slot, const char *commandName, const char *commandGroup, uint32_t defaultFlag) override
	{
		return g_CS2AAdminManager.CanPlayerUseCommand(slot, commandName, commandGroup, defaultFlag);
	}

	int GetAdminImmunity(int slot) override
	{
		const AdminEntry *e = g_CS2AAdminManager.GetPlayerAdmin(slot);
		return e ? e->immunity : 0;
	}

	bool HasHigherImmunity(int sourceSlot, int targetSlot) override
	{
		return g_CS2AAdminManager.CanTargetSlot(sourceSlot, targetSlot);
	}

	// Player state queries

	bool IsPlayerConnected(int slot) override
	{
		PlayerInfo *p = g_CS2APlayerManager.Get(slot);
		return p != nullptr;
	}

	const char *GetPlayerName(int slot) override
	{
		PlayerInfo *p = g_CS2APlayerManager.Get(slot);
		return p ? p->name.c_str() : nullptr;
	}

	const char *GetPlayerAuthId(int slot) override
	{
		PlayerInfo *p = g_CS2APlayerManager.Get(slot);
		return p ? p->authid.c_str() : nullptr;
	}

	uint64_t GetPlayerSteamID64(int slot) override
	{
		PlayerInfo *p = g_CS2APlayerManager.Get(slot);
		return p ? p->steamid64 : 0;
	}

	const char *GetPlayerIP(int slot) override
	{
		PlayerInfo *p = g_CS2APlayerManager.Get(slot);
		return p ? p->ip.c_str() : nullptr;
	}

	bool IsMuted(int slot) override
	{
		return g_CS2ACommManager.IsMuted(slot);
	}

	bool IsGagged(int slot) override
	{
		return g_CS2ACommManager.IsGagged(slot);
	}

	bool IsChatHidden(int slot) override
	{
		return g_CS2APrompts.IsChatHidden(slot);
	}

	// Programmatic admin actions

	bool BanPlayer(int targetSlot, int adminSlot, int timeMinutes, const char *reason) override
	{
		return g_CS2ABanManager.BanPlayer(targetSlot, timeMinutes, reason, adminSlot);
	}

	bool KickPlayer(int targetSlot, int adminSlot, const char *reason) override
	{
		return g_CS2ABanManager.KickPlayer(targetSlot, adminSlot, reason);
	}

	bool MutePlayer(int targetSlot, int adminSlot, int timeMinutes, const char *reason) override
	{
		return g_CS2ACommManager.BlockPlayer(targetSlot, COMM_MUTE, timeMinutes, reason, adminSlot) != 0;
	}

	bool GagPlayer(int targetSlot, int adminSlot, int timeMinutes, const char *reason) override
	{
		return g_CS2ACommManager.BlockPlayer(targetSlot, COMM_GAG, timeMinutes, reason, adminSlot) != 0;
	}

	bool SilencePlayer(int targetSlot, int adminSlot, int timeMinutes, const char *reason) override
	{
		return g_CS2ACommManager.BlockPlayer(targetSlot, COMM_SILENCE, timeMinutes, reason, adminSlot) != 0;
	}

	bool UnmutePlayer(int targetSlot, int adminSlot) override
	{
		return g_CS2ACommManager.UnblockPlayer(targetSlot, COMM_MUTE, adminSlot) != 0;
	}

	bool UngagPlayer(int targetSlot, int adminSlot) override
	{
		return g_CS2ACommManager.UnblockPlayer(targetSlot, COMM_GAG, adminSlot) != 0;
	}

	bool UnsilencePlayer(int targetSlot, int adminSlot) override
	{
		return g_CS2ACommManager.UnblockPlayer(targetSlot, COMM_SILENCE, adminSlot) != 0;
	}
};

static CS2AdminAPI g_CS2AdminAPI;

void *CS2APlugin::OnMetamodQuery(const char *iface, int *ret)
{
	// 002's actions returned void, the rest is the same.
	if (!strcmp(iface, CS2ADMIN_INTERFACE) || !strcmp(iface, "ICS2Admin002"))
	{
		if (ret)
		{
			*ret = META_IFACE_OK;
		}
		return static_cast<ICS2Admin *>(&g_CS2AdminAPI);
	}
	if (!strcmp(iface, CS2ADMIN_FORWARDS_INTERFACE))
	{
		if (ret)
		{
			*ret = META_IFACE_OK;
		}
		return static_cast<ICS2AdminForwards *>(&g_CS2AForwards);
	}

	if (ret)
	{
		*ret = META_IFACE_FAILED;
	}
	return nullptr;
}

void CS2APlugin::RecheckConnectedPlayers()
{
	for (int i = 0; i < MAXPLAYERS; i++)
	{
		RecheckPlayer(i);
	}
}

void CS2APlugin::RecheckPlayer(int slot)
{
	PlayerInfo *p = g_CS2APlayerManager.Get(slot);
	if (!p || p->fakePlayer || !p->inGame)
	{
		return;
	}
	p->checkFailed = false;

	// A player who joined while the DB was down has no stored tag pick either.
	g_CS2ATagManager.LoadPlayerPref(slot, p->steamid64);

	g_CS2ABanManager.EnforceBan(slot, p->steamid64, p->ip.c_str(),
								[slot, steamid64 = p->steamid64]()
								{
									g_CS2ACommManager.VerifyComms(slot, steamid64);
									// Authorized while the DB was down.
									PlayerInfo *player = g_CS2APlayerManager.GetHeldBy(slot, steamid64);
									if (player && player->authenticated && !player->sleuthChecked)
									{
										g_CS2ABanManager.CheckSleuth(slot, steamid64, player->ip.c_str());
									}
								});
}

void CS2APlugin::AllPluginsLoaded()
{
	m_bAllPluginsLoaded = true;
	// Resolve the optional mm-cs2menus interface now that all plugins are up.
	g_AdminMenus.Refresh();
	RefreshRtv();

	// Everything is loaded, so any other chat owner has registered its convars by now.
	g_CS2AForeignPlugins.Refresh();
	g_CS2ATagManager.LoadTags();

	// Always load flat-file admins regardless of DB state.
	// ReloadAdmins takes its flat-file-only path when the DB is not connected,
	// and its flat-file half is synchronous, so the players the late-load pass below registers are authorized against those admins.
	g_CS2AAdminManager.ReloadAdmins();

	// Registering existing players cannot wait for the DB: without a PlayerInfo they cannot chat or run commands at all.
	// The ban and comm checks are picked up by the connect callback below.
	if (m_bLateLoaded)
	{
		OnLateLoad();
	}

	// If config wasn't loaded, skip DB entirely
	if (!m_bConfigLoaded)
	{
		MMU_LOG_WARN("No config loaded - skipping database. Only flat-file admins will be used.\n");
		return;
	}

	StartDatabase();
}

void CS2APlugin::StartDatabase()
{
	// This is where sql_mm should be available
	if (!g_CS2ADatabase.Init())
	{
		MMU_LOG_WARN("Failed to initialize database interface. Is sql_mm loaded?\n");
		MMU_LOG_WARN("Ban checking disabled. Only flat-file admins will be used.\n");
		return;
	}

	// Read once, before anything can be queued.
	// Enqueue rewrites the file from memory, so a later read would either come too late to save the old entries or load duplicates of new ones.
	// Still the first read, since nothing is queued before Init succeeds and it only succeeds once.
	// Queued bans and blocks go back to being enforced from memory.
	g_CS2AOfflineQueue.LoadFromFile(
		[](const std::string &note)
		{
			std::function<void()> written = g_CS2ABanManager.RestorePending(note);
			return written ? written : g_CS2ACommManager.RestorePending(note);
		});

	g_CS2ADatabase.Connect(
		[this](bool success)
		{
			if (success)
			{
				MMU_LOG_INFO("Database ready.\n");
				OnDatabaseReady();
			}
			else
			{
				MMU_LOG_WARN("Database connection failed! Bans will not be enforced.\n");
				// The startup reload ran before Init and skipped the admin backup.
				g_CS2AAdminManager.ReloadAdmins();
			}
		});
}

void CS2APlugin::OnDatabaseReady()
{
	m_iReconnectAttempts = 0;
	m_bReconnectGaveUp = false;

	if (g_CS2AConfig.general.serverId == -1 && g_CS2ADatabase.IsMySQL())
	{
		CS2A_LookupServer(g_CS2AConfig.general.autoAddServer);
	}

	if (g_CS2AOfflineQueue.HasItems())
	{
		g_CS2AOfflineQueue.ProcessQueue();
	}

	// Admin data is whatever the last reload could reach. Pick up the DB side now.
	g_CS2AAdminManager.ReloadAdmins();

	// Anyone who connected while the DB was unreachable was never ban or comm checked.
	RecheckConnectedPlayers();
}

void CS2APlugin::ReloadAll(bool byAdmin)
{
	ReloadConfig(byAdmin);

	CS2A_LoadTranslations();
	g_CS2AMapManager.LoadMapList();
	if (byAdmin)
	{
		g_CS2AMapManager.ReloadRtvMaps();
	}

	// Tags before admins: the admin reload ends by re-applying every clan tag, which walks a dropped tag back off the scoreboard.
	g_CS2ATagManager.LoadTags();
	g_CS2AForeignPlugins.Refresh();
	g_CS2AAdminManager.ReloadAdmins();

	if (byAdmin)
	{
		RecheckConnectedPlayers();
	}
}

void CS2APlugin::ReloadConfig(bool byAdmin)
{
	char path[512];
	snprintf(path, sizeof(path), "%s/cfg/cs2admin/core.cfg", g_SMAPI->GetBaseDir());

	const std::string prefix = g_CS2AConfig.database.prefix;
	if (!CS2A_LoadConfig(path, g_CS2AConfig))
	{
		MMU_LOG_WARN("Failed to reload config from %s, keeping the loaded one.\n", path);
		return;
	}
	MMU_LOG_INFO("Config reloaded from %s\n", path);

	if (!m_bConfigLoaded)
	{
		// Startup skipped the DB for want of a config.
		m_bConfigLoaded = true;
		StartDatabase();
		return;
	}

	// Every query takes the prefix from the config, so a new one needs its tables now.
	if (g_CS2AConfig.database.prefix != prefix && g_CS2ADatabase.IsConnected())
	{
		g_CS2ADatabase.CreateSchema();
	}

	// Also how an admin gets the DB back after the reconnect loop gave up. A map change leaves the count alone.
	if (byAdmin)
	{
		if (m_bReconnectGaveUp)
		{
			MMU_LOG_INFO("Resuming database reconnection attempts.\n");
		}
		m_iReconnectAttempts = 0;
		m_bReconnectGaveUp = false;
		m_flNextReconnect = 0.0;

		// A server added to the panel since connecting gets registered or logged now.
		if (g_CS2AConfig.general.serverId == -1 && g_CS2ADatabase.IsConnected() && g_CS2ADatabase.IsMySQL())
		{
			CS2A_LookupServer(g_CS2AConfig.general.autoAddServer);
		}
	}

	// Not on a map change, OnPluginLoad catches sql_mm.
	if (byAdmin && !g_CS2ADatabase.IsInitialized())
	{
		StartDatabase();
	}
}

void CS2APlugin::OnPluginLoad(PluginId /*id*/)
{
	// mm-cs2menus may have just loaded; re-resolve so menus light up without a restart.
	g_AdminMenus.Refresh();
	// A chat owner may have just loaded, in which case we have to stop owning chat.
	g_CS2AForeignPlugins.Refresh();
	RefreshRtv();
	const bool wasInitialized = g_CS2ADatabase.IsInitialized();
	g_CS2ADatabase.Refresh();
	// sql_mm came back, the reconnect loop may have given up.
	if (!wasInitialized && g_CS2ADatabase.IsInitialized())
	{
		m_iReconnectAttempts = 0;
		m_bReconnectGaveUp = false;
		m_flNextReconnect = 0.0;
	}
	// sql_mm loaded after us.
	if (m_bAllPluginsLoaded && m_bConfigLoaded && !g_CS2ADatabase.IsInitialized())
	{
		StartDatabase();
	}
}

void CS2APlugin::OnPluginUnload(PluginId id)
{
	g_CS2ADatabase.Refresh();
	// Drop our cached pointer if mm-cs2menus is the one going away.
	g_AdminMenus.Refresh();
	// The departing plugin's convars may still be registered at this point.
	g_CS2AForeignPlugins.Refresh(id);
	RefreshRtv(id);
	g_CS2AForwards.DropOwnedBy(id);
}

void CS2APlugin::RefreshRtv(PluginId unloading)
{
	g_CS2AMapManager.RefreshRtv(unloading);
	g_CS2ACommandSystem.YieldMapsCommand(g_CS2AMapManager.HasRtv());
}

KHook::Return<void> CS2APlugin::Hook_OnClientConnected(IServerGameClients *, CPlayerSlot slot, const char *pszName, uint64 xuid,
													   const char *pszNetworkID, const char *pszAddress, bool bFakePlayer)
{
	int slotIdx = slot.Get();

	// Whoever had this slot before may have been an admin, and their flags must not carry over.
	g_CS2AAdminManager.ClearPlayerAdmin(slotIdx);

	// Track player - but defer the ban check until ClientPutInServer, and admin until Steam confirms the SteamID
	g_CS2APlayerManager.OnClientConnected(slotIdx, pszName, xuid, pszAddress, bFakePlayer);
	mmu::cvarquery::OnClientConnected(slotIdx, bFakePlayer);

	if (bFakePlayer)
	{
		return {KHook::Action::Ignore};
	}

	MMU_LOG_INFO("Client connected: \"%s\" (%s) [%s] slot=%d\n", pszName, SteamID64ToAuthId(xuid).c_str(), pszAddress, slotIdx);

	PlayerInfo *player = g_CS2APlayerManager.Get(slotIdx);
	g_CS2AForwards.FireOnClientConnected(slotIdx, player ? player->name.c_str() : "", xuid, pszAddress);
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2APlugin::Hook_ClientActive(IServerGameClients *, CPlayerSlot slot, bool bLoadGame, const char *pszName, uint64 xuid)
{
	// Player is fully in-game.
	// cs2kz drops clan tag overrides for slots that are not in game, so the one sent from ClientPutInServer may not have landed.
	g_CS2ATagManager.UpdateClanTag(slot.Get());
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2APlugin::Hook_ClientPutInServer(IServerGameClients *, CPlayerSlot slot, char const *pszName, ClientPutInServerType_t type,
													   uint64 xuid)
{
	int slotIdx = slot.Get();
	g_CS2APlayerManager.OnClientPutInServer(slotIdx);
	PlayerInfo *player = g_CS2APlayerManager.Get(slotIdx);
	if (!player || player->fakePlayer)
	{
		return {KHook::Action::Ignore};
	}

	// On the SteamID the client claims: Steam may not have confirmed it yet, and a ban must not wait on that.
	const uint64_t steamid64 = player->steamid64;
	g_CS2ABanManager.EnforceBan(slotIdx, steamid64, player->ip.c_str());

	// Not chained behind the ban result, so a gag lands as early as the DB allows.
	// If the player turns out banned, the comm result is dropped once their slot is gone.
	g_CS2ACommManager.VerifyComms(slotIdx, steamid64);

	// Check ban/comm history to notify admins on connect
	if (g_CS2AConfig.checker.printCheckOnConnect)
	{
		CS2A_CheckHistory(steamid64, player->ip.c_str(),
						  [slotIdx, steamid64](int banCount, int muteCount, int gagCount)
						  {
							  if (banCount > 0 || muteCount > 0 || gagCount > 0)
							  {
								  if (PlayerInfo *p = g_CS2APlayerManager.GetHeldBy(slotIdx, steamid64))
								  {
									  CS2A_ChatToAdminsT("Player \"%s\" (%s) has %d ban(s), %d mute(s), %d gag(s) on record.\n", p->name.c_str(),
														 p->authid.c_str(), banCount, muteCount, gagCount);
								  }
							  }
						  });
	}

	// Steam was faster than the client's loading screen.
	if (player->authenticated)
	{
		OnClientAuthorized(slotIdx);
	}
	return {KHook::Action::Ignore};
}

// In server and confirmed by Steam, whichever came last.
void CS2APlugin::OnClientAuthorized(int slot)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player)
	{
		return;
	}

	MMU_LOG_INFO("Client authenticated: \"%s\" (%s) slot=%d\n", player->name.c_str(), player->authid.c_str(), slot);

	g_CS2AForwards.FireOnClientAuthorized(slot, player->authid.c_str(), player->steamid64);
	g_CS2AForwards.FireOnClientPreAdminCheck(slot);

	g_CS2AAdminManager.AuthorizePlayer(slot);

	// check for ban evasion
	g_CS2ABanManager.CheckSleuth(slot, player->steamid64, player->ip.c_str());
}

KHook::Return<void> CS2APlugin::Hook_ClientDisconnect(IServerGameClients *, CPlayerSlot slot, ENetworkDisconnectionReason reason, const char *pszName,
													  uint64 xuid, const char *pszNetworkID)
{
	int slotIdx = slot.Get();
	// Bots get no connect forward either.
	PlayerInfo *player = g_CS2APlayerManager.Get(slotIdx);
	if (player && !player->fakePlayer)
	{
		g_CS2AForwards.FireOnClientDisconnect(slotIdx);
	}
	g_CS2ATagManager.OnClientDisconnect(slotIdx);
	g_CS2APrompts.OnClientDisconnect(slotIdx);
	g_CS2AAdminManager.ClearPlayerAdmin(slotIdx);
	// A map change disconnects everyone with LOOPSHUTDOWN.
	g_CS2APlayerManager.OnClientDisconnect(slotIdx, reason != NETWORK_DISCONNECT_LOOPSHUTDOWN && reason != NETWORK_DISCONNECT_SHUTDOWN);
	mmu::cvarquery::OnClientDisconnect(slotIdx);
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2APlugin::Hook_DispatchConCommand(ICvar *, ConCommandRef cmd, const CCommandContext &ctx, const CCommand &args)
{
	bool isSayTeam = false;
	int slotIdx = mmu::SaySlot(cmd, ctx, &isSayTeam);
	if (slotIdx < 0)
	{
		return {KHook::Action::Ignore};
	}

	// Before any early return, the post hook pops this no matter how the pre hooks end.
	g_CS2AChatProcessor.PushSay(slotIdx);

	// A client that isn't put in server yet can't legitimately chat, and the game can print its line as a console message.
	PlayerInfo *speaker = g_CS2APlayerManager.Get(slotIdx);
	if (!speaker || (!speaker->fakePlayer && !speaker->inGame))
	{
		MMU_LOG_INFO("Blocked chat from slot %d, not fully in game.\n", slotIdx);
		return {KHook::Action::Supersede};
	}

	const char *message = args.ArgC() > 1 ? args.Arg(1) : "";

	// Prompt answers, like a typed ban reason, are hidden.
	if (g_CS2APrompts.Consume(slotIdx, message))
	{
		return {KHook::Action::Supersede};
	}

	// Chat flood detection (before command processing)
	if (g_CS2AConfig.chatFlood.cooldown > 0.0f && !g_CS2AAdminManager.PlayerHasFlag(slotIdx, CS2ADMIN_FLAG_GENERIC))
	{
		PlayerInfo *player = speaker;
		if (!player->fakePlayer)
		{
			// Not curtime, which restarts every map and would make every message after a map change look like flooding.
			double now = Plat_FloatTime();
			double timeSince = now - player->lastChatTime;

			if (timeSince < g_CS2AConfig.chatFlood.cooldown)
			{
				player->chatMessageCount++;

				if (player->chatMessageCount >= g_CS2AConfig.chatFlood.maxMessages)
				{
					// BlockPlayer announces the gag itself, and returns 0 when a forward blocked it.
					bool autoGagged = g_CS2AConfig.chatFlood.gagMinutes > 0 && !player->gag.active
									  && g_CS2ACommManager.BlockPlayer(slotIdx, COMM_GAG, g_CS2AConfig.chatFlood.gagMinutes, "Chat flood", -1) != 0;
					if (!autoGagged)
					{
						CS2A_PrintToChatT(slotIdx, "Slow down! You are sending messages too fast.\n");
					}

					player->chatMessageCount = 0;
					player->lastChatTime = now;
					return {KHook::Action::Supersede};
				}
			}
			else
			{
				// Reset counter if enough time passed
				player->chatMessageCount = 0;
			}

			player->lastChatTime = now;
		}
	}

	// Process chat commands (! and / prefixed) BEFORE checking gag.
	// This allows gagged players to still run commands like !ungag requests.
	// A command with the normal prefix stays visible, so it falls through to the gag check and chat rendering below.
	bool silent = false;
	if (g_CS2ACommandSystem.ProcessChatMessage(slotIdx, message, silent) && silent)
	{
		return {KHook::Action::Supersede};
	}

	// Block gagged players from sending normal chat
	if (g_CS2ACommManager.IsGagged(slotIdx))
	{
		MMU_LOG_INFO("Blocked chat from gagged player in slot %d\n", slotIdx);
		return {KHook::Action::Supersede};
	}

	// Render the line ourselves and stop the game from rendering its own.
	// The line itself is swapped in Hook_PostEvent, and only if no plugin supersedes this say.
	if (g_CS2AChatProcessor.ShouldRender(slotIdx))
	{
		g_CS2AChatProcessor.RenderSay(mmu::StripSayQuotes(message).c_str(), isSayTeam);
	}

	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2APlugin::Hook_DispatchConCommandPost(ICvar *, ConCommandRef cmd, const CCommandContext &ctx, const CCommand &args)
{
	// Must match the pre hook, which pushes each say popped here.
	if (mmu::SaySlot(cmd, ctx) >= 0)
	{
		g_CS2AChatProcessor.PopSay();
		g_CS2APrompts.EndSay(ctx.GetPlayerSlot().Get());
	}
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2APlugin::Hook_PostEvent(IGameEventSystem *, CSplitScreenSlot nSlot, bool bLocalOnly, int nClientCount, const uint64 *clients,
											   NetMessageInfo_t *pEvent, const CNetMessage *pData, unsigned long nSize, NetChannelBufType_t bufType)
{
	int speaker = g_CS2AChatProcessor.MatchGameLine(pEvent, pData);
	if (speaker < 0)
	{
		return {KHook::Action::Ignore};
	}

	// A null mask means every client. Otherwise bit N is slot N, and 64 slots fit in the first word.
	CPlayerBitVec recipients;
	for (int i = 0; i < 64; i++)
	{
		if (!clients || (clients[0] & (1ull << i)))
		{
			recipients.Set(i);
		}
	}
	g_CS2AChatProcessor.RenderPending(speaker, recipients);
	return {KHook::Action::Supersede};
}

KHook::Return<void> CS2APlugin::Hook_PostEventFilter(IGameEventSystem *, CSplitScreenSlot nSlot, bool bLocalOnly, IRecipientFilter *pFilter,
													 NetMessageInfo_t *pEvent, const CNetMessage *pData, unsigned long nSize)
{
	int speaker = g_CS2AChatProcessor.MatchGameLine(pEvent, pData);
	if (speaker < 0 || !pFilter)
	{
		return {KHook::Action::Ignore};
	}
	g_CS2AChatProcessor.RenderPending(speaker, pFilter->GetRecipients());
	return {KHook::Action::Supersede};
}

KHook::Return<void> CS2APlugin::Hook_ClientSettingsChanged(IServerGameClients *, CPlayerSlot slot)
{
	// Without this, announcements, logs and ban rows keep the name the player joined with.
	PlayerInfo *player = g_CS2APlayerManager.Get(slot.Get());
	if (!player || player->fakePlayer)
	{
		return {KHook::Action::Ignore};
	}
	// A post hook, so the game has applied the new settings to the controller by now.
	CCSPlayerController *controller = CCSPlayerController::FromSlot(slot.Get());
	const std::string name = controller ? str::Trim(CS2A_StripControlChars(controller->GetPlayerName())) : std::string();
	if (!name.empty() && player->name != name)
	{
		MMU_LOG_INFO("Player \"%s\" (%s) is now \"%s\".\n", player->name.c_str(), player->authid.c_str(), name.c_str());
		player->name = name;
	}
	return {KHook::Action::Ignore};
}

KHook::Return<void> CS2APlugin::Hook_GameFrame(IServerGameDLL *, bool simulating, bool bFirstTick, bool bLastTick)
{
	if (!mmu::GetGameGlobals())
	{
		return {KHook::Action::Ignore};
	}

	g_CS2AMapManager.Tick();
	g_CS2ATagManager.ReassertClanTags();
	g_CS2ABanManager.RunFrame();

	// Steam confirms a SteamID some time after the client connects, before or after ClientPutInServer.
	g_CS2APlayerManager.RunFrame(
		[this](int slot)
		{
			if (g_CS2APlayerManager.Get(slot)->inGame)
			{
				OnClientAuthorized(slot);
			}
		});

	const double now = Plat_FloatTime();

	// Check for expired timed comm blocks (every 1 second)
	if (now >= m_flNextExpiryCheck)
	{
		m_flNextExpiryCheck = now + 1.0;
		g_CS2ACommManager.CheckExpiredComms();
		g_CS2APrompts.Expire();
		g_CS2AAdminManager.RetryStuckReload();
	}

	if (now >= m_flNextCheckRetry)
	{
		m_flNextCheckRetry = now + 30.0;
		for (int i = 0; g_CS2ADatabase.IsConnected() && i < MAXPLAYERS; i++)
		{
			const PlayerInfo *player = g_CS2APlayerManager.Get(i);
			if (player && player->checkFailed)
			{
				RecheckPlayer(i);
			}
		}
	}

	// Process offline queue (every processQueueMinutes minutes)
	if (now >= m_flNextQueueProcess)
	{
		m_flNextQueueProcess = now + (g_CS2AConfig.general.processQueueMinutes * 60.0);
		if (g_CS2ADatabase.IsConnected() && g_CS2AOfflineQueue.HasItems())
		{
			g_CS2AOfflineQueue.ProcessQueue();
		}
	}

	// DB reconnection timer.
	// IsConnecting() must be checked.
	const int maxAttempts = g_CS2AConfig.general.maxReconnectAttempts;
	if (m_bConfigLoaded && g_CS2ADatabase.IsInitialized() && !g_CS2ADatabase.IsConnected() && !g_CS2ADatabase.IsConnecting() && !m_bReconnectGaveUp
		&& (maxAttempts <= 0 || m_iReconnectAttempts < maxAttempts) && now >= m_flNextReconnect)
	{
		m_flNextReconnect = now + g_CS2AConfig.general.retryTime;
		m_iReconnectAttempts++;

		if (maxAttempts > 0)
		{
			MMU_LOG_INFO("Attempting database reconnection (attempt %d/%d)...\n", m_iReconnectAttempts, maxAttempts);
		}
		else
		{
			MMU_LOG_INFO("Attempting database reconnection (attempt %d)...\n", m_iReconnectAttempts);
		}

		g_CS2ADatabase.Connect(
			[this, maxAttempts](bool success)
			{
				if (success)
				{
					MMU_LOG_INFO("Database reconnected!\n");
					OnDatabaseReady();
				}
				// Give up after the configured number of attempts (0 = unlimited) to stop log spam.
				else if (maxAttempts > 0 && m_iReconnectAttempts >= maxAttempts && !m_bReconnectGaveUp)
				{
					m_bReconnectGaveUp = true;
					MMU_LOG_WARN("Database reconnection failed after %d attempts. Giving up and running offline.\n", maxAttempts);
					CS2A_ChatToAdminsT("The database is unreachable and no longer retried. Stored bans and blocks are not enforced until "
									   "mm_admin_reload.\n");
				}
			});
	}
	return {KHook::Action::Ignore};
}

void CS2APlugin::OnLateLoad()
{
	MMU_LOG_INFO("Late load detected - processing existing players...\n");

	// Grab entity system pointer on late load (map already active)
	if (!g_pEntitySystem)
	{
		g_pEntitySystem = GameEntitySystem();
	}

	if (!mmu::GetGameGlobals())
	{
		return;
	}

	g_CS2APlayerManager.OnLateLoad();
	for (int i = 0; i < MAXPLAYERS; i++)
	{
		PlayerInfo *player = g_CS2APlayerManager.Get(i);
		if (!player || player->fakePlayer)
		{
			continue;
		}

		// Hook_GameFrame authorizes the ones Steam has confirmed.
		// The ban and comm checks need the DB, so they run from RecheckConnectedPlayers once it is ready.
		// Their language was never queried either.
		mmu::cvarquery::OnClientConnected(i, false);

		MMU_LOG_INFO("Late load: processing player (%s) in slot %d\n", player->authid.c_str(), i);
	}
}

void CS2APlugin::OnLevelInit(char const *pMapName, char const *pMapEntities, char const *pOldLevel, char const *pLandmarkName, bool loadGame,
							 bool background)
{
	MMU_LOG_INFO("Map loading: %s\n", pMapName);

	// Grab entity system pointer (available once a map is loaded)
	g_pEntitySystem = GameEntitySystem();
	if (!g_pEntitySystem)
	{
		MMU_LOG_WARN("Could not acquire CGameEntitySystem\n");
	}

	g_CS2AMapManager.OnMapStart();

	if (m_bSkipLevelInitReload)
	{
		m_bSkipLevelInitReload = false;
	}
	else
	{
		ReloadAll(false);
	}
}
