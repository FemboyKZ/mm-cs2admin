#include "config.h"
#include "utils/str.h"
#include "utils/log.h"
#include "utils/chat_colors.h"
#include "utils/kv_parser.h"
#include "src/common.h"
#include <algorithm>
#include <cctype>

CS2AConfig g_CS2AConfig;

// {name} is the old form.
static std::string ColorTag(const std::string &value)
{
	return (value.empty() || value[0] == '{') ? value : "{" + value + "}";
}

// Split a comma-separated config list, trimming whitespace around each entry.
static std::vector<std::string> SplitCsv(const std::string &raw)
{
	std::vector<std::string> out;
	size_t pos = 0;
	while (pos <= raw.size())
	{
		const size_t comma = raw.find(',', pos);
		const std::string tok = str::Trim(raw.substr(pos, comma == std::string::npos ? std::string::npos : comma - pos));
		if (!tok.empty())
		{
			out.push_back(tok);
		}
		if (comma == std::string::npos)
		{
			break;
		}
		pos = comma + 1;
	}
	return out;
}

static void ApplyFloatValue(const std::string &key, const std::string &value, float &out)
{
	double number = 0.0;
	if (mmu::ParseNumber(str::Trim(value), number))
	{
		out = static_cast<float>(number);
	}
	else
	{
		MMU_LOG_WARN("%s: '%s' isn't a number.\n", key.c_str(), value.c_str());
	}
}

