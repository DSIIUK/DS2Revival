DS2 Revival {tag} for Dungeon Siege II (Steam v2.3) and Broken World.

**Install or update:** drag the contents of `DS2Revival.zip` into the folder with `DungeonSiege2.exe` and allow it to replace files. No installer, no Python. Your settings are kept: they live in `DS2Revival.ini` next to `DungeonSiege2.exe`, which the plugins create on the first start. The zip does not contain it, so an update never overwrites it. New settings are added to it with their comments, and the explanatory comments of an older file are brought up to date once (your values and your own comments stay).

- Don't own Broken World? Delete the `Broken World` folder from the zip.
- Broken World owners: put the expansion in the `Broken World` folder as before; `Broken World\version.ini` makes the loader there use the main `scripts` folder's plugins (the old `Broken World\scripts\DS2Revival.asi` is no longer needed and is renamed to `.asi.old` at the first start of the game).
- Linux / Steam Deck: set the Steam launch option `WINEDLLOVERRIDES="version=n,b" %command%`.
- Windows 11 with Smart App Control on may refuse the new plugin files at first: see "If Windows blocks the plugins" below.

**{tag} is a test build, not a release.** Changes since the previous test build, v1.6.0-beta2, below. Please try it and report what is wrong, missing or unclear.
- **Options > Revival: 46 settings now take effect when you press OK, no restart.** Among them: the camera (field of view, zoom and tilt limits, fog distance, start view, zoom step), photo mode, the frame rate limit, the 3D resolution and the interface size (with `Mode=borderless`, in the world; changed in the main menu, they are used when you enter the world), sharpening, SSAO strength and radius, texture filtering, the mouse pointer size, the text fixes for Polish and Russian games, the multiplayer lobby settings and the session log. A setting that still needs a restart says "Saved. Restart the game to apply it." after OK. Not tested yet: a live resolution change in Broken World and from the main menu; in `Mode=window` the resolution still needs a restart.
- **Frame rate limit: any number from 0 to 2000.** Type it in the box next to the slider (Enter or a click elsewhere applies it, Escape drops it, 0 = no limit), or use the slider: No limit, Monitor rate, Monitor -4 (the refresh rate minus 4, so 116 at 120 Hz), 15 to 240 in steps of 1, then up to 2000 in steps of 10. In the file, `MaxFps=refresh-N` means the refresh rate minus N (1 to 20). Thanks to Finoderi.
- **The settings page's help follows the mouse.** Point at a setting and its explanation appears at the bottom at once, starting with its default. Keep the mouse on it for a second and a tooltip shows the name, the `[Section] Key`, the default, the current value and when a change applies. Double-click a slider to put it back to its default. The category button is wider, so "Saves and items" fits. Thanks to Finoderi.
- **`DS2Revival.ini` is easier to read: one sentence per line in the comments**, instead of lines cut at a fixed width in the middle of a sentence. The comments in your file are brought up to the new text once, at the first start (your values and your own comments stay). Thanks to Finoderi.

Still in this build from the earlier test builds: the settings page itself, the preview "Revival" button in the main menu and hero inventory pages off by default ({repo_url}/releases/tag/v1.6.0-beta2), and `[Camera] ViewDistance` ({repo_url}/releases/tag/v1.6.0-beta1).

## If Windows blocks the plugins
The plugins are not code-signed. On Windows 11 with **Smart App Control** on, a newly released unsigned file can be refused until Windows has seen it often enough to trust it. The game then starts without the plugins: no Multiplayer button, no `scripts\logs\DS2Revival.log`. The FAQ explains what to check and what the options are.

Earlier versions: every release has its own notes, {repo_url}/releases.

Roadmap: https://dsii.uk/roadmap. Questions or problems: contact@dsii.uk.
