DS2 Revival {tag} for Dungeon Siege II (Steam v2.3) and Broken World.

**Install or update:** drag the contents of `DS2Revival.zip` into the folder with `DungeonSiege2.exe` and allow it to replace files. No installer, no Python. Your settings are kept: they live in `DS2Revival.ini` next to `DungeonSiege2.exe`, which the plugins create on the first start. The zip does not contain it, so an update never overwrites it. New settings are added to it with their comments, and the explanatory comments of an older file are brought up to date once (your values and your own comments stay).

- Don't own Broken World? Delete the `Broken World` folder from the zip.
- Broken World owners: put the expansion in the `Broken World` folder as before; `Broken World\version.ini` makes the loader there use the main `scripts` folder's plugins (the old `Broken World\scripts\DS2Revival.asi` is no longer needed and is renamed to `.asi.old` at the first start of the game).
- Linux / Steam Deck: set the Steam launch option `WINEDLLOVERRIDES="version=n,b" %command%`.
- Windows 11 with Smart App Control on may refuse the new plugin files at first: see "If Windows blocks the plugins" below.

**{tag} is a test build, not a release.** Changes since the previous test build, v1.6.0-beta4, below. Please try it and report what is wrong, missing or unclear.
- **Broken World: the Undead Azunite Archer Hero is now level 30 on Mercenary, like the Soldier and Mage Heroes beside it.** GPG's Broken World data set it to level 45 (and 72 on Veteran, 98 on Elite, where the other two have 61 and 87), a typing slip. Broken World's own map never uses this monster, so it only showed in the Dungeon Siege II campaign played on the Broken World game, as a mini-boss of the Act 1 riddle dungeon and the Act 2 Azunai tombs. The plugin corrects the three numbers in memory when the game loads its data; no game file is changed, and the Steam game's own data was already right. `[Fixes] FixAzuniteArcherHero=0` turns it off. Players with and without it can still join each other. Thanks to Klim.

Still in this build from the earlier test builds: the keyboard given back by the hidden frame rate box, Frame rate limit as a button with Custom, and a fixed Resolution kept at OK in the world ({repo_url}/releases/tag/v1.6.0-beta4); settings that apply when you press OK, the frame limit and tooltip help, and the one-sentence-per-line `DS2Revival.ini` comments ({repo_url}/releases/tag/v1.6.0-beta3); the settings page itself, the preview "Revival" button in the main menu and hero inventory pages off by default ({repo_url}/releases/tag/v1.6.0-beta2); and `[Camera] ViewDistance` ({repo_url}/releases/tag/v1.6.0-beta1).

## If Windows blocks the plugins
The plugins are not code-signed. On Windows 11 with **Smart App Control** on, a newly released unsigned file can be refused until Windows has seen it often enough to trust it. The game then starts without the plugins: no Multiplayer button, no `scripts\logs\DS2Revival.log`. The FAQ explains what to check and what the options are.

Earlier versions: every release has its own notes, {repo_url}/releases.

Roadmap: https://dsii.uk/roadmap. Questions or problems: contact@dsii.uk.