static void ConfigHandler(const std::string &section, const std::string &key, const std::string &value, void *userdata)
{
	using namespace mmu::config;
	CS2AConfig *cfg = static_cast<CS2AConfig *>(userdata);
	std::string sec = str::ToLower(section);
	std::string k = str::ToLower(key);
	bool known = true;

	// Old section names.
	if (sec == "config")
	{
		sec = "general";
	}
	else if (sec.size() > 6 && sec.compare(sec.size() - 6, 6, "config") == 0)
	{
		sec.resize(sec.size() - 6);
	}

	if (sec == "general")
	{
		if (k == "website")
		{
			// Older example configs shipped this placeholder, which banned players must not be sent to.
			cfg->general.website = (value == "http://www.yourwebsite.net/sourcebans") ? "" : value;
		}
		else if (k == "chatprefix")
		{
			cfg->general.chatPrefix = mmu::ResolveColorTags(value);
		}
		else if (mmu::config::ApplyGeneralKey(cfg->general, k, value) || mmu::config::ApplyLogKey(cfg->log, k, value))
		{
			// consumed
		}
		// Old name.
		else if (k == "databaseprefix")
		{
			cfg->database.prefix = value;
		}
		else if (k == "addban")
		{
			ApplyBoolValue(key, value, cfg->general.addban);
		}
		else if (k == "unban")
		{
			ApplyBoolValue(key, value, cfg->general.unban);
		}
		else if (k == "retrytime")
		{
			ApplyFloatValue(key, value, cfg->general.retryTime);
		}
		else if (k == "maxreconnectattempts")
		{
			ApplyIntValue(key, value, cfg->general.maxReconnectAttempts);
		}
		else if (k == "processqueueminutes" || k == "processqueuetime")
		{
			ApplyIntValue(key, value, cfg->general.processQueueMinutes);
		}
		else if (k == "workshopdownloadtimeout")
		{
			ApplyIntValue(key, value, cfg->general.workshopDownloadTimeout);
		}
		else if (k == "autoaddserver")
		{
			ApplyBoolValue(key, value, cfg->general.autoAddServer);
		}
		else if (k == "backupconfigs")
		{
			ApplyBoolValue(key, value, cfg->general.backupConfigs);
		}
		else if (k == "adminsenabled" || k == "enableadmins")
		{
			ApplyBoolValue(key, value, cfg->general.adminsEnabled);
		}
		else if (k == "requiresitelogin")
		{
			ApplyBoolValue(key, value, cfg->general.requireSiteLogin);
		}
		else if (k == "serverid")
		{
			ApplyIntValue(key, value, cfg->general.serverId);
		}
		else
		{
			known = false;
		}
	}
	else if (sec == "database")
	{
		// Raw, so a bad one fails the load.
		if (k == "prefix")
		{
			cfg->database.prefix = value;
		}
		else
		{
			known = mmu::config::ApplyDatabaseKey(cfg->database, k, value);
		}
	}
	else if (sec == "comms")
	{
		if (k == "defaultminutes" || k == "defaulttime")
		{
			ApplyIntValue(key, value, cfg->comms.defaultMinutes);
		}
		else if (k == "disableunblockimmunitycheck")
		{
			ApplyBoolValue(key, value, cfg->comms.disableUnblockImmunityCheck);
		}
		else if (k == "consoleimmunity")
		{
			ApplyIntValue(key, value, cfg->comms.consoleImmunity);
		}
		else if (k == "maxminutes" || k == "maxlength")
		{
			ApplyIntValue(key, value, cfg->comms.maxMinutes);
		}
		else
		{
			known = false;
		}
	}
	else if (sec == "checker")
	{
		if (k == "printcheckonconnect")
		{
			ApplyBoolValue(key, value, cfg->checker.printCheckOnConnect);
		}
		else
		{
			known = false;
		}
	}
	else if (sec == "report")
	{
		if (k == "cooldown")
		{
			ApplyFloatValue(key, value, cfg->report.cooldown);
		}
		else if (k == "minlength")
		{
			ApplyIntValue(key, value, cfg->report.minLength);
		}
		else
		{
			known = false;
		}
	}
	else if (sec == "sleuth")
	{
		if (k == "action" || k == "actions")
		{
			ApplyIntValue(key, value, cfg->sleuth.action);
		}
		else if (k == "banminutes" || k == "duration")
		{
			ApplyIntValue(key, value, cfg->sleuth.banMinutes);
		}
		else if (k == "maxbans" || k == "bansallowed")
		{
			ApplyIntValue(key, value, cfg->sleuth.maxBans);
		}
		else if (k == "bantype")
		{
			ApplyIntValue(key, value, cfg->sleuth.banType);
		}
		else if (k == "adminbypass")
		{
			ApplyBoolValue(key, value, cfg->sleuth.adminBypass);
		}
		else if (k == "excludeold")
		{
			ApplyBoolValue(key, value, cfg->sleuth.excludeOld);
		}
		else if (k == "excludetime")
		{
			ApplyIntValue(key, value, cfg->sleuth.excludeTime);
		}
		else
		{
			known = false;
		}
	}
	else if (sec == "discord")
	{
		if (k == "webhookurl")
		{
			cfg->discord.webhookUrl = value;
		}
		else if (k == "footertext")
		{
			cfg->discord.footerText = value;
		}
		else
		{
			known = false;
		}
	}
	else if (sec == "chatflood")
	{
		if (k == "cooldown")
		{
			ApplyFloatValue(key, value, cfg->chatFlood.cooldown);
		}
		else if (k == "maxmessages")
		{
			ApplyIntValue(key, value, cfg->chatFlood.maxMessages);
		}
		else if (k == "gagminutes" || k == "muteminutes" || k == "muteduration")
		{
			ApplyIntValue(key, value, cfg->chatFlood.gagMinutes);
		}
		else
		{
			known = false;
		}
	}
	else if (sec == "tags")
	{
		if (k == "chatownership")
		{
			ApplyBoolValue(key, value, cfg->tags.chatOwnership);
		}
		else if (k == "chattags")
		{
			ApplyBoolValue(key, value, cfg->tags.chatTags);
		}
		else if (k == "leaderboardtags")
		{
			ApplyBoolValue(key, value, cfg->tags.leaderboardTags);
		}
		else if (k == "format")
		{
			cfg->tags.format = value;
		}
		else if (k == "formatdead")
		{
			cfg->tags.formatDead = value;
		}
		else if (k == "formatteam")
		{
			cfg->tags.formatTeam = value;
		}
		else if (k == "formatteamdead")
		{
			cfg->tags.formatTeamDead = value;
		}
		else if (k == "teamcolorct")
		{
			cfg->tags.teamColorCT = ColorTag(value);
		}
		else if (k == "teamcolort")
		{
			cfg->tags.teamColorT = ColorTag(value);
		}
		else if (k == "teamcolorspec")
		{
			cfg->tags.teamColorSpec = ColorTag(value);
		}
		else
		{
			known = false;
		}
	}
	else if (sec == "menu")
	{
		if (k == "durations")
		{
			cfg->menu.durations = SplitCsv(value);
		}
		else if (k == "reasons")
		{
			cfg->menu.reasons = SplitCsv(value);
		}
		else
		{
			known = false;
		}
	}
	else
	{
		known = false;
	}
	if (!known && !mmu::config::WarnRemovedMenuKey(section, key))
	{
		mmu::config::WarnUnknownKey(section, key);
	}
}

