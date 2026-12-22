#include "command_util.h"

#include "utils/chat_command.h"
#include "utils/str.h"
#include "src/admin/admin_manager.h"
#include "src/chat/chat_prompt.h"
#include "src/compat/foreign_plugins.h"
#include "src/config/config.h"
#include "src/lang/translations.h"
#include "src/menu/menu_bridge.h"
#include "src/player/player_manager.h"
#include "src/tags/tag_manager.h"
#include "src/utils/print_utils.h"

using namespace cmdutil;

static void SubmitAdminPassword(int slot, const std::string &password)
{
	PlayerInfo *player = g_CS2APlayerManager.Get(slot);
	if (!player)
	{
		return;
	}

	// Rights are only assigned after that, and the try would count as a wrong one.
	if (!player->authenticated)
	{
		CS2A_ReplyToCommandT(slot, "Steam has not confirmed your account yet. Try again in a moment.\n");
		return;
	}

	switch (g_CS2AAdminManager.SubmitPassword(slot, password))
	{
		case CS2AAdminManager::PasswordResult::LockedOut:
			CS2A_ReplyToCommandT(slot, "Too many wrong passwords. Try again later.\n");
			return;
		case CS2AAdminManager::PasswordResult::Wrong:
			CS2A_ReplyToCommandT(slot, "No admin rights were unlocked.\n");
			return;
		case CS2AAdminManager::PasswordResult::Unlocked:
			break;
	}

	CS2A_ReplyToCommandT(slot, "Admin rights unlocked.\n");
}

void RegisterSelfCommands(CS2ACommandSystem &commands)
{
	// !tag [id] - Pick which of your tags is displayed, or open a picker
	commands.RegisterCommand("tag", "cs2admin", CS2ADMIN_FLAG_NONE, {{{"tag"}}, "tag"}, "Usage: !tag [name|none]\n",
							 [](int slot, const mmu::Args &args)
							 {
								 if (slot < 0)
								 {
									 CS2A_ReplyToCommandT(slot, "This command cannot be used from the server console.\n");
									 return;
								 }

								 // Nothing to pick when neither surface can show a tag.
								 // Config asking for them isn't enough, another plugin may own both.
								 if (!CS2A_ChatTagsActive() && !CS2A_BoardTagsActive())
								 {
									 const char *chatOwner = g_CS2AForeignPlugins.ChatOwner();
									 const char *boardOwner = g_CS2AForeignPlugins.ClanTagOwner();
									 const char *blocker = chatOwner ? chatOwner : boardOwner;

									 if (blocker && (g_CS2AConfig.tags.chatTags || g_CS2AConfig.tags.leaderboardTags))
									 {
										 CS2A_ReplyToCommandT(slot, "Tags are unavailable while %s is loaded.\n", blocker);
									 }
									 else
									 {
										 CS2A_ReplyToCommandT(slot, "Tags are disabled on this server.\n");
									 }
									 return;
								 }

								 std::vector<const TagDef *> eligible = g_CS2ATagManager.EligibleFor(slot);
								 if (eligible.empty())
								 {
									 CS2A_ReplyToCommandT(slot, "You do not have any tags.\n");
									 return;
								 }

								 // Text form: !tag <id>, or !tag none to show nothing.
								 if (const std::string *tag = args.Get("tag"))
								 {
									 const std::string &want = *tag;
									 if (!g_CS2ATagManager.FindTag(want.c_str()) && (str::ToLower(want) == "none" || str::ToLower(want) == "off"))
									 {
										 g_CS2ATagManager.SelectTag(slot, "");
										 CS2A_ReplyToCommandT(slot, "Your tag is now hidden.\n");
										 return;
									 }

									 if (!g_CS2ATagManager.SelectTag(slot, want.c_str()))
									 {
										 CS2A_ReplyToCommandT(slot, "You do not have a tag called \"%s\".\n", want.c_str());
										 return;
									 }
									 CS2A_ReplyToCommandT(slot, "Your tag is now \"%s\".\n", want.c_str());
									 return;
								 }

								 if (!g_AdminMenus.Available())
								 {
									 CS2A_ReplyToCommandT(slot, "Your tags:\n");
									 for (const TagDef *tag : eligible)
									 {
										 CS2A_ReplyToCommandT(slot, "  %s\n", tag->id.c_str());
									 }
									 CS2A_ReplyToCommandT(slot, "Use %stag <name>, or %stag none to hide it.\n", CommandPrefix().c_str(),
														  CommandPrefix().c_str());
									 return;
								 }

								 const TagDef *shown = g_CS2ATagManager.Resolve(slot);
								 std::vector<AdminMenuItem> items;
								 for (const TagDef *tag : eligible)
								 {
									 AdminMenuItem item;
									 item.text = tag->id;
									 item.info = tag->id;
									 item.subtext = tag == shown ? CS2A_Translate(slot, "current") : "";
									 items.push_back(item);
								 }
								 // Empty info is what SelectTag reads as "show nothing".
								 AdminMenuItem none;
								 none.text = CS2A_Translate(slot, "No tag");
								 none.info = "";
								 none.subtext = shown ? "" : CS2A_Translate(slot, "current");
								 items.push_back(none);

								 g_AdminMenus.ShowMenu(slot, CS2A_Translate(slot, "Choose your tag").c_str(), items,
													   [](int s, int, const std::string &info)
													   {
														   if (!g_CS2ATagManager.SelectTag(s, info.c_str()))
														   {
															   CS2A_ReplyToCommandT(s, "That tag is no longer available to you.\n");
															   return;
														   }
														   if (info.empty())
														   {
															   CS2A_ReplyToCommandT(s, "Your tag is now hidden.\n");
														   }
														   else
														   {
															   CS2A_ReplyToCommandT(s, "Your tag is now \"%s\".\n", info.c_str());
														   }
													   });
							 });

	// !adminpass <password> - Unlock admin rights held behind a password
	// Raw, a password may hold a =.
	commands.RegisterCommand(
		"adminpass", "cs2admin", CS2ADMIN_FLAG_NONE, {{{"password"}}, "password", true}, "Usage: !adminpass <password>\n",
		[](int slot, const mmu::Args &args)
		{
			if (!g_CS2APlayerManager.Get(slot))
			{
				g_CS2ACommandSystem.ReplyUsage(slot, "adminpass");
				return;
			}

			if (const std::string *password = args.Get("password"))
			{
				SubmitAdminPassword(slot, mmu::StripSayQuotes(password->c_str()));
				return;
			}

			// The prompt is hidden from a relay whose say hook runs before ours, a password typed after the command is not.
			CS2A_ReplyToCommandT(slot, "Type your admin password in chat, or cancel to stop.\n");
			g_CS2APrompts.Prompt(slot, &SubmitAdminPassword, nullptr, true);
		},
		true);
}
