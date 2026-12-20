#ifndef _INCLUDE_CS2A_DURATION_H_
#define _INCLUDE_CS2A_DURATION_H_

#include <string>

// Parse a duration string with optional suffix: "30" or "30m" (minutes), "2h", "1d", "1w", "1mo" (months).
// Returns duration in minutes. Returns -1 on invalid input. 0 = permanent.
int CS2A_ParseDuration(const char *input);

// e.g., 90 -> "90 minutes", 1440 -> "1 day", 0 -> "permanent"
std::string CS2A_FormatDuration(int slot, int minutes);

// In its largest whole unit, at least a minute.
std::string CS2A_FormatRemaining(int slot, double seconds);

std::string CS2A_FormatAgo(int slot, double seconds);

std::string CS2A_FormatDate(long long unixTime);
std::string CS2A_FormatLength(int slot, int seconds);

#endif // _INCLUDE_CS2A_DURATION_H_
