#ifndef _INCLUDE_CS2A_CHAT_PROMPT_H_
#define _INCLUDE_CS2A_CHAT_PROMPT_H_

#include "src/common.h"

#include <functional>
#include <string>

// Answers typed in chat, like a ban reason or a password.
class CS2AChatPrompts
{
public:
	using TextFn = std::function<void(int slot, const std::string &text)>;
	using CancelFn = std::function<void(int slot)>;

	// Hands the slot's next chat line to onText.
	// "cancel" drops it and calls onCancel, commands still run, and it expires after a minute.
	// anyText also takes a prefixed line that names no command, for passwords.
	// Cancels a prompt already waiting.
	void Prompt(int slot, TextFn onText, CancelFn onCancel = nullptr, bool anyText = false);
	// True when a waiting prompt took the line.
	bool Consume(int slot, const std::string &text);
	// Says so when a prompt runs out, so a late answer isn't typed into public chat unawares.
	void Expire();
	void OnClientDisconnect(int slot);

	void HideSay(int slot);
	// Say post-hook.
	void EndSay(int slot);
	// See ICS2Admin::IsChatHidden.
	bool IsChatHidden(int slot) const;

private:
	struct Pending
	{
		uint64_t steamid64 = 0; // so a prompt never passes to the slot's next player
		double expires = 0.0;
		TextFn onText;
		CancelFn onCancel;
		bool anyText = false;
	};

	bool Waiting(int slot) const;

	Pending m_prompts[MAXPLAYERS];
	bool m_sayHidden[MAXPLAYERS] = {};
};

extern CS2AChatPrompts g_CS2APrompts;

#endif // _INCLUDE_CS2A_CHAT_PROMPT_H_
