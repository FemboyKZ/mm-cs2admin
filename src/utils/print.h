#ifndef _INCLUDE_CS2A_PRINT_UTILS_H_
#define _INCLUDE_CS2A_PRINT_UTILS_H_

#include <functional>
#include <string>

// Helper: send a console message to a specific player.
void CS2A_PrintToClient(int slot, const char *fmt, ...);

// Reply to a command: sends to player's console AND chat (with config prefix).
// For console callers (slot < 0), prints to server console only.
void CS2A_ReplyToCommand(int slot, const char *fmt, ...);

// Translated variants.
void CS2A_PrintToClientT(int slot, const char *phrase, ...);
void CS2A_PrintToChatT(int slot, const char *phrase, ...);
void CS2A_ChatToAllT(const char *phrase, ...);
void CS2A_ChatToAdminsT(const char *phrase, ...);
void CS2A_ReplyToCommandT(int slot, const char *phrase, ...);

// CS2A_ChatToAllT with arguments in each recipient's language. `send` runs per human, then for -1, the server console.
void CS2A_ChatToAllEach(const std::function<void(int slot)> &send);

#endif //_INCLUDE_CS2A_PRINT_UTILS_H_
