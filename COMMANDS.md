# Commands

## Chat Commands (in-game)

| Command         | Usage                                      | Default flag    | Description                                                                                   |
| --------------- | ------------------------------------------ | --------------- | --------------------------------------------------------------------------------------------- |
| `!ban`          | `!ban <target> time=<time> [reason=]`      | `d` (Ban)       | Ban a connected player. Time in minutes (supports suffixes: h/d/w/mo), 0 = permanent.         |
| `!unban`        | `!unban <steamid\|ip>`                     | `e` (Unban)     | Unban a player by SteamID, or an IP ban. Off when `Unban` is 0.                               |
| `!addban`       | `!addban <steamid> time=<time> [reason=]`  | `m` (RCON)      | Ban a SteamID, online or not. Off when `Addban` is 0.                                         |
| `!banip`        | `!banip <ip> time=<time> [reason=]`        | `d` (Ban)       | Ban an IP address. Time in minutes (supports suffixes: h/d/w/mo), 0 = permanent.              |
| `!kick`         | `!kick <target> [reason=]`                 | `c` (Kick)      | Kick a connected player from the server.                                                      |
| `!slay`         | `!slay <target>`                           | `f` (Slay)      | Slay a player. Supports multi-target selectors (@all, @t, @ct, etc.).                         |
| `!mute`         | `!mute <target> [time=] [reason=]`         | `j` (Chat)      | Mute a player (block voice). Time in minutes (supports suffixes: h/d/w/mo), 0 = permanent.    |
| `!unmute`       | `!unmute <target>`                         | `j` (Chat)      | Unmute a player.                                                                              |
| `!gag`          | `!gag <target> [time=] [reason=]`          | `j` (Chat)      | Gag a player (block text chat). Time in minutes (supports suffixes: h/d/w/mo), 0 = permanent. |
| `!ungag`        | `!ungag <target>`                          | `j` (Chat)      | Ungag a player.                                                                               |
| `!silence`      | `!silence <target> [time=] [reason=]`      | `j` (Chat)      | Silence a player (mute + gag). Time in minutes (supports suffixes: h/d/w/mo), 0 = permanent.  |
| `!unsilence`    | `!unsilence <target>`                      | `j` (Chat)      | Unsilence a player (unmute + ungag).                                                          |
| `!comms`        | `!comms [target]`                          | open            | Show your comm restrictions, or another player's with `!listcomms` access.                    |
| `!listbans`     | `!listbans <target\|steamid\|ip>`          | `d` (Ban)       | Last 10 bans for a player, SteamID or IP. An online player's IP bans are included.            |
| `!listcomms`    | `!listcomms <target\|steamid>`             | `j` (Chat)      | Last 10 comm blocks for a player, online or by SteamID.                                       |
| `!admin`        | `!admin`                                   | `b` (Generic)   | SourceMod-style admin menu with every admin tool you can use. Needs mm-cs2menus.              |
| `!who`          | `!who [target]`                            | `b` (Generic)   | List online admins with their flags, group and immunity, or show one player's.                |
| `!reloadadmins` | `!reloadadmins`                            | `d` (Ban)       | Rebuild the admin cache from the flat files and database.                                     |
| `!execcfg`      | `!execcfg [file]`                          | `i` (Config)    | Execute a config under `cfg/`, or pick one listed in `cfg/cs2admin/adminmenu_cfgs.txt`.       |
| `!listdc`       | `!listdc`                                  | `d` (Ban)       | Show recently disconnected players (name, SteamID, IP, time ago).                             |
| `!give`         | `!give <target> weapon=<weapon>`           | `n` (Cheats)    | Give a weapon to player(s), `weapon_`/`item_` optional. Supports multi-target.                |
| `!strip`        | `!strip <target>`                          | `n` (Cheats)    | Strip all weapons from player(s). Supports multi-target selectors.                            |
| `!rcon`         | `!rcon <command>`                          | `m` (RCON)      | Execute a server console command. Never shown in chat.                                        |
| `!map`          | `!map <mapname\|workshopid\|url>`          | `g` (Changemap) | Change the current map. Supports partial name match from maplist, workshop IDs or links.      |
| `!maps`         | `!maps [page]`                             | `g` (Changemap) | List available maps from the maplist (paginated).                                             |
| `!pm`           | `!pm <target> message=<text>`              | `j` (Chat)      | Private message a player. Echoes to all online admins, never shown in chat.                   |
| `!entfire`      | `!entfire <entity> input=<input> [value=]` | `n` (Cheats)    | Fire an input on a map entity via `ent_fire`. Needs `sv_cheats 1`.                            |
| `!report`       | `!report <target> reason=<text>`           | open            | Report a player to online admins. Subject to cooldown.                                        |
| `!adminpass`    | `!adminpass [password]`                    | open            | Unlock admin rights behind a `password`. No argument: asks for it in chat. Never shown.       |
| `!adminhelp`    | `!adminhelp [page]`                        | open            | List the commands you can use (paginated).                                                    |
| `!find`         | `!find <text>`                             | open            | Search the commands you can use by name.                                                      |
| `!tag`          | `!tag [name\|none]`                        | open            | Pick which of your matched tags is displayed, or open a picker.                               |

Every chat command is also a console command as `mm_<name>`.

`!maps` is left to mm-cs2rockthevote while that is loaded.

