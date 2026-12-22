#include "chat_prompt.h"

#include "utils/chat_command.h"
#include "utils/str.h"

#include "src/command/command_system.h"
#include "src/config/config.h"
#include "src/player/player_manager.h"
#include "src/utils/print_utils.h"

CS2AChatPrompts g_CS2APrompts;

void CS2AChatPrompts::Prompt(int slot, TextFn onText, CancelFn onCancel, bool anyText)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player)
	{
		return;
	}
	const CancelFn replaced = std::move(m_prompts[slot].onCancel);
	m_prompts[slot] = {player->steamid64, Plat_FloatTime() + 60.0, std::move(onText), std::move(onCancel), anyText};
	if (replaced)
	{
		replaced(slot);
	}
}

bool CS2AChatPrompts::Waiting(int slot) const
{
	if (!mmu::ValidSlot(slot) || !m_prompts[slot].onText)
	{
		return false;
	}
	return g_CS2APlayerManager.GetHeldBy(slot, m_prompts[slot].steamid64) != nullptr;
}

void CS2AChatPrompts::Expire()
{
	const double now = Plat_FloatTime();
	for (int slot = 0; slot < MAXPLAYERS; slot++)
	{
		Pending &prompt = m_prompts[slot];
		if (!prompt.onText)
		{
			continue;
		}
		if (!Waiting(slot))
		{
			prompt = {};
			continue;
		}
		if (now <= prompt.expires)
		{
			continue;
		}
		auto onCancel = std::move(prompt.onCancel);
		prompt = {};
		CS2A_ReplyToCommandT(slot, "No answer in time, your chat is public again.\n");
		if (onCancel)
		{
			onCancel(slot);
		}
	}
}

void CS2AChatPrompts::OnClientDisconnect(int slot)
{
	if (mmu::ValidSlot(slot))
	{
		m_prompts[slot] = {};
	}
}

bool CS2AChatPrompts::IsChatHidden(int slot) const
{
	return mmu::ValidSlot(slot) && (Waiting(slot) || m_sayHidden[slot]);
}

void CS2AChatPrompts::HideSay(int slot)
{
	if (mmu::ValidSlot(slot))
	{
		m_sayHidden[slot] = true;
	}
}

void CS2AChatPrompts::EndSay(int slot)
{
	if (mmu::ValidSlot(slot))
	{
		m_sayHidden[slot] = false;
	}
}

bool CS2AChatPrompts::Consume(int slot, const char *message)
{
	if (!Waiting(slot))
	{
		return false;
	}

	std::string text = mmu::StripSayQuotes(message);
	if (text.empty())
	{
		return false;
	}
	const bool prefixed = g_CS2AConfig.general.commandPrefix.find(text[0]) != std::string::npos
						  || g_CS2AConfig.general.silentCommandPrefix.find(text[0]) != std::string::npos;
	std::string word = str::ToLower(prefixed ? text.substr(1) : text);
	if (word == "cancel")
	{
		auto onCancel = std::move(m_prompts[slot].onCancel);
		m_prompts[slot] = {};
		HideSay(slot);
		CS2A_ReplyToCommandT(slot, "Cancelled.\n");
		if (onCancel)
		{
			onCancel(slot);
		}
		return true;
	}
	if (prefixed && (!m_prompts[slot].anyText || g_CS2ACommandSystem.IsCommandLine(text)))
	{
		return false;
	}

	// Cleared first, since the callback may prompt again.
	auto onText = std::move(m_prompts[slot].onText);
	m_prompts[slot] = {};
	HideSay(slot);
	onText(slot, text);
	return true;
}
