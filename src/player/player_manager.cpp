#include "player_manager.h"
#include "src/lang/translations.h"
#include "sdk/entity/ccsplayercontroller.h"
#include "sdk/schema.h"

#include <algorithm>

CS2APlayerManager g_CS2APlayerManager;

void CS2APlayerManager::OnClientConnected(int slot, const char *name, uint64_t xuid, const char *address, bool fakePlayer)
{
	Players::OnClientConnected(slot, name, xuid, address, fakePlayer);
	if (PlayerInfo *p = Get(slot))
	{
		p->authid = SteamID64ToAuthId(xuid);
		p->name = str::Trim(CS2A_StripControlChars(p->name));

		auto it = m_carried.find(xuid);
		if (it != m_carried.end())
		{
			if (Plat_FloatTime() - it->second.since < CARRY_TIME)
			{
				p->mute = std::move(it->second.mute);
				p->gag = std::move(it->second.gag);
				p->adminPassword = std::move(it->second.adminPassword);
				p->historyShown = it->second.historyShown;
				p->sleuthShown = it->second.sleuthShown;
			}
			m_carried.erase(it);
		}
	}
}

void CS2APlayerManager::OnClientDisconnect(int slot, bool left)
{
	const PlayerInfo *p = Get(slot);
	if (p && !p->fakePlayer && p->steamid64 != 0)
	{
		if (left)
		{
			AddDisconnectedPlayer(*p);
		}
		else if (p->mute.active || p->gag.active || !p->adminPassword.empty() || p->historyShown || p->sleuthShown)
		{
			const double now = Plat_FloatTime();
			std::erase_if(m_carried, [now](const auto &entry) { return now - entry.second.since >= CARRY_TIME; });
			m_carried[p->steamid64] = {now, p->mute, p->gag, p->adminPassword, p->historyShown, p->sleuthShown};
		}
	}
	Players::OnClientDisconnect(slot);
}

// A bot has no XUID, only FL_FAKECLIENT on its controller.
static bool ControllerIsBot(CCSPlayerController *controller)
{
	const int16_t offset = schema::GetOffset("CBaseEntity", "m_fFlags");
	return controller && offset > 0 && (*reinterpret_cast<uint32_t *>(reinterpret_cast<uintptr_t>(controller) + offset) & FL_FAKECLIENT);
}

void CS2APlayerManager::OnLateLoad()
{
	Players::OnLateLoad();
	for (int i = 0; i < MAXPLAYERS; i++)
	{
		CCSPlayerController *controller = CCSPlayerController::FromSlot(i);
		PlayerInfo *player = Get(i);
		if (!player)
		{
			if (ControllerIsBot(controller))
			{
				OnClientConnected(i, controller->GetPlayerName(), 0, "", true);
			}
			continue;
		}
		player->authid = SteamID64ToAuthId(player->steamid64);
		// Never handed to us, and an empty one breaks rendered chat, ban and comm log rows and sleuth.
		if (controller)
		{
			player->name = str::Trim(CS2A_StripControlChars(controller->GetPlayerName()));
		}
	}
}

int CS2APlayerManager::FindSlotBySteamID64(uint64_t steamid64)
{
	for (int i = 0; i < MAXPLAYERS; i++)
	{
		const PlayerInfo *p = Get(i);
		if (p && p->steamid64 == steamid64)
		{
			return i;
		}
	}
	return -1;
}

PlayerInfo *CS2APlayerManager::GetHeldBy(int slot, uint64_t steamid64)
{
	PlayerInfo *p = Get(slot);
	return p && p->steamid64 == steamid64 ? p : nullptr;
}

void CS2APlayerManager::AddDisconnectedPlayer(const PlayerInfo &player)
{
	DisconnectedPlayer dc;
	dc.name = player.name;
	dc.steamid64 = player.steamid64;
	dc.ip = player.ip;

	dc.disconnectTime = Plat_FloatTime();

	// To the end, so a repeat leaver isn't the first evicted.
	m_disconnected.erase(std::remove_if(m_disconnected.begin(), m_disconnected.end(),
										[&dc](const DisconnectedPlayer &existing) { return existing.steamid64 == dc.steamid64; }),
						 m_disconnected.end());

	if ((int)m_disconnected.size() >= MAX_DISCONNECTED)
	{
		m_disconnected.erase(m_disconnected.begin());
	}

	m_disconnected.push_back(dc);
}

std::string CS2APlayerManager::GetAdminName(int adminSlot, int viewerSlot)
{
	PlayerInfo *admin = Get(adminSlot);
	return admin ? admin->name : CS2A_Translate(viewerSlot, "Console");
}
