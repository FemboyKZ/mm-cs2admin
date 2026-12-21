#ifndef _INCLUDE_CS2A_FORWARDS_IMPL_H_
#define _INCLUDE_CS2A_FORWARDS_IMPL_H_

// The registry behind CS2ADMIN_FORWARDS_INTERFACE. Kept out of the interface header, which other plugins include.

#include "interfaces/cs2admin/forwards.h"
#include "interfaces/forward_list.h"

// One entry per forward of ICS2AdminForwards.
#define CS2A_FORWARDS(X) \
	X(BanPlayer) \
	X(UnbanPlayer) \
	X(MutePlayer) \
	X(GagPlayer) \
	X(UnmutePlayer) \
	X(UngagPlayer) \
	X(ReportPlayer) \
	X(ClientPreAdminCheck) \
	X(KickPlayer) \
	X(SlayPlayer) \
	X(SilencePlayer) \
	X(UnsilencePlayer) \
	X(MapChange) \
	X(ClientConnected) \
	X(ClientDisconnect) \
	X(ClientAuthorized) \
	X(AddBan) \
	X(BanIP) \
	X(UnbanIP) \
	X(ClientPostAdminCheck) \
	X(AdminsReloaded)

class CS2AForwards : public ICS2AdminForwards
{
public:
	// Called from CS2APlugin::Unload() to drop all registered callbacks so that
	// no lambda from another (possibly already-unloaded) plugin can be invoked.
	void Shutdown()
	{
#define CS2A_CLEAR(Name) m_on##Name.Clear();
		CS2A_FORWARDS(CS2A_CLEAR)
#undef CS2A_CLEAR
	}

	void DropOwnedBy(PluginId owner)
	{
#define CS2A_DROP(Name) m_on##Name.Drop(owner);
		CS2A_FORWARDS(CS2A_DROP)
#undef CS2A_DROP
	}

	// Fire returns true when a callback blocked, which only the blockable forwards can do.
#define CS2A_MEMBERS(Name) \
	ForwardHandle RegisterOn##Name(PluginId owner, On##Name##Fn callback) override \
	{ \
		return m_on##Name.Add(owner, std::move(callback)); \
	} \
	void UnregisterOn##Name(ForwardHandle h) override \
	{ \
		m_on##Name.Remove(h); \
	} \
	template<typename... Args> \
	bool FireOn##Name(Args... args) \
	{ \
		return m_on##Name.Fire(args...); \
	}
	CS2A_FORWARDS(CS2A_MEMBERS)
#undef CS2A_MEMBERS

private:
#define CS2A_LIST(Name) mmu::ForwardList<On##Name##Fn> m_on##Name;
	CS2A_FORWARDS(CS2A_LIST)
#undef CS2A_LIST
};

#undef CS2A_FORWARDS

extern CS2AForwards g_CS2AForwards;

#endif // _INCLUDE_CS2A_FORWARDS_IMPL_H_
