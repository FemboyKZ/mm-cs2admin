#include "print_utils.h"
#include "src/common.h"
#include "src/config/config.h"
#include "src/admin/admin_manager.h"
#include "src/lang/translations.h"
#include "src/player/player_manager.h"

#include "game/print.h"

#include <cstdarg>
#include <string>

static bool SlotIsHuman(int slot)
{
	PlayerInfo *p = g_CS2APlayerManager.Get(slot);
	return p && !p->fakePlayer;
}

static bool SlotIsAdmin(int slot)
{
	// As for !pm copies, a reserved-slot holder is not staff.
	return g_CS2AAdminManager.PlayerHasFlag(slot, CS2ADMIN_FLAG_GENERIC);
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

void CS2A_ChatToAllEach(const std::function<void(int slot)> &send)
{
	CGlobalVars *globals = mmu::GetGameGlobals();
	for (int i = 0; globals && i < globals->maxClients; i++)
	{
		if (SlotIsHuman(i))
		{
			send(i);
		}
	}
	send(-1);
}
