#include "admin_api.h"

#include "interfaces/cs2admin/ics2admin.h"
#include "src/admin/admin_manager.h"
#include "src/ban/ban_manager.h"
#include "src/chat/chat_prompt.h"
#include "src/comm/comm_manager.h"
#include "src/player/player_manager.h"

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

ICS2Admin *CS2A_AdminAPI()
{
	static CS2AdminAPI api;
	return &api;
}
