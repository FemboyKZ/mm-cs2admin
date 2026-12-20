#ifndef _INCLUDE_CS2A_DISCORD_H_
#define _INCLUDE_CS2A_DISCORD_H_

#include <cstdint>
#include <string>

// Discord webhook notifications, sent through the shared mmu::http worker.
class CS2ADiscord
{
public:
	// Set up the shared HTTP client (user agent + shutdown latch).
	// Call Init() from plugin Load, Shutdown() on plugin unload.
	void Init();
	void Shutdown();

	// Notify of an admin action
	void NotifyAdminAction(const char *adminName, const char *action, const char *targetName, const char *reason = nullptr, int durationMinutes = -1,
						   uint64_t adminSteamid64 = 0, uint64_t targetSteamid64 = 0, const char *output = nullptr);

	// Who a notice is about and who did it.
	// Read before the action runs, since a ban's kick resets the target's PlayerInfo, and the admin's too when they ban themselves.
	struct Subject
	{
		std::string adminName;
		uint64_t adminSteamid64 = 0;
		std::string name;
		uint64_t steamid64 = 0;
	};

	static Subject Capture(int adminSlot, int targetSlot);

	// Sent only once the action went through, so a forward that blocks it doesn't leave a notice for something that never happened.
	// durationMinutes -1 leaves the duration line out.
	void NotifyOnPlayer(const char *action, const Subject &subject, const char *reason = nullptr, int durationMinutes = -1);

	// For a target that is not a live player, like a SteamID, an IP or a map.
	void NotifyOnText(int adminSlot, const char *action, const char *target, const char *reason = nullptr, int durationMinutes = -1,
					  const char *output = nullptr);

	// Notify of a player report
	void NotifyReport(const char *reporterName, const char *targetName, const char *reason, uint64_t reporterSteamid64 = 0,
					  uint64_t targetSteamid64 = 0);

	bool IsEnabled() const;

private:
	void SendEmbedMessage(const char *title, const char *description, int color, const char *footer);
};

extern CS2ADiscord g_CS2ADiscord;

#endif // _INCLUDE_CS2A_DISCORD_H_
