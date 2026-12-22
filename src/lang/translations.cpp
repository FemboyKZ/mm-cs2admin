#include "translations.h"

#include "game/cvarquery.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/config/config.h"

#include <cstdarg>

mmu::Translations g_CS2ATranslations;

void CS2A_LoadTranslations()
{
	g_CS2ATranslations.Load(g_SMAPI->GetBaseDir(), "cs2admin");
	g_CS2ATranslations.SetDefaultLanguage(g_CS2AConfig.general.defaultLanguage);
}

std::string CS2A_Translate(int slot, const char *phrase)
{
	return mmu::cvarquery::Translate(g_CS2ATranslations, slot, phrase);
}

std::string CS2A_Format(int slot, const char *phrase, ...)
{
	va_list args;
	va_start(args, phrase);
	std::string out = str::FormatV(CS2A_Translate(slot, phrase).c_str(), args);
	va_end(args);
	return out;
}

std::string CS2A_TranslateReason(int slot, const std::string &reason)
{
	static const char *const kDefaults[] = {"Banned", "Kicked", "Muted", "Gagged", "Silenced", "Chat flood", "Blocked from web panel"};
	for (const char *def : kDefaults)
	{
		if (reason == def)
		{
			return CS2A_Translate(slot, def);
		}
	}
	return reason;
}