bool CS2A_LoadConfig(const char *path, CS2AConfig &config)
{
	// Fresh, so a removed key reverts to its default and a file that fails validation leaves `config` as it was.
	CS2AConfig fresh;
	if (!kv::LoadFile(path, ConfigHandler, &fresh))
	{
		return false;
	}

	// Goes into queries unescaped.
	for (char c : fresh.database.prefix)
	{
		if (!isalnum(static_cast<unsigned char>(c)) && c != '_')
		{
			MMU_LOG_ERROR("Invalid character '%c' in Database > Prefix. Only alphanumeric and underscore allowed.\n", c);
			return false;
		}
	}
	if (fresh.database.prefix.empty())
	{
		MMU_LOG_ERROR("Database > Prefix cannot be empty.\n");
		return false;
	}

	// Anything else would fall through to a permanent ban.
	if (fresh.sleuth.action < 0 || fresh.sleuth.action > 5)
	{
		MMU_LOG_WARN("Sleuth: Action %d is not 0-5, sleuth disabled.\n", fresh.sleuth.action);
		fresh.sleuth.action = 0;
	}

	if (fresh.sleuth.banType != 0 && fresh.sleuth.banType != 1)
	{
		MMU_LOG_WARN("Sleuth: BanType %d is not 0 or 1, using 0.\n", fresh.sleuth.banType);
		fresh.sleuth.banType = 0;
	}
	// 0 is permanent, so a negative length is refused rather than clamped up to it.
	if (fresh.sleuth.action == 2 && fresh.sleuth.banMinutes < 0)
	{
		MMU_LOG_WARN("Sleuth: BanMinutes %d is negative, sleuth disabled.\n", fresh.sleuth.banMinutes);
		fresh.sleuth.action = 0;
	}
	for (int *value : {&fresh.general.maxReconnectAttempts, &fresh.sleuth.maxBans, &fresh.sleuth.excludeTime, &fresh.report.minLength,
					   &fresh.comms.consoleImmunity})
	{
		*value = std::max(*value, 0);
	}
	fresh.report.cooldown = std::max(fresh.report.cooldown, 0.0f);

	fresh.general.retryTime = std::clamp(fresh.general.retryTime, 15.0f, 60.0f);
	// Zero or less would rescan the queue every frame.
	fresh.general.processQueueMinutes = std::max(fresh.general.processQueueMinutes, 1);
	fresh.chatFlood.maxMessages = std::max(fresh.chatFlood.maxMessages, 1);

	// Ensure command prefixes are different
	if (!fresh.general.commandPrefix.empty() && fresh.general.commandPrefix == fresh.general.silentCommandPrefix)
	{
		const char *silent = fresh.general.commandPrefix.find('/') == std::string::npos ? "/" : "!";
		MMU_LOG_WARN("CommandPrefix and SilentCommandPrefix are the same ('%s'), so every command would be silent. Using '%s' for "
					 "SilentCommandPrefix.\n",
					 fresh.general.commandPrefix.c_str(), silent);
		fresh.general.silentCommandPrefix = silent;
	}

	// A tag can only be injected into a line we render ourselves.
	if (fresh.tags.chatTags && !fresh.tags.chatOwnership)
	{
		MMU_LOG_WARN("Tags: ChatTags needs ChatOwnership to render the tag. Enabling ChatOwnership.\n");
		fresh.tags.chatOwnership = true;
	}

	for (std::string *format : {&fresh.tags.format, &fresh.tags.formatDead, &fresh.tags.formatTeam, &fresh.tags.formatTeamDead,
								&fresh.tags.teamColorCT, &fresh.tags.teamColorT, &fresh.tags.teamColorSpec})
	{
		*format = mmu::ResolveColorTags(*format);
	}

	config = fresh;
	mmu::config::ApplyLogBlock(config.log);
	return true;
}
