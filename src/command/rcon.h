#ifndef _INCLUDE_CS2A_RCON_H_
#define _INCLUDE_CS2A_RCON_H_

#include <string>

// False after replying when the cheat check refused it.
// `logged` has a secret cut to its first word, `output` is empty when it may not be posted.
bool CS2A_RunRcon(int slot, const std::string &cmd, std::string &logged, std::string &output);

#endif // _INCLUDE_CS2A_RCON_H_
