#include "foreign_plugins.h"

#include "utils/kv_parser.h"
#include "utils/log.h"
#include "utils/str.h"

#include "src/common.h"
#include "src/config/config.h"

#include "interfaces/cs2kz/ics2kz.h"
#include <tier0/convar.h>
#include <tier0/icvar.h>

#include <cstring>
#include <string>

CS2AForeignPlugins g_CS2AForeignPlugins;

namespace
{
	const char *const kCs2kz = "cs2kz-metamod";

	// Older cs2kz builds register no interface to ask, so probe a convar it always creates.
	// This one is unrelated to chat on purpose, it only answers "is cs2kz here".
	const char *const kCs2kzProbeConVar = "kz_profile_rating_badge_enabled";
	const char *const kCs2kzClantagConVar = "kz_profile_clantag_enabled";

	bool Cs2kzLoaded()
	{
		return g_pICvar && g_pICvar->FindConVar(kCs2kzProbeConVar).IsValidRef();
	}

	bool PluginFileHas(PluginId id, const char *name)
	{
		auto *plugins = static_cast<SourceMM::ISmmPluginManager *>(g_SMAPI->MetaFactory(MMIFACE_PLMANAGER, nullptr, nullptr));
		const char *file = nullptr;
		return plugins && plugins->Query(id, &file, nullptr, nullptr) && file && strstr(file, name);
	}

	struct ChatOptionSearch
	{
		bool found = false;
		bool value = false;
	};

	void ChatOptionHandler(const std::string &, const std::string &key, const std::string &value, void *userdata)
	{
		// cs2kz's KeyValues takes any case.
		if (str::ToLower(key) != "overrideplayerchat")
		{
			return;
		}
		ChatOptionSearch *search = static_cast<ChatOptionSearch *>(userdata);
		search->found = true;
		search->value = (str::ToLower(value) == "true" || value == "1");
	}

	// Whether cs2kz is set to render player chat.
	// overridePlayerChat is a KeyValues option in its config, not a convar, so reading the file is the only way to ask.
	// Missing file or missing key both mean on, matching the default cs2kz itself uses.
	bool Cs2kzOverridesChat()
	{
		const std::string path = CS2A_GamePath("cfg/cs2kz-server-config.txt");

		static bool warned = false;
		ChatOptionSearch search;
		if (!kv::LoadFile(path, ChatOptionHandler, &search))
		{
			if (!warned)
			{
				MMU_LOG_WARN("%s is loaded but %s could not be read. Assuming it renders chat.\n", kCs2kz, path.c_str());
			}
			warned = true;
			return true;
		}
		warned = false;
		return search.found ? search.value : true;
	}

	// Whether cs2kz is set to write the scoreboard clan tag.
	bool Cs2kzOverridesClantag()
	{
		if (!g_pICvar)
		{
			return true;
		}
		ConVarRefAbstract ref(kCs2kzClantagConVar);
		if (!ref.IsValidRef())
		{
			return true;
		}
		return ref.GetBool();
	}

	void OnConVarChanged(ConVarRefAbstract *ref, CSplitScreenSlot, const char *, const char *, ConVarUserInfoSet_t *)
	{
		if (ref && strcmp(ref->GetName(), kCs2kzClantagConVar) == 0)
		{
			g_CS2AForeignPlugins.Refresh();
		}
	}
} // namespace

void CS2AForeignPlugins::Init()
{
	g_pICvar->InstallGlobalChangeCallback(OnConVarChanged);
}

void CS2AForeignPlugins::Shutdown()
{
	g_pICvar->RemoveGlobalChangeCallback(OnConVarChanged);
}

void CS2AForeignPlugins::Refresh(PluginId unloading)
{
	const char *previousChat = m_chatOwner;
	const char *previousClanTag = m_clanTagOwner;
	ICS2KZ *previousCs2kz = m_cs2kz;

	m_chatOwner = nullptr;
	m_clanTagOwner = nullptr;

	int ret = META_IFACE_FAILED;
	PluginId id = 0;
	void *iface = g_SMAPI->MetaFactory(CS2KZ_INTERFACE, &ret, &id);
	bool usable = iface && ret == META_IFACE_OK && (unloading == 0 || id != unloading);
	m_cs2kz = usable ? static_cast<ICS2KZ *>(iface) : nullptr;

	// cs2kz's convars are still registered while it unloads.
	const bool cs2kzUnloading = unloading != 0 && (id == unloading || PluginFileHas(unloading, "cs2kz"));
	if (!cs2kzUnloading && Cs2kzLoaded())
	{
		if (Cs2kzOverridesChat())
		{
			m_chatOwner = kCs2kz;
		}
		if (Cs2kzOverridesClantag())
		{
			m_clanTagOwner = kCs2kz;
		}
	}

	const bool chatConflict = m_chatOwner && g_CS2AConfig.tags.chatOwnership;
	if (chatConflict && !m_chatConflict)
	{
		MMU_LOG_WARN("%s renders player chat. Set overridePlayerChat to false in its config to disable it.\n", m_chatOwner);
	}
	else if (!m_chatOwner && previousChat)
	{
		MMU_LOG_INFO("%s no longer renders chat. Chat tags follow the Tags config again.\n", previousChat);
	}
	m_chatConflict = chatConflict;

	const bool clanTagConflict = m_clanTagOwner && g_CS2AConfig.tags.leaderboardTags;
	if (clanTagConflict && !m_clanTagConflict)
	{
		MMU_LOG_WARN("%s writes the scoreboard clan tag for its ranks, so leaderboard tags stay off. Set the "
					 "kz_profile_clantag_enabled convar to 0 to disable it.\n",
					 m_clanTagOwner);
	}
	else if (!m_clanTagOwner && previousClanTag)
	{
		MMU_LOG_INFO("%s no longer writes the clan tag. Leaderboard tags follow the Tags config again.\n", previousClanTag);
	}
	m_clanTagConflict = clanTagConflict;

	// Either put our tags up or hand the scoreboard back, without waiting for players to reconnect.
	// A cs2kz that came back knows nothing of the overrides we gave the old instance, so those need re-pushing too.
	if (m_clanTagListener && (m_clanTagOwner != previousClanTag || m_cs2kz != previousCs2kz))
	{
		m_clanTagListener();
	}
}
