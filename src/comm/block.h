#ifndef _INCLUDE_CS2A_COMM_BLOCK_H_
#define _INCLUDE_CS2A_COMM_BLOCK_H_

#include <cstdint>
#include <string>

// Comm punishment types for mute/gag DB entries
enum CommPunishType
{
	COMM_MUTE = 1, // Voice mute
	COMM_GAG = 2,  // Chat gag
	COMM_SILENCE = COMM_MUTE | COMM_GAG,
};

struct CommBlock
{
	bool active = false;
	bool session = false; // Session-only (no DB record)
	double expires = 0.0; // Plat_FloatTime when it expires (0 = permanent/session)
	// The database was never given a row for it, so finding none doesn't lift it.
	bool unstored = false;
	std::string reason;
	// Who placed it, for the unblock immunity check. A steamid64 of 0 is the console.
	int issuerImmunity = 0;
	uint64_t issuerSteamid64 = 0;
	long long bid = 0; // The newest row it came from, 0 when not read from the database
};

#endif // _INCLUDE_CS2A_COMM_BLOCK_H_
