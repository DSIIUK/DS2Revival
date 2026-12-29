# DS2 Revival {tag} · More room at the Inn, auto-engage, dragons on the loading screen and six game bugs

This page lists what changed since [v1.6.3]({repo_url}/releases/tag/v1.6.3). To go back, extract v1.6.3 over it; if you have more than 20 places in the Inn, read the warning at **Places in the Inn** first.

**Multiplayer does not need OpenSpy**, whose public servers shut down in December 2026. DS2 Revival runs on its own free server and relay.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork has a new picture: the dragons on the loading screen.** To see them, download it again and extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. The portraits and the menu picture in it are the same as in v1.6.3.

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## New options

All of these are under **Options → Revival** and work without a restart, in both games, in single player and in multiplayer.

- **Places in the Inn** (20 by default). The Inn takes up to 100 party members and pets instead of 20. Turning the number down later loses nobody. Careful with Dungeon Siege II without DS2 Revival: if you open such a party there and save, everyone above 20 is gone. Broken World keeps them all.
- **Attack by itself**, also known as auto-engage (off by default). The character you control attacks enemies nearby when it has nothing to do, as your companions do. Your own orders always come first, and it keeps quiet while you talk to somebody or hold a healing spell. In a multiplayer game only you need it. This is for everybody who misses the "Auto Engage" script mods; it changes no game files, so it works together with other mods.
- **No shooting through walls** (off by default). Your archers and mages do not shoot at an enemy behind a wall. They walk to where the line is clear and attack from there; if there is no such place, they stop. In multiplayer it works for the host's own party only. Thanks to Artyom for the idea.
- **Drink health below** and **Drink mana below** (off by default). The character you control drinks a potion by itself at the percentage you choose, with or without auto-engage.

## Dragons on the loading screen

With the optional HD artwork, a dragon is carved into the wall on each side of the loading picture, in both games. An earlier version had painted dragons there, and they did not match the picture in the middle. These have its colour and its light, and they are part of the same wall. The game's own picture in the middle is unchanged. It is shown at the full height of the screen. At 21:9 you see all of them, at 16:9 the head, a claw and part of the tail.

The dragons are painted with an AI image tool. They are new, not a sharper copy of something in the game. To turn them off, use **Options → Revival → HD features → Loading screen dragons**. Without the HD artwork the loading screen stays as it is.

## Find a setting

**Options → Revival** has a search box. Type a word or two, for example "shadow" or "fps", and you see the matching settings of all categories. Esc or the X brings you back to where you were.

## Game bugs fixed

Each of these is in the original game, and each has a switch under **Options → Revival** if you want the old behaviour.

- **Broken World: buying a pet crashed the game for a player who had joined.** The party panel worked with a place that the new pet did not have yet.
- **The Archmage could become invincible for ever.** If you left the fight and came back more than ten minutes later, his shield crystals were gone, and with them the only way to end his shield. They now stay. Thanks to everyone who reported it.
- **Grasping Vines did not hold enemies that run away.** They ran 3 to 15 metres with "Immobilized" over their heads. Now they stand.
- **Broken World: the Blood Assassin's Rune of Blood did melee damage** where the Ranger's powers do ranged damage, so enemies resisted it with the wrong resistance.
- **Broken World: the Death Burst of weapons did ice damage** instead of death damage, so enemies resisted it with the wrong resistance.
- **Broken World: the memory of regions you have left is given back**, as Dungeon Siege II with DS2 Revival already does. You notice it only in sessions of many hours. The switch is **Free memory in old regions**.
- **Broken World: missing shadows on AMD graphics cards.** Many characters had no shadow at all, or only their shiny armour had one. Now the whole character has a shadow, with cloth, face and weapon. The switch is **Options → Revival → Game fixes → Missing shadows**. Thanks to Artyom for the report.

## Our own bugs fixed

- **Flickering floors, walls and objects with "Second thread for drawing"** (off by default). Now and then something was drawn before all of its data had arrived. Thanks to Artyom for the report. We could reproduce it here and it is gone. If you still see it, please tell us.
- **The wall on the loading screen in the plain window mode.** With **Loading screen size** set to **Full height, wall**, `Mode=off` and the interface size off, the wall was only there for a moment. It stays now.

## Not tested yet

A game over the internet (three players in one game were tested on one PC), and Intel graphics. If you try either, please tell us how it went.

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
