#include "chat_flood.h"

#include "src/admin/admin_manager.h"
#include "src/comm/comm_manager.h"
#include "src/config/config.h"
#include "src/player/player_manager.h"
#include "src/utils/print_utils.h"

bool CS2A_BlockChatFlood(int slot)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player || player->fakePlayer || g_CS2AConfig.chatFlood.cooldown <= 0.0f || g_CS2AAdminManager.PlayerHasFlag(slot, CS2ADMIN_FLAG_GENERIC))
	{
		return false;
	}

	// Not curtime, which restarts every map and would make every message after a map change look like flooding.
	const double now = Plat_FloatTime();
	const bool rapid = now - player->lastChatTime < g_CS2AConfig.chatFlood.cooldown;
	player->lastChatTime = now;
	if (!rapid)
	{
		player->chatMessageCount = 0;
		return false;
	}
	if (++player->chatMessageCount < g_CS2AConfig.chatFlood.maxMessages)
	{
		return false;
	}
	player->chatMessageCount = 0;

	// BlockPlayer announces the gag itself, and returns 0 when a forward blocked it.
	const bool autoGagged = g_CS2AConfig.chatFlood.gagMinutes > 0 && !player->gag.active
							&& g_CS2ACommManager.BlockPlayer(slot, COMM_GAG, g_CS2AConfig.chatFlood.gagMinutes, "Chat flood", -1) != 0;
	if (!autoGagged)
	{
		CS2A_PrintToChatT(slot, "Slow down! You are sending messages too fast.\n");
	}
	return true;
}
