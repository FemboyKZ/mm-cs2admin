#include "report.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/db/sourcebans.h"
#include "src/forwards/forwards.h"
#include "src/player/player_manager.h"
#include "src/utils/discord_notify.h"
#include "src/utils/print_utils.h"

#include <ctime>
#include <iterator>

CS2AReports g_CS2AReports;

int CS2AReports::CooldownLeft(int slot) const
{
	const PlayerInfo *reporter = g_CS2APlayerManager.Get(slot);
	if (!reporter)
	{
		return 0;
	}
	auto it = m_lastReport.find(reporter->steamid64);
	if (it == m_lastReport.end())
	{
		return 0;
	}
	const double left = g_CS2AConfig.report.cooldown - (Plat_FloatTime() - it->second);
	return left > 0.0 ? static_cast<int>(left) + 1 : 0;
}

void CS2AReports::Submit(int reporterSlot, int targetSlot, const std::string &reason)
{
	PlayerInfo *reporter = g_CS2APlayerManager.Get(reporterSlot);
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!reporter || !target)
	{
		return;
	}

	g_CS2AForwards.FireOnReportPlayer(reporterSlot, targetSlot, reason.c_str());

	const double now = Plat_FloatTime();
	for (auto it = m_lastReport.begin(); it != m_lastReport.end();)
	{
		it = now - it->second >= g_CS2AConfig.report.cooldown ? m_lastReport.erase(it) : std::next(it);
	}
	m_lastReport[reporter->steamid64] = now;

	InsertSubmission(reporterSlot, targetSlot, reason);

	CS2A_ChatToAdminsT("%s reported %s: %s\n", reporter->name.c_str(), target->name.c_str(), reason.c_str());
	g_CS2ADiscord.NotifyReport(reporter->name.c_str(), target->name.c_str(), reason.c_str(), reporter->steamid64, target->steamid64);
	CS2A_LogAction(reporterSlot, str::Format("Reported \"%s\" (%s): %s", target->name.c_str(), target->authid.c_str(), reason.c_str()).c_str(),
				   "Player Report");
}

void CS2AReports::InsertSubmission(int reporterSlot, int targetSlot, const std::string &reason) const
{
	PlayerInfo *reporter = g_CS2APlayerManager.Get(reporterSlot);
	PlayerInfo *target = g_CS2APlayerManager.Get(targetSlot);
	if (!reporter || !target || !g_CS2ADatabase.IsConnected())
	{
		return;
	}

	// SteamId/name are the suspect and subname/ip the submitter, the way the SourceBans panel writes them.
	// ModID is NOT NULL in both schemas, so leaving it out makes strict mode reject the row.
	std::string submitter = reporter->name + " (" + reporter->authid + ")";
	CS2A_TruncateUtf8(submitter, 128);

	// SBPP's server column is a signed tinyint, which strict mode refuses a larger sid for.
	const std::string sid = CS2A_ServerIdSql();
	const std::string server = str::Format("(CASE WHEN (%s) <= 127 THEN (%s) END)", sid.c_str(), sid.c_str());

	const std::string query =
		str::Format("INSERT INTO %s_submissions (submitted, ModID, SteamId, name, email, reason, ip, subname, sip, server) "
					"VALUES (%lld, 0, '%s', '%s', '', '%s', '%s', '%s', '%s', %s)",
					g_CS2AConfig.database.prefix.c_str(), (long long)std::time(nullptr), g_CS2ADatabase.Escape(target->authid.c_str()).c_str(),
					g_CS2ADatabase.Escape(target->name.c_str()).c_str(), g_CS2ADatabase.Escape(reason.c_str()).c_str(),
					g_CS2ADatabase.Escape(reporter->ip.c_str()).c_str(), g_CS2ADatabase.Escape(submitter.c_str()).c_str(),
					g_CS2ADatabase.Escape(target->ip.c_str()).c_str(), server.c_str());
	g_CS2ADatabase.Query(query.c_str(), nullptr);
}
