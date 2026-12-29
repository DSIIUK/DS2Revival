# DS2 Revival {tag} · No more flickering, and no shooting through walls

This is a test build, and this page lists what changed since [v1.6.4-beta2]({repo_url}/releases/tag/v1.6.4-beta2). To go back to the last full release, extract [v1.6.3]({repo_url}/releases/tag/v1.6.3) over it. Before you do that in Dungeon Siege II, read the warning at **Places in the Inn** on the [page of beta 1]({repo_url}/releases/tag/v1.6.4-beta1). Please report problems.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork** has no new pictures. If you have it from beta 1 or beta 2, you do not need to download it again. If you want to add it, or if yours is from v1.6.3 and you want the dragons on the loading screen, extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder.

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Fixed: flickering floors, walls and objects

With **Second thread for drawing** switched on (it is off by default), floors, walls and decorations could flicker every few seconds. This was our mistake: now and then something was drawn before all of its data had arrived. Thanks to Artyom for the report and for finding the setting.

We could reproduce it in Broken World with the PC under heavy load, and with the fix it is gone there. We have not tried it on Intel graphics. If you switched the setting off because of this, please try it again and tell us if you still see it.

## New option: no shooting through walls

**Options → Revival → Combat → No shooting through walls**, off by default. In the game, your archers and mages stand and shoot at an enemy behind a wall. With this option they walk to where the line is clear and attack from there. If there is no such place, they stop. Your own orders still come first, and a companion that is told to hold its ground does not walk.

It works without a restart, in both games. In multiplayer it counts for the host's own party only. Thanks to Artyom for the idea.

## Broken World

- **The Death Burst of weapons did ice damage** instead of death damage, so enemies resisted it with the wrong resistance. This is a bug of the original game. The switch is **Options → Revival → Game fixes → Death Burst does death damage**.
- **The memory of regions you have left is given back**, as Dungeon Siege II with DS2 Revival already does. You notice it only in sessions of many hours. The switch is **Free memory in old regions**.

Still in this build from the earlier test builds: the missing shadows on AMD graphics cards ([v1.6.4-beta2]({repo_url}/releases/tag/v1.6.4-beta2)), more places in the Inn, auto-engage, dragons on the loading screen, a search box for the settings and four game bugs ([v1.6.4-beta1]({repo_url}/releases/tag/v1.6.4-beta1)).

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
