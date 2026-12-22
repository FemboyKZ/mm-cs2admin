#ifndef _INCLUDE_CS2A_COMMON_H_
#define _INCLUDE_CS2A_COMMON_H_

#include <ISmmPlugin.h>

#include "utils/chat_colors.h"
#include "sdk/plugin_globals.h"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <string>
#include <cstdio>

// Plugin-specific engine interfaces. Shared ones live in sdk/plugin_globals.h.
class IFileSystem;
extern IFileSystem *g_pFullFileSystem;

// Schema & entity system
class CGameEntitySystem;
extern CGameEntitySystem *g_pEntitySystem;

// SteamID conversion utilities
#include "utils/steamid.h"

// CGlobalVars accessor, only valid during active game
#include "game/print.h"

inline std::string CS2A_GamePath(const std::string &relative)
{
	return std::string(g_SMAPI->GetBaseDir()) + "/" + relative;
}

// Shorten to at most maxBytes without cutting a UTF-8 sequence in half,
// which would leave invalid text in a JSON body or a strict-mode SQL column.
inline void CS2A_TruncateUtf8(std::string &s, size_t maxBytes)
{
	if (s.size() <= maxBytes)
	{
		return;
	}
	size_t cut = maxBytes;
	// Continuation bytes are 10xxxxxx, so step back to the lead byte that starts the sequence being cut.
	while (cut > 0 && (static_cast<unsigned char>(s[cut]) & 0xC0) == 0x80)
	{
		cut--;
	}
	s.resize(cut);
}

// Chat color codes and line breaks, which would let a player recolor a line or fake a second one.
inline std::string CS2A_StripControlChars(std::string text)
{
	text.erase(std::remove_if(text.begin(), text.end(), [](unsigned char c) { return c < 0x20; }), text.end());
	return text;
}

// Control characters would break the queue note and the log line.
inline std::string CS2A_CleanReason(const char *reason, const char *fallback)
{
	std::string text = CS2A_StripControlChars(reason ? reason : "");
	return text.empty() ? fallback : text;
}

#endif // _INCLUDE_CS2A_COMMON_H_
