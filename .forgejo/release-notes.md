DS2 Revival {tag} for Dungeon Siege II (Steam v2.3) and Broken World.

**Install or update:** drag the contents of `DS2Revival.zip` into the folder with `DungeonSiege2.exe` and allow it to
replace files. No installer, no Python. Your settings are kept: they live in `DS2Revival.ini` next to `DungeonSiege2.exe`, which the plugins
create on the first start (your values from the old per-plugin `.ini` files are moved there once).
Don't own Broken World? Delete the `Broken World` folder from the zip.
Broken World owners: put the expansion in the `Broken World` folder as before; the old plugin copies in
`Broken World\scripts` are retired, only `DS2Revival.asi` is needed there.
Linux / Steam Deck: set the Steam launch option `WINEDLLOVERRIDES="version=n,b" %command%`.

**{tag} is a small tidy-up release.**
- The settings file `DS2Revival.ini` now lives next to `DungeonSiege2.exe` (the game folder), not in `scripts`. If you already
  have it in `scripts` from v1.2.0 or v1.2.1, the plugins move it next to the exe on the first start; your values stay. Broken
  World started from the Dungeon Siege 2 folder uses the same file; a Broken World folder on its own keeps its own.
- The plugins' log files are in `scripts\logs` now, so the `scripts` folder holds only plugins (the old logs there are removed
  on the first start). Send those logs when you report a problem.
- Multiplayer: joining a game hosted with a different game exe or different game data no longer leaves you stuck in the
  staging area. You get a message saying what differs and go back to the game list (Dungeon Siege II; Broken World later).
- It includes the v1.2.1 fix: leftover `Broken World\scripts\*.ini` files that the game never used are ignored when your
  old settings are moved into `DS2Revival.ini`, so they cannot switch settings on unexpectedly (e.g. `Mode=off`, `HudScale=1`).
  If you updated to v1.2.0 and something looks different (a small interface, no borderless window), check `[Display]` in
  `DS2Revival.ini` (for example `HudScale=auto`, `Mode=borderless`).

Everything new in v1.2.0 (no DirectPlay install, DS2Graphics, a 720p-sized interface everywhere, photo mode, one settings file,
Broken World fixes and more): see the v1.2.0 release notes, {repo_url}/releases/tag/v1.2.0

Roadmap: https://dsii.uk/roadmap. Questions or problems: contact@dsii.uk.
