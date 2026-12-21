#ifndef _INCLUDE_CS2A_PLUGIN_H_
#define _INCLUDE_CS2A_PLUGIN_H_

#include "common.h"
#include "version_gen.h"
#include "interfaces/cs2admin/ics2admin.h"

class CS2APlugin : public ISmmPlugin, public IMetamodListener
{
public:
	bool Load(PluginId id, ISmmAPI *ismm, char *error, size_t maxlen, bool late);
	bool Unload(char *error, size_t maxlen);
	void AllPluginsLoaded();

public: // IMetamodListener
	void OnLevelInit(char const *pMapName, char const *pMapEntities, char const *pOldLevel, char const *pLandmarkName, bool loadGame,
					 bool background);
	void *OnMetamodQuery(const char *iface, int *ret);
	// Re-resolve optional sibling-plugin interfaces (mm-cs2menus) when plugins load/unload at runtime.
	void OnPluginLoad(PluginId id);
	void OnPluginUnload(PluginId id);

public:
	CS2APlugin();

public: // Hooks
	KHook::Return<void> Hook_GameFrame(IServerGameDLL *, bool simulating, bool bFirstTick, bool bLastTick);
	KHook::Return<void> Hook_OnClientConnected(IServerGameClients *, CPlayerSlot slot, const char *pszName, uint64 xuid, const char *pszNetworkID,
											   const char *pszAddress, bool bFakePlayer);
	KHook::Return<void> Hook_ClientActive(IServerGameClients *, CPlayerSlot slot, bool bLoadGame, const char *pszName, uint64 xuid);
	KHook::Return<void> Hook_ClientDisconnect(IServerGameClients *, CPlayerSlot slot, ENetworkDisconnectionReason reason, const char *pszName,
											  uint64 xuid, const char *pszNetworkID);
	KHook::Return<void> Hook_ClientPutInServer(IServerGameClients *, CPlayerSlot slot, char const *pszName, ClientPutInServerType_t type,
											   uint64 xuid);
	KHook::Return<void> Hook_ClientSettingsChanged(IServerGameClients *, CPlayerSlot slot);
	KHook::Return<void> Hook_DispatchConCommand(ICvar *, ConCommandRef cmd, const CCommandContext &ctx, const CCommand &args);
	KHook::Return<void> Hook_DispatchConCommandPost(ICvar *, ConCommandRef cmd, const CCommandContext &ctx, const CCommand &args);
	// Both PostEventAbstract overloads, since nothing says which one the game sends its chat line through.
	KHook::Return<void> Hook_PostEvent(IGameEventSystem *, CSplitScreenSlot nSlot, bool bLocalOnly, int nClientCount, const uint64 *clients,
									   NetMessageInfo_t *pEvent, const CNetMessage *pData, unsigned long nSize, NetChannelBufType_t bufType);
	KHook::Return<void> Hook_PostEventFilter(IGameEventSystem *, CSplitScreenSlot nSlot, bool bLocalOnly, IRecipientFilter *pFilter,
											 NetMessageInfo_t *pEvent, const CNetMessage *pData, unsigned long nSize);

public:
	const char *GetAuthor()
	{
		return PLUGIN_AUTHOR;
	}

	const char *GetName()
	{
		return PLUGIN_DISPLAY_NAME;
	}

	const char *GetDescription()
	{
		return PLUGIN_DESCRIPTION;
	}

	const char *GetURL()
	{
		return PLUGIN_URL;
	}

	const char *GetLicense()
	{
		return PLUGIN_LICENSE;
	}

	const char *GetVersion()
	{
		return PLUGIN_FULL_VERSION;
	}

	const char *GetDate()
	{
		return __DATE__;
	}

	const char *GetLogTag()
	{
		return PLUGIN_LOGTAG;
	}

	// byAdmin (mm_admin_reload) also reloads rtv's maps, re-checks everyone and resumes database reconnects that gave up.
	void ReloadAll(bool byAdmin);

private:
	// Logs this server's sid, and with allowAutoAdd (AutoAddServer) adds the row when none matches.
	void LookupServerID(bool allowAutoAdd);
	void AddServerRow(const std::string &ip, int port);
	void ReloadConfig(bool byAdmin);
	// A failed Init is retried by the next reload.
	void StartDatabase();
	// Shared by the first connect and every reconnect.
	void OnDatabaseReady();
	void OnLateLoad();
	void OnClientAuthorized(int slot);
	// mm_maps steps aside while mm-cs2rockthevote is loaded.
	void RefreshRtv(PluginId unloading = 0);
	// Re-run the ban and comm checks for everyone already on the server.
	// Needed after a config reload and whenever the database becomes reachable again,
	// since players who connected while it was down were never checked.
	void RecheckConnectedPlayers();

	bool m_bLateLoaded = false;
	bool m_bConfigLoaded = false;
	bool m_bAllPluginsLoaded = false;

	// On a normal load the startup path already reloads admins, and the first level init lands right on top of it.
	// Only later level inits are real map changes.
	bool m_bSkipLevelInitReload = false;
	// Plat_FloatTime, not curtime, which restarts every map.
	double m_flNextExpiryCheck = 0.0;
	double m_flNextQueueProcess = 0.0;
	double m_flNextReconnect = 0.0;
	int m_iReconnectAttempts = 0;
	bool m_bReconnectGaveUp = false;

	KHook::Virtual<IServerGameDLL, void, bool, bool, bool> m_GameFrame;
	KHook::Virtual<IServerGameClients, void, CPlayerSlot, bool, const char *, uint64> m_ClientActive;
	KHook::Virtual<IServerGameClients, void, CPlayerSlot, ENetworkDisconnectionReason, const char *, uint64, const char *> m_ClientDisconnect;
	KHook::Virtual<IServerGameClients, void, CPlayerSlot, char const *, ClientPutInServerType_t, uint64> m_ClientPutInServer;
	KHook::Virtual<IServerGameClients, void, CPlayerSlot> m_ClientSettingsChanged;
	KHook::Virtual<IServerGameClients, void, CPlayerSlot, const char *, uint64, const char *, const char *, bool> m_OnClientConnected;
	KHook::Virtual<ICvar, void, ConCommandRef, const CCommandContext &, const CCommand &> m_DispatchConCommand;
	KHook::Virtual<IGameEventSystem, void, CSplitScreenSlot, bool, int, const uint64 *, NetMessageInfo_t *, const CNetMessage *, unsigned long,
				   NetChannelBufType_t>
		m_PostEvent;
	KHook::Virtual<IGameEventSystem, void, CSplitScreenSlot, bool, IRecipientFilter *, NetMessageInfo_t *, const CNetMessage *, unsigned long>
		m_PostEventFilter;
};

extern CS2APlugin g_ThisPlugin;

PLUGIN_GLOBALVARS();

#endif //_INCLUDE_CS2A_PLUGIN_H_
