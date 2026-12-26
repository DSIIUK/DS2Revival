# DS2 Revival {tag} · Faster by default, loot beams, damage per second and a full-height loading screen

This is a test build, and this page lists what changed since [v1.6.2]({repo_url}/releases/tag/v1.6.2). To go back, turn off **Skip the graphics device lock** (see below), then extract v1.6.2 over it. Please report problems, and mention whether **Skip the graphics device lock** was on.

**Install or update** by extracting the contents of [DS2Revival.zip]({repo_url}/releases/download/{tag}/DS2Revival.zip) beside `DungeonSiege2.exe` in your Steam game folder. Allow replacement of the previous Revival files. Your `DS2Revival.ini` stays in place. Broken World is optional and requires your own copy.

**The optional HD artwork is the same as in v1.6.2.** If you already have it, there is nothing to download again. Otherwise extract [DS2Revival-HD.zip]({repo_url}/releases/download/{tag}/DS2Revival-HD.zip) into the same folder. Its pictures are made new to match the originals, not upscaled. The v1.6.2 page explains [what HD means here]({repo_url}/releases/tag/v1.6.2).

On Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Please test this first

**Skip the graphics device lock is now on by default.** The game takes a lock around every graphics call, and this removes it. It gives more frames per second when the processor is the limit. On an RTX 4070 at 4K, with anti-aliasing and contact shadows off, we measured 13% more in Dungeon Siege II and 33% more in Broken World. With the default image settings the graphics card is the limit there, and the gain was 1 to 3%. On a PC with an RX 7900 XTX it was about a quarter.

Both games ran for up to 23 minutes at a time with it, without a crash or a wrong texture, on one AMD and one NVIDIA card in Windows. A player with it and one without can play together. We have not tested these, so reports are most useful from:

- Linux and Steam Deck
- the Steam or Discord overlay
- Intel graphics
- long games over the internet

If textures look wrong or the game freezes, turn it off under **Options → Revival → Performance** and restart.

## New options, off by default

All of these are under **Options → Revival** and work without a restart, in both games.

- **Light beams on valuable items** (Interface). A column of light stands on items on the ground: gold for unique, green for set and pale yellow for rare. Choose **Unique and set** or **Rare, set, unique**.
- **Damage per second on weapons** (Interface). Adds a line to weapon tooltips: the damage divided by the weapon's attack time. Use it to compare weapons of the same kind.
- **Loading screen size** (Interface). Enlarges the loading picture to the full height of your screen, with black or a dark blur beside it.
- **Sword mouse pointer** (Interface). A pointer in the style of Dungeon Siege 1.
- **Pause during conversations** (Game fixes). In single player, the game waits while the reply choices are open. Multiplayer is never paused.
- **Keep running in background** (Window). The game continues when you switch to another window, instead of stopping.
- **Community Server button** (Multiplayer). The button that says GameSpy says Community Server. It always led to the revived server.

## Fixed

- **Health and mana bars at your characters.** With an interface size above 1.0, the bars you switch on with U were drawn to the lower right of the characters. The names of party members and followers were off in the same way. They are in the right place now, in both games. Thanks to Klim for the report.

## Improved

- **Type a number in the settings.** Every number setting has a box beside its slider, and the sliders have finer steps.
- **An item on the cursor stays in your hand** when you change the inventory page. You can carry items from one page to another.
- **Better crash reports.** When the game stops with an error, the DS2 Revival log now says what went wrong and where. We saw one crash in the Broken World multiplayer lobby and could not make it happen again. If it happens to you, please send us `scripts\logs\DS2Revival.log` from the game folder.

## If Windows blocks the plugins

If the Revival tab is missing, check that `version.dll` is beside the game executable. Windows may block unsigned plugins. See the [troubleshooting guide](https://dsii.uk/faq#antivirus).

[Previous releases]({repo_url}/releases) · [Help](https://dsii.uk/faq) · contact@dsii.uk
