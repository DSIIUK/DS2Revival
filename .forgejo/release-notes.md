DS2 Revival {tag} for Dungeon Siege II (Steam v2.3) and Broken World.

**Install or update:** drag the contents of `DS2Revival.zip` into the folder with `DungeonSiege2.exe` and allow it to replace files. No installer, no Python. Your settings are kept: they live in `DS2Revival.ini` next to `DungeonSiege2.exe`, which the plugins create on the first start. The zip does not contain it, so an update never overwrites it. New settings are added to it with their comments, and the explanatory comments of an older file are brought up to date once (your values and your own comments stay).

- Don't own Broken World? Delete the `Broken World` folder from the zip.
- Broken World owners: put the expansion in the `Broken World` folder as before; `Broken World\version.ini` makes the loader there use the main `scripts` folder's plugins (the old `Broken World\scripts\DS2Revival.asi` is no longer needed and is renamed to `.asi.old` at the first start of the game).
- Linux / Steam Deck: set the Steam launch option `WINEDLLOVERRIDES="version=n,b" %command%`.
- Windows 11 with Smart App Control on may refuse the new plugin files at first: see "If Windows blocks the plugins" below.

**{tag} is a test build, not a release.** Changes since the previous test build, v1.6.0-beta5, below. Please try it and report what is wrong, missing or unclear.
- **Bestiary fix: entries that could never be filled now can.** We checked all 463 entries against the game's data. Five could never be filled because of small mistakes in GPG's data: the Colossal Sangor (a boss list off by one), the Vai'kesh Warlock Leader (its kill never reached the Bestiary), the wounded Talon (counted under the wrong name; fixed in the Steam game, not yet when you play through Broken World), and the Frail Shard Wraith and the Morden-Viir Crossbowman Captain (in the Bestiary, but never spawned: the Wraith now appears with the Frail Shard Souls on the Act 1 shore, the Captain with the crossbowmen in the Snowbrook Haven dungeon). Seven entries that asked for 5 kills when fewer than 5 exist now need 1, and the Festering Sand Reaper and the desert-road ambush count toward Sand Reaper. It comes as its own folder, `Mods\BestiaryFix`, made from your own game files at every start; it holds no game data. Players with and without it can still join each other.
- **New Options > Revival > Bestiary category:** one switch for the whole fix and one for each correction; the switches appear when the fix is on. Changes apply at the next game start.
- **Opt-in: "Boss spots offer new bosses"** (off by default). A random boss spot that would give you a boss you already have a kill of gives one of its other bosses you have not killed, also after a save and reload. Each spot still gives one boss at full strength; once you have killed them all, the game's own pick comes back. Turn it on if you want to finish the 119 random-boss entries without rerolling.
- **Punctuation is back in the crisp interface text** (`[Display] HudText`): the Ringbearer TrueType font has no punctuation at all, so dashes, slashes, colons, apostrophes and brackets vanished from headings, labels, buttons and item names at high resolutions ("Monitor -4" showed as "Monitor 4"). Those characters now come from the game's own font. Thanks to Finoderi.
- **The category selector and the page strip on the Revival page have their own help line and tooltip**, so the help no longer seems to skip the top row. Thanks to Finoderi.

Still in this build from the earlier test builds: the Broken World Undead Azunite Archer Hero at level 30 / 61 / 87 ({repo_url}/releases/tag/v1.6.0-beta5); the keyboard given back by the hidden frame rate box, Frame rate limit as a button with Custom, and a fixed Resolution kept at OK in the world ({repo_url}/releases/tag/v1.6.0-beta4); settings that apply when you press OK, the frame limit and tooltip help, and the one-sentence-per-line `DS2Revival.ini` comments ({repo_url}/releases/tag/v1.6.0-beta3); the settings page itself, the preview "Revival" button in the main menu and hero inventory pages off by default ({repo_url}/releases/tag/v1.6.0-beta2); and `[Camera] ViewDistance` ({repo_url}/releases/tag/v1.6.0-beta1).

## If Windows blocks the plugins
The plugins are not code-signed. On Windows 11 with **Smart App Control** on, a newly released unsigned file can be refused until Windows has seen it often enough to trust it. The game then starts without the plugins: no Multiplayer button, no `scripts\logs\DS2Revival.log`. The FAQ explains what to check and what the options are.

Earlier versions: every release has its own notes, {repo_url}/releases.

Roadmap: https://dsii.uk/roadmap. Questions or problems: contact@dsii.uk.
