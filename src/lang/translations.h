#ifndef _INCLUDE_CS2A_TRANSLATIONS_H_
#define _INCLUDE_CS2A_TRANSLATIONS_H_

#include "utils/translations.h"

#include <string>

// SourceMod-style phrase tables for CS2Admin's chat and command text, resolved per client language.
extern mmu::Translations g_CS2ATranslations;

// Reloads phrase tables. Call after (re)loading the plugin config.
void CS2A_LoadTranslations();

// Translate `phrase` into the language of the client in `slot`.
// Convenience wrapper over g_CS2ATranslations for building menu titles and labels.
std::string CS2A_Translate(int slot, const char *phrase);

// CS2A_Translate with the phrase's format specifiers filled in.
std::string CS2A_Format(int slot, const char *phrase, ...);

// A reason in the language of `slot` when it is one of the defaults the plugin writes, else as typed.
std::string CS2A_TranslateReason(int slot, const std::string &reason);

#endif // _INCLUDE_CS2A_TRANSLATIONS_H_
