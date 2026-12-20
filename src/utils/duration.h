#ifndef _INCLUDE_CS2A_DURATION_H_
#define _INCLUDE_CS2A_DURATION_H_

#include <string>

// Parse a duration string with optional suffix: "30" (minutes), "2h", "1d", "1w", "1m" (months).
// Returns duration in minutes. Returns -1 on invalid input. 0 = permanent.
int CS2A_ParseDuration(const char *input);

// Format a duration in minutes to a human-readable string.
// e.g., 90 -> "1 hour", 1500 -> "1 day", 0 -> "permanent"
std::string CS2A_FormatDuration(int slot, int minutes);

std::string CS2A_FormatAgo(int slot, double seconds);

#endif // _INCLUDE_CS2A_DURATION_H_
