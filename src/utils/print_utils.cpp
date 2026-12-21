#include "print_utils.h"
#include "utils/log.h"
#include "utils/str.h"
#include "src/common.h"
#include "src/config/config.h"
#include "src/db/database.h"
#include "src/admin/admin_manager.h"
#include "src/lang/translations.h"
#include "src/player/player_manager.h"

#include "game/print.h"
#include "interfaces/sql_mm/sql_mm.h"

#include <cstdarg>
#include <cstdio>
#include <ctime>
#include <string>

static bool SlotIsHuman(int slot)
{
	PlayerInfo *p = g_CS2APlayerManager.Get(slot);
	return p && !p->fakePlayer;
}

static bool SlotIsAdmin(int slot)
{
	// As for !pm copies, a reserved-slot holder is not staff.
	return g_CS2AAdminManager.PlayerHasFlag(slot, ADMFLAG_GENERIC);
}

static mmu::ChatPrinter &Printer()
{
	static mmu::ChatPrinter printer = []
	{
		mmu::ChatPrinter p;
		mmu::ChatPrinter::Setup s;
		s.translations = &g_CS2ATranslations;
		s.chatPrefix = &g_CS2AConfig.general.chatPrefix;
		s.resetColorAfterPrefix = true;
		s.conTag = "ADMIN";
		s.slotIsHuman = &SlotIsHuman;
		p.Configure(s);
		return p;
	}();
	return printer;
}

MMU_PRINT_SLOT_FN(CS2A_PrintToClient, Printer().ClientConsoleV(slot, fmt, args))
MMU_PRINT_SLOT_FN(CS2A_ReplyToCommand, Printer().ReplyV(slot, fmt, args))
MMU_PRINT_SLOT_FN(CS2A_PrintToClientT, Printer().ClientConsoleTV(slot, fmt, args))
MMU_PRINT_SLOT_FN(CS2A_PrintToChatT, Printer().ChatToSlotTV(slot, fmt, args))
MMU_PRINT_GLOBAL_FN(CS2A_ChatToAllT, Printer().ChatToAllTV(fmt, args))
MMU_PRINT_GLOBAL_FN(CS2A_ChatToAdminsT, Printer().ChatToPredTV(&SlotIsAdmin, fmt, args))
MMU_PRINT_SLOT_FN(CS2A_ReplyToCommandT, Printer().ReplyTV(slot, fmt, args))

void CS2A_LogAction(int adminSlot, const char *message, const char *title)
{
	if (!g_CS2ADatabase.IsConnected())
	{
		MMU_LOG_INFO("Log (no DB): %s\n", message ? message : "");
		return;
	}

	long long now = (long long)std::time(nullptr);
	std::string query = str::Format("INSERT INTO %s_log (type, title, message, function, query, aid, host, created) "
									"VALUES ('m', '%s', '%s', 'cs2admin', '', %s, '', %lld)",
									g_CS2AConfig.database.prefix.c_str(), g_CS2ADatabase.Escape(title).c_str(),
									g_CS2ADatabase.Escape(message ? message : "").c_str(), CS2A_AdminAidSql(adminSlot).c_str(), now);

	g_CS2ADatabase.Query(query.c_str(), nullptr);
}

// The caller's slot can change hands while a list query is in flight, and the output would then go to whoever took it.
// The server console (slot -1) always prints.
static bool CallerStillThere(int callerSlot, uint64_t callerSteamid64)
{
	return callerSlot < 0 || g_CS2APlayerManager.GetHeldBy(callerSlot, callerSteamid64);
}

void CS2A_ListHistory(int callerSlot, const std::string &query, std::function<void()> header, std::function<void(ISQLResult *row)> row,
					  std::function<void()> none)
{
	if (!g_CS2ADatabase.IsConnected())
	{
		CS2A_ReplyToCommandT(callerSlot, "Database not connected.\n");
		return;
	}
	PlayerInfo *caller = g_CS2APlayerManager.Get(callerSlot);
	g_CS2ADatabase.Query(query.c_str(),
						 [callerSlot, callerId = caller ? caller->steamid64 : 0, header, row, none](ISQLQuery *result)
						 {
							 if (!CallerStillThere(callerSlot, callerId))
							 {
								 return;
							 }
							 if (!result)
							 {
								 CS2A_ReplyToCommandT(callerSlot, "Query failed.\n");
								 return;
							 }
							 bool any = false;
							 mmu::sql::ForEachRow(result,
												  [&](ISQLResult *rs)
												  {
													  if (!any)
													  {
														  any = true;
														  header();
													  }
													  row(rs);
												  });
							 if (!any)
							 {
								 none();
							 }
						 });
}

const char *CS2A_HistoryStatus(const char *removeType, int length, long long ends)
{
	if (removeType && *removeType)
	{
		return removeType;
	}
	return length != 0 && ends <= static_cast<long long>(std::time(nullptr)) ? "E" : " ";
}
