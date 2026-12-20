#ifndef _INCLUDE_CS2A_FORWARDS_IMPL_H_
#define _INCLUDE_CS2A_FORWARDS_IMPL_H_

// The registry behind CS2ADMIN_FORWARDS_INTERFACE. Kept out of the interface header, which other plugins include.

#include "interfaces/cs2admin/forwards.h"
#include "interfaces/forward_list.h"

class CS2AForwards : public ICS2AdminForwards
{
public:
	// Called from CS2APlugin::Unload() to drop all registered callbacks so that
	// no lambda from another (possibly already-unloaded) plugin can be invoked.
	void Shutdown()
	{
		EachList([](auto &list) { list.Clear(); });
	}

	void DropOwnedBy(PluginId owner)
	{
		EachList([owner](auto &list) { list.Drop(owner); });
	}

	ForwardHandle RegisterOnBanPlayer(PluginId owner, OnBanPlayerFn callback) override
	{
		return m_onBanPlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnUnbanPlayer(PluginId owner, OnUnbanPlayerFn callback) override
	{
		return m_onUnbanPlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnMutePlayer(PluginId owner, OnMutePlayerFn callback) override
	{
		return m_onMutePlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnGagPlayer(PluginId owner, OnGagPlayerFn callback) override
	{
		return m_onGagPlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnUnmutePlayer(PluginId owner, OnUnmutePlayerFn callback) override
	{
		return m_onUnmutePlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnUngagPlayer(PluginId owner, OnUngagPlayerFn callback) override
	{
		return m_onUngagPlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnReportPlayer(PluginId owner, OnReportPlayerFn callback) override
	{
		return m_onReportPlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnClientPreAdminCheck(PluginId owner, OnClientPreAdminCheckFn callback) override
	{
		return m_onClientPreAdminCheck.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnKickPlayer(PluginId owner, OnKickPlayerFn callback) override
	{
		return m_onKickPlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnSlayPlayer(PluginId owner, OnSlayPlayerFn callback) override
	{
		return m_onSlayPlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnSilencePlayer(PluginId owner, OnSilencePlayerFn callback) override
	{
		return m_onSilencePlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnUnsilencePlayer(PluginId owner, OnUnsilencePlayerFn callback) override
	{
		return m_onUnsilencePlayer.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnMapChange(PluginId owner, OnMapChangeFn callback) override
	{
		return m_onMapChange.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnClientConnected(PluginId owner, OnClientConnectedFn callback) override
	{
		return m_onClientConnected.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnClientDisconnect(PluginId owner, OnClientDisconnectFn callback) override
	{
		return m_onClientDisconnect.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnClientAuthorized(PluginId owner, OnClientAuthorizedFn callback) override
	{
		return m_onClientAuthorized.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnAddBan(PluginId owner, OnAddBanFn callback) override
	{
		return m_onAddBan.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnBanIP(PluginId owner, OnBanIPFn callback) override
	{
		return m_onBanIP.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnUnbanIP(PluginId owner, OnUnbanIPFn callback) override
	{
		return m_onUnbanIP.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnClientPostAdminCheck(PluginId owner, OnClientPostAdminCheckFn callback) override
	{
		return m_onClientPostAdminCheck.Add(owner, std::move(callback));
	}

	ForwardHandle RegisterOnAdminsReloaded(PluginId owner, OnAdminsReloadedFn callback) override
	{
		return m_onAdminsReloaded.Add(owner, std::move(callback));
	}

	void UnregisterOnBanPlayer(ForwardHandle h) override
	{
		m_onBanPlayer.Remove(h);
	}

	void UnregisterOnUnbanPlayer(ForwardHandle h) override
	{
		m_onUnbanPlayer.Remove(h);
	}

	void UnregisterOnMutePlayer(ForwardHandle h) override
	{
		m_onMutePlayer.Remove(h);
	}

	void UnregisterOnGagPlayer(ForwardHandle h) override
	{
		m_onGagPlayer.Remove(h);
	}

	void UnregisterOnUnmutePlayer(ForwardHandle h) override
	{
		m_onUnmutePlayer.Remove(h);
	}

	void UnregisterOnUngagPlayer(ForwardHandle h) override
	{
		m_onUngagPlayer.Remove(h);
	}

	void UnregisterOnReportPlayer(ForwardHandle h) override
	{
		m_onReportPlayer.Remove(h);
	}

	void UnregisterOnClientPreAdminCheck(ForwardHandle h) override
	{
		m_onClientPreAdminCheck.Remove(h);
	}

	void UnregisterOnKickPlayer(ForwardHandle h) override
	{
		m_onKickPlayer.Remove(h);
	}

	void UnregisterOnSlayPlayer(ForwardHandle h) override
	{
		m_onSlayPlayer.Remove(h);
	}

	void UnregisterOnSilencePlayer(ForwardHandle h) override
	{
		m_onSilencePlayer.Remove(h);
	}

	void UnregisterOnUnsilencePlayer(ForwardHandle h) override
	{
		m_onUnsilencePlayer.Remove(h);
	}

	void UnregisterOnMapChange(ForwardHandle h) override
	{
		m_onMapChange.Remove(h);
	}

	void UnregisterOnClientConnected(ForwardHandle h) override
	{
		m_onClientConnected.Remove(h);
	}

	void UnregisterOnClientDisconnect(ForwardHandle h) override
	{
		m_onClientDisconnect.Remove(h);
	}

	void UnregisterOnClientAuthorized(ForwardHandle h) override
	{
		m_onClientAuthorized.Remove(h);
	}

	void UnregisterOnAddBan(ForwardHandle h) override
	{
		m_onAddBan.Remove(h);
	}

	void UnregisterOnBanIP(ForwardHandle h) override
	{
		m_onBanIP.Remove(h);
	}

	void UnregisterOnUnbanIP(ForwardHandle h) override
	{
		m_onUnbanIP.Remove(h);
	}

	void UnregisterOnClientPostAdminCheck(ForwardHandle h) override
	{
		m_onClientPostAdminCheck.Remove(h);
	}

	void UnregisterOnAdminsReloaded(ForwardHandle h) override
	{
		m_onAdminsReloaded.Remove(h);
	}

	// Fire forwards. Blockable ones return true if any callback blocked.

	bool FireOnBanPlayer(int targetSlot, int adminSlot, int timeMinutes, const char *reason)
	{
		return m_onBanPlayer.Fire(targetSlot, adminSlot, timeMinutes, reason);
	}

	bool FireOnMutePlayer(int targetSlot, int adminSlot, int timeMinutes, const char *reason)
	{
		return m_onMutePlayer.Fire(targetSlot, adminSlot, timeMinutes, reason);
	}

	bool FireOnGagPlayer(int targetSlot, int adminSlot, int timeMinutes, const char *reason)
	{
		return m_onGagPlayer.Fire(targetSlot, adminSlot, timeMinutes, reason);
	}

	bool FireOnKickPlayer(int targetSlot, int adminSlot, const char *reason)
	{
		return m_onKickPlayer.Fire(targetSlot, adminSlot, reason);
	}

	bool FireOnSlayPlayer(int targetSlot, int adminSlot)
	{
		return m_onSlayPlayer.Fire(targetSlot, adminSlot);
	}

	bool FireOnSilencePlayer(int targetSlot, int adminSlot, int timeMinutes, const char *reason)
	{
		return m_onSilencePlayer.Fire(targetSlot, adminSlot, timeMinutes, reason);
	}

	bool FireOnAddBan(const char *authid, int adminSlot, int timeMinutes, const char *reason)
	{
		return m_onAddBan.Fire(authid, adminSlot, timeMinutes, reason);
	}

	bool FireOnBanIP(const char *ip, int adminSlot, int timeMinutes, const char *reason)
	{
		return m_onBanIP.Fire(ip, adminSlot, timeMinutes, reason);
	}

	void FireOnUnbanIP(const char *ip, int adminSlot)
	{
		m_onUnbanIP.Fire(ip, adminSlot);
	}

	void FireOnClientPostAdminCheck(int slot)
	{
		m_onClientPostAdminCheck.Fire(slot);
	}

	void FireOnAdminsReloaded()
	{
		m_onAdminsReloaded.Fire();
	}

	bool FireOnMapChange(const char *mapName, int adminSlot)
	{
		return m_onMapChange.Fire(mapName, adminSlot);
	}

	void FireOnUnbanPlayer(const char *authid, int adminSlot)
	{
		m_onUnbanPlayer.Fire(authid, adminSlot);
	}

	void FireOnUnmutePlayer(int targetSlot, int adminSlot)
	{
		m_onUnmutePlayer.Fire(targetSlot, adminSlot);
	}

	void FireOnUngagPlayer(int targetSlot, int adminSlot)
	{
		m_onUngagPlayer.Fire(targetSlot, adminSlot);
	}

	void FireOnUnsilencePlayer(int targetSlot, int adminSlot)
	{
		m_onUnsilencePlayer.Fire(targetSlot, adminSlot);
	}

	void FireOnReportPlayer(int reporterSlot, int targetSlot, const char *reason)
	{
		m_onReportPlayer.Fire(reporterSlot, targetSlot, reason);
	}

	void FireOnClientPreAdminCheck(int slot)
	{
		m_onClientPreAdminCheck.Fire(slot);
	}

	void FireOnClientConnected(int slot, const char *name, uint64_t steamid64, const char *ip)
	{
		m_onClientConnected.Fire(slot, name, steamid64, ip);
	}

	void FireOnClientDisconnect(int slot)
	{
		m_onClientDisconnect.Fire(slot);
	}

	void FireOnClientAuthorized(int slot, const char *authid, uint64_t steamid64)
	{
		m_onClientAuthorized.Fire(slot, authid, steamid64);
	}

private:
	template<typename F>
	void EachList(F f)
	{
		f(m_onBanPlayer);
		f(m_onUnbanPlayer);
		f(m_onMutePlayer);
		f(m_onGagPlayer);
		f(m_onUnmutePlayer);
		f(m_onUngagPlayer);
		f(m_onUnsilencePlayer);
		f(m_onReportPlayer);
		f(m_onClientPreAdminCheck);
		f(m_onKickPlayer);
		f(m_onSlayPlayer);
		f(m_onSilencePlayer);
		f(m_onMapChange);
		f(m_onClientConnected);
		f(m_onClientDisconnect);
		f(m_onClientAuthorized);
		f(m_onAddBan);
		f(m_onBanIP);
		f(m_onUnbanIP);
		f(m_onClientPostAdminCheck);
		f(m_onAdminsReloaded);
	}

	mmu::ForwardList<OnBanPlayerFn> m_onBanPlayer;
	mmu::ForwardList<OnUnbanPlayerFn> m_onUnbanPlayer;
	mmu::ForwardList<OnMutePlayerFn> m_onMutePlayer;
	mmu::ForwardList<OnGagPlayerFn> m_onGagPlayer;
	mmu::ForwardList<OnUnmutePlayerFn> m_onUnmutePlayer;
	mmu::ForwardList<OnUngagPlayerFn> m_onUngagPlayer;
	mmu::ForwardList<OnReportPlayerFn> m_onReportPlayer;
	mmu::ForwardList<OnClientPreAdminCheckFn> m_onClientPreAdminCheck;
	mmu::ForwardList<OnKickPlayerFn> m_onKickPlayer;
	mmu::ForwardList<OnSlayPlayerFn> m_onSlayPlayer;
	mmu::ForwardList<OnSilencePlayerFn> m_onSilencePlayer;
	mmu::ForwardList<OnUnsilencePlayerFn> m_onUnsilencePlayer;
	mmu::ForwardList<OnMapChangeFn> m_onMapChange;
	mmu::ForwardList<OnClientConnectedFn> m_onClientConnected;
	mmu::ForwardList<OnClientDisconnectFn> m_onClientDisconnect;
	mmu::ForwardList<OnClientAuthorizedFn> m_onClientAuthorized;
	mmu::ForwardList<OnAddBanFn> m_onAddBan;
	mmu::ForwardList<OnBanIPFn> m_onBanIP;
	mmu::ForwardList<OnUnbanIPFn> m_onUnbanIP;
	mmu::ForwardList<OnClientPostAdminCheckFn> m_onClientPostAdminCheck;
	mmu::ForwardList<OnAdminsReloadedFn> m_onAdminsReloaded;
};

extern CS2AForwards g_CS2AForwards;

#endif // _INCLUDE_CS2A_FORWARDS_IMPL_H_
