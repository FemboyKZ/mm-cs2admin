#ifndef _INCLUDE_CS2A_REPORT_H_
#define _INCLUDE_CS2A_REPORT_H_

#include <cstdint>
#include <string>
#include <unordered_map>

class CS2AReports
{
public:
	// Seconds before this player may report again, 0 when they may.
	int CooldownLeft(int slot) const;

	// The SourceBans submission is dropped while the database is unreachable.
	void Submit(int reporterSlot, int targetSlot, const std::string &reason);

private:
	void InsertSubmission(int reporterSlot, int targetSlot, const std::string &reason) const;

	// By SteamID64, so a reconnect does not reset it.
	std::unordered_map<uint64_t, double> m_lastReport;
};

extern CS2AReports g_CS2AReports;

#endif // _INCLUDE_CS2A_REPORT_H_
