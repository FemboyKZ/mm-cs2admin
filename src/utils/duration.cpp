#include "duration.h"
#include "src/lang/translations.h"

#include <cctype>
#include <climits>
#include <cstdlib>

int CS2A_ParseDuration(const char *input)
{
	if (!input || !*input)
	{
		return -1;
	}

	std::string str(input);

	if (str[0] == '-')
	{
		return -1;
	}

	std::string digits;
	char suffix = 0;
	for (size_t i = 0; i < str.size(); i++)
	{
		if (std::isdigit(static_cast<unsigned char>(str[i])))
		{
			digits += str[i];
		}
		else if (i == str.size() - 1)
		{
			suffix = static_cast<char>(std::tolower(static_cast<unsigned char>(str[i])));
		}
		else
		{
			return -1; // invalid character in middle
		}
	}

	if (digits.empty())
	{
		return -1;
	}

	// Rejected, not read as permanent, so a typo can't become a permanent ban.
	if (digits.size() > 9)
	{
		return -1;
	}

	int value = std::atoi(digits.c_str());

	// Lengths are stored in seconds, so minutes must fit INT_MAX / 60.
	auto scaled = [](int count, double minutesPerUnit) -> int
	{
		double mins = (double)count * minutesPerUnit;
		return mins > INT_MAX / 60 ? -1 : (int)mins;
	};

	// Checked before a 0 can mean permanent, so "0x" is refused like "5x".
	switch (suffix)
	{
		case 'h': // hours
			return scaled(value, 60.0);
		case 'd': // days
			return scaled(value, 60.0 * 24.0);
		case 'w': // weeks
			return scaled(value, 60.0 * 24.0 * 7.0);
		case 'm': // months (30 days)
			return scaled(value, 60.0 * 24.0 * 30.0);
		case 0: // no suffix = minutes
			return scaled(value, 1.0);
		default:
			return -1;
	}
}

std::string CS2A_FormatDuration(int slot, int minutes)
{
	if (minutes == 0)
	{
		return CS2A_Translate(slot, "permanent");
	}

	if (minutes < 60)
	{
		return CS2A_Format(slot, minutes != 1 ? "%d minutes" : "%d minute", minutes);
	}

	int hours = minutes / 60;
	if (hours < 24)
	{
		return CS2A_Format(slot, hours != 1 ? "%d hours" : "%d hour", hours);
	}

	int days = hours / 24;
	if (days < 7)
	{
		return CS2A_Format(slot, days != 1 ? "%d days" : "%d day", days);
	}

	int weeks = days / 7;
	// By days, not weeks: 28 and 29 days are 4 weeks but still 0 whole months.
	if (days < 30)
	{
		return CS2A_Format(slot, weeks != 1 ? "%d weeks" : "%d week", weeks);
	}

	int months = days / 30;
	return CS2A_Format(slot, months != 1 ? "%d months" : "%d month", months);
}

// "42s ago", "12m ago" or "3h ago".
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
	return CS2A_Format(slot, "%dh ago", secs / 3600);
}
