#ifndef _INCLUDE_CS2A_RCON_H_
#define _INCLUDE_CS2A_RCON_H_

#include <string>

// `logged` has a secret cut to its first word, `output` is empty when it may not be posted.
void CS2A_RunRcon(int slot, const std::string &cmd, std::string &logged, std::string &output);

#endif // _INCLUDE_CS2A_RCON_H_
