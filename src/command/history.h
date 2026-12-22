#ifndef _INCLUDE_CS2A_HISTORY_H_
#define _INCLUDE_CS2A_HISTORY_H_

#include <string>

// Either may be empty.
void CS2A_ListBans(int callerSlot, const std::string &authid, const std::string &ip);
void CS2A_ListComms(int callerSlot, const std::string &authid);

#endif // _INCLUDE_CS2A_HISTORY_H_
