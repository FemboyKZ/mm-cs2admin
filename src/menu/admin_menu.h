#ifndef _INCLUDE_CS2A_ADMIN_MENU_H_
#define _INCLUDE_CS2A_ADMIN_MENU_H_

#include "src/map/map_manager.h"

#include <string>
#include <vector>

namespace menuflow
{
	bool MenuPickerAvailable(int slot);

	void StartPunishFlow(int slot, std::string cmd, std::string verb, bool timed = true, bool push = false);
	void StartOfflineBanFlow(int slot, bool push = false);
	void StartTargetOnlyFlow(int slot, std::string cmd, std::string verb, bool includeBots, bool excludeSelf, int commFilter = 0, bool push = false);
	void StartMapFlow(int slot, bool push = false);
	void ShowMapMatches(int slot, std::vector<MapEntry> matches);
	void StartGiveFlow(int slot, bool push = false);
	void StartExecCfgFlow(int slot, bool push = false);
	void StartAdminMenu(int slot);

	bool IsReasonPreset(const std::string &reason);
} // namespace menuflow

#endif // _INCLUDE_CS2A_ADMIN_MENU_H_
