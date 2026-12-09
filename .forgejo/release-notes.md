DS2 Revival {tag} for Dungeon Siege II (Steam v2.3) and Broken World.

**Install or update:** drag the contents of `DS2Revival.zip` into the folder with `DungeonSiege2.exe` and allow it to replace files. No installer, no Python. Your settings are kept: they live in `DS2Revival.ini` next to `DungeonSiege2.exe`, which the plugins create on the first start. The zip does not contain it, so an update never overwrites it. New settings are added to it with their comments, and the explanatory comments of an older file are brought up to date once (your values and your own comments stay).

- Don't own Broken World? Delete the `Broken World` folder from the zip.
- Broken World owners: put the expansion in the `Broken World` folder as before; `Broken World\version.ini` makes the loader there use the main `scripts` folder's plugins (the old `Broken World\scripts\DS2Revival.asi` is no longer needed and is renamed to `.asi.old` at the first start of the game).
- Linux / Steam Deck: set the Steam launch option `WINEDLLOVERRIDES="version=n,b" %command%`.
- Windows 11 with Smart App Control on may refuse the new plugin files at first: see "If Windows blocks the plugins" below.

**{tag} is a test build, not a release.** Changes since the previous test build, v1.6.0-beta3, below. Please try it and report what is wrong, missing or unclear.
- **The keyboard could stop working in the world after the Options > Revival page had been opened** (the mouse still worked; the main menu was fine). The frame rate number box could keep the keyboard after it was hidden. It now gives the keyboard back whenever it is not on screen. If it still happens to you, please send the log: it now says when the box held the keyboard. Thanks to Finoderi.
- **Frame rate limit is a normal button again:** No limit, Monitor rate, Monitor -4, 30, 60, 120, 144, 165, 240 fps, and Custom. Choose Custom to type any number from 0 to 2000 in the box next to it (Enter or a click elsewhere applies it, Escape drops it). A number you set before that is not on the list, such as 116, shows as Custom with that number. Nothing on the row runs past the edge of the panel any more. Thanks to Finoderi.
- **The tooltip is no longer drawn over by the frame rate box.** Thanks to Finoderi.
- **With a fixed `[Display] Resolution`, pressing OK in the Options dialog in the world no longer puts the game back to the desktop size with the interface at its smallest.** A live resolution change was also tested in Broken World and from the main menu this time.
- Not reproduced here: a missing tooltip on the first row of a settings page. If you still see it, tell us which category and how you moved the mouse onto the row.

Still in this build from the earlier test builds: settings that apply when you press OK, the frame limit and tooltip help, and the one-sentence-per-line `DS2Revival.ini` comments ({repo_url}/releases/tag/v1.6.0-beta3); the settings page itself, the preview "Revival" button in the main menu and hero inventory pages off by default ({repo_url}/releases/tag/v1.6.0-beta2); and `[Camera] ViewDistance` ({repo_url}/releases/tag/v1.6.0-beta1).

## If Windows blocks the plugins
The plugins are not code-signed. On Windows 11 with **Smart App Control** on, a newly released unsigned file can be refused until Windows has seen it often enough to trust it. The game then starts without the plugins: no Multiplayer button, no `scripts\logs\DS2Revival.log`. The FAQ explains what to check and what the options are.

Earlier versions: every release has its own notes, {repo_url}/releases.

Roadmap: https://dsii.uk/roadmap. Questions or problems: contact@dsii.uk.
