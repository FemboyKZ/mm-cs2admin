#include "translations.h"

#include "game/cvarquery.h"
#include "src/common.h"
#include "src/config/config.h"

#include <cstdarg>
#include <cstdio>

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
	std::string tmpl = CS2A_Translate(slot, phrase);
	char buffer[512];
	va_list args;
	va_start(args, phrase);
	vsnprintf(buffer, sizeof(buffer), tmpl.c_str(), args);
	va_end(args);
	return buffer;
}
