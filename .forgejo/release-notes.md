DS2 Revival {tag} for Dungeon Siege II (Steam v2.3) and Broken World.

**Install or update:** drag the contents of `DS2Revival.zip` into the folder with `DungeonSiege2.exe` and allow it to
replace files. No installer, no Python. Your settings are kept: they live in `scripts\DS2Revival.ini`, which the plugins
create on the first start (your values from the old per-plugin `.ini` files are moved there once).
Don't own Broken World? Delete the `Broken World` folder from the zip.
Broken World owners: put the expansion in the `Broken World` folder as before; the old plugin copies in
`Broken World\scripts` are retired, only `DS2Revival.asi` is needed there.
Linux / Steam Deck: set the Steam launch option `WINEDLLOVERRIDES="version=n,b" %command%`.

**{tag} is a small fix release.** When updating from an older version, the settings of the old per-plugin `.ini` files are
moved into `scripts\DS2Revival.ini` once. v1.2.0 also took old leftovers from `Broken World\scripts\*.ini` that the game never
used (Broken World always read the main folder's files), which could switch settings on unexpectedly, e.g. `Mode=off` or
`HudScale=1`. v1.2.1 ignores those leftovers. If you already updated to v1.2.0 and something looks different (a small
interface, no borderless window), check `[Display]` in `scripts\DS2Revival.ini` (for example `HudScale=auto`, `Mode=borderless`).

Everything new in v1.2.0 (no DirectPlay install, DS2Graphics, a 720p-sized interface everywhere, photo mode, one settings file,
Broken World fixes and more): see the v1.2.0 release notes, {repo_url}/releases/tag/v1.2.0

Roadmap: https://dsii.uk/roadmap. Questions or problems: contact@dsii.uk.
