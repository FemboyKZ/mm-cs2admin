#include "duration.h"
#include "src/lang/translations.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <climits>
#include <cstdlib>
#include <ctime>
#include <iterator>

namespace
{
	struct Unit
	{
		int minutes;
		const char *one;
		const char *many;
	};

	// Largest first. A month is 30 days.
	const Unit kUnits[] = {
		{60 * 24 * 30, "%d month", "%d months"}, {60 * 24 * 7, "%d week", "%d weeks"}, {60 * 24, "%d day", "%d days"}, {60, "%d hour", "%d hours"},
		{1, "%d minute", "%d minutes"},
	};

	std::string FormatCount(int slot, const Unit &unit, int count)
	{
		return CS2A_Format(slot, count != 1 ? unit.many : unit.one, count);
	}
} // namespace

int CS2A_ParseDuration(const char *input)
{
	if (!input || !*input)
	{
		return -1;
	}

	const std::string str(input);
	size_t digitsEnd = 0;
	while (digitsEnd < str.size() && std::isdigit(static_cast<unsigned char>(str[digitsEnd])))
	{
		digitsEnd++;
	}
	// Rejected, not read as permanent, so a typo can't become a permanent ban.
	if (digitsEnd == 0 || digitsEnd > 9)
	{
		return -1;
	}

	std::string suffix = str.substr(digitsEnd);
	for (char &c : suffix)
	{
		c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
	}

	double minutesPerUnit = 0.0;
	if (suffix.empty() || suffix == "m")
	{
		minutesPerUnit = 1.0;
	}
	else if (suffix == "h")
	{
		minutesPerUnit = 60.0;
	}
	else if (suffix == "d")
	{
		minutesPerUnit = 60.0 * 24.0;
	}
	else if (suffix == "w")
	{
		minutesPerUnit = 60.0 * 24.0 * 7.0;
	}
	else if (suffix == "mo")
	{
		minutesPerUnit = 60.0 * 24.0 * 30.0;
	}
	else
	{
		return -1;
	}

	const int value = std::atoi(str.substr(0, digitsEnd).c_str());
	// Only a bare 0 is permanent.
	if (value == 0 && !suffix.empty())
	{
		return -1;
	}

	// Lengths are stored in seconds, so minutes must fit INT_MAX / 60.
	const double minutes = value * minutesPerUnit;
	return minutes > INT_MAX / 60 ? -1 : static_cast<int>(minutes);
}

std::string CS2A_FormatDuration(int slot, int minutes)
{
	if (minutes == 0)
	{
		return CS2A_Translate(slot, "permanent");
	}
	// The largest unit that divides it exactly.
	for (const Unit &unit : kUnits)
	{
		if (minutes % unit.minutes == 0)
		{
			return FormatCount(slot, unit, minutes / unit.minutes);
		}
	}
	return FormatCount(slot, kUnits[std::size(kUnits) - 1], minutes);
}

std::string CS2A_FormatRemaining(int slot, double seconds)
{
	const int minutes = std::max(1, static_cast<int>(std::ceil(seconds / 60.0)));
	for (const Unit &unit : kUnits)
	{
		if (minutes >= unit.minutes)
		{
			return FormatCount(slot, unit, minutes / unit.minutes);
		}
	}
	return FormatCount(slot, kUnits[std::size(kUnits) - 1], minutes);
}

// "42s ago", "12m ago", "3h ago" or "2d ago".
std::string CS2A_FormatAgo(int slot, double seconds)
{
	int secs = seconds > 0.0 ? static_cast<int>(seconds) : 0;
	if (secs < 60)
	{
		return CS2A_Format(slot, "%ds ago", secs);
	}
	if (secs < 3600)
	{
		return CS2A_Format(slot, "%dm ago", secs / 60);
	}
	if (secs < 86400)
	{
		return CS2A_Format(slot, "%dh ago", secs / 3600);
	}
	return CS2A_Format(slot, "%dd ago", secs / 86400);
}

// UTC, since the server's local zone means nothing to an admin elsewhere.
std::string CS2A_FormatDate(long long unixTime)
{
	time_t t = static_cast<time_t>(unixTime);
	const std::tm *tm = std::gmtime(&t);
	char buf[16];
	if (!tm || !std::strftime(buf, sizeof(buf), "%Y-%m-%d", tm))
	{
		return "?";
	}
	return buf;
}

// Rows store the length in seconds.
std::string CS2A_FormatLength(int slot, int seconds)
{
	return seconds == 0 ? CS2A_Translate(slot, "permanent") : CS2A_FormatDuration(slot, seconds / 60 > 0 ? seconds / 60 : 1);
}