Arguments are `key=value` pairs in any order.
The one argument shown without `key=` goes first and needs no key,
so `!ban jvn time=1d reason=wall hack` is `!ban player=jvn time=1d reason=wall hack`.
A value runs until the next `key=`, and `key="value"` or `"key=value"` quote one that holds a `key=` of its own. `!rcon` and `!adminpass` take the rest of the line as typed.

Permission check order. Root (`z`) always passes.

1. Group overrides (`admin_groups.cfg`, `sb_srvgroups_overrides`). The first of the admin's groups with a match decides, flat-file groups before the database group.
2. Global overrides (`admin_overrides.cfg`, `sb_overrides`).
3. The default flag above.

An override that lists several flags needs all of them, as in SourceMod.

Override names are case-insensitive and work with or without the `mm_`/`sm_` prefix. Command groups take an `@` prefix and follow SourceMod's plugin names, so SourceMod group overrides carry over.

| Group             | Commands                                                                       |
| ----------------- | ------------------------------------------------------------------------------ |
| `@basebans`       | `ban`, `unban`, `addban`, `banip`, `listbans`                                  |
| `@basecomm`       | `mute`, `unmute`, `gag`, `ungag`, `silence`, `unsilence`, `comms`, `listcomms` |
| `@basecommands`   | `kick`, `who`, `listdc`, `rcon`, `map`, `maps`, `reloadadmins`, `execcfg`      |
| `@adminmenu`      | `admin`                                                                        |
| `@playercommands` | `slay`                                                                         |
| `@basechat`       | `pm`                                                                           |
| `@funcommands`    | `give`, `strip`                                                                |
| `@cs2admin`       | `entfire`, `report`, `tag`, `adminhelp`, `find`, `adminpass`                   |

Commands that act on a player need strictly higher immunity than the target, unless its immunity is 0. Root, console and self-targeting bypass it. `HasHigherImmunity` in the API answers by the same rule.

A permanent ban (time 0) also needs access to `!unban`, as in SourceMod and SourceBans++.

Comm blocks follow the `Comms` section, SourceComms' `CommsConfig`. `DefaultMinutes` fills a missing time, `MaxMinutes` caps it, and lifting a block needs at least the immunity of whoever placed it. The `n` flag bypasses both limits. A block the player already has is not replaced, lift it first to change it.
For an admin who is only in the flat files, that immunity is known on the server they used, until it restarts. After that any admin can lift the block.

## Console / RCON Commands

| Command            | Usage                                   | Description                                                                                                                                              |
| ------------------ | --------------------------------------- | -------------------------------------------------------------------------------------------------------------------------------------------------------- |
| `mm_admin_reload`  | `mm_admin_reload`                       | Reload config, translations, tags, map lists and admins, and re-check connected players. Reloading mm-cs2rockthevote's maps can cancel its running vote. |
| `mm_rehash`        | `mm_rehash`                             | Same as `mm_reloadadmins`, under SourceMod's name.                                                                                                       |
| `sm_rehash`        | `sm_rehash`                             | (Web panel RCON) Same as `mm_rehash`, sent after an admin edit.                                                                                          |
| `mm_admin_version` | `mm_admin_version`                      | Display the loaded CS2Admin version.                                                                                                                     |
| `sc_fw_block`      | `sc_fw_block <type> <length> <steamid>` | (Web panel RCON) Mute (1), gag (2) or silence (3). Length in seconds.                                                                                    |
| `sc_fw_unmute`     | `sc_fw_unmute <steamid>`                | (Web panel RCON) Unmute a connected player.                                                                                                              |
| `sc_fw_ungag`      | `sc_fw_ungag <steamid>`                 | (Web panel RCON) Ungag a connected player.                                                                                                               |

## Target Selectors

Commands that accept a `<target>` support the following selectors:

| Selector      | Description                                                           |
| ------------- | --------------------------------------------------------------------- |
| `@me`         | Yourself                                                              |
| `STEAM_0:X:Y` | Target by SteamID (Steam2, Steam3, SteamID64, or `$` and a SteamID64) |
| `&name`       | Target by exact name                                                  |
| `#slot`       | Target by player slot number, `#` is optional                         |
| `name`        | Partial name match                                                    |

`!slay`, `!give` and `!strip` also take groups. Only `@bot` includes bots:

| Selector           | Description            |
| ------------------ | ---------------------- |
| `@all` or `@human` | All players            |
| `@t`               | All Terrorists         |
| `@ct`              | All Counter-Terrorists |
| `@spec`            | All Spectators         |
| `@dead`            | All dead players       |
| `@alive`           | All alive players      |
| `@random`          | A random player        |
| `@bot`             | All bots               |

## Duration Suffixes

Time values for ban/mute/gag commands support optional suffixes:

| Suffix   | Meaning           | Example            |
| -------- | ----------------- | ------------------ |
| _(none)_ | Minutes (default) | `60` = 60 minutes  |
| `m`      | Minutes           | `30m` = 30 minutes |
| `h`      | Hours             | `2h` = 2 hours     |
| `d`      | Days              | `7d` = 7 days      |
| `w`      | Weeks             | `2w` = 2 weeks     |
| `mo`     | Months (30 days)  | `1mo` = 30 days    |

`time=session` (mute, gag and silence only) ends the block when the player leaves.

Values too large to store are rejected, and only a bare `0` is permanent (`0h` is refused).
