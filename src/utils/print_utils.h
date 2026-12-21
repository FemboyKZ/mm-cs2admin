#ifndef _INCLUDE_CS2A_PRINT_UTILS_H_
#define _INCLUDE_CS2A_PRINT_UTILS_H_

#include <functional>
#include <string>

class ISQLResult;

// Helper: send a console message to a specific player.
void CS2A_PrintToClient(int slot, const char *fmt, ...);

// Helper: log an admin action to the database log table.
void CS2A_LogAction(int adminSlot, const char *message, const char *title = "Admin Command");

// Reply to a command: sends to player's console AND chat (with config prefix).
// For console callers (slot < 0), prints to server console only.
void CS2A_ReplyToCommand(int slot, const char *fmt, ...);

// Translated variants.
void CS2A_PrintToClientT(int slot, const char *phrase, ...);
void CS2A_PrintToChatT(int slot, const char *phrase, ...);
void CS2A_ChatToAllT(const char *phrase, ...);
void CS2A_ChatToAdminsT(const char *phrase, ...);
void CS2A_ReplyToCommandT(int slot, const char *phrase, ...);

// Nothing is printed once the caller's slot changed hands.
void CS2A_ListHistory(int callerSlot, const std::string &query, std::function<void()> header, std::function<void(ISQLResult *row)> row,
					  std::function<void()> none);

// A history row's R column: its RemoveType, E for one that ran out (as SourceBans marks it), else blank.
const char *CS2A_HistoryStatus(const char *removeType, int length, long long ends);

#endif //_INCLUDE_CS2A_PRINT_UTILS_H_
