# Optional artwork

DS2Revival provides multiplayer, fixes, the HUD and the model portrait renderer in the core download. Players can add replacement art separately with `DS2Revival-HD.zip`. New mechanics, maps and characters belong in a separate expansion project.

Add only original or redistributable replacements cleared for public distribution. Keep game extracts, working files and screenshots outside this folder. Put a replacement at the same relative path the game loads, then list that file explicitly in `files.txt`. Use one forward-slash path per line. Only listed files enter the HD archive.

| Source under `mods/hd/` | Installed path | Games |
|---|---|---|
| `both/art/…` | `Mods/DS2Revival-HD/art/…` | Both |
| `ds2/art/…` | `Mods/DS2Revival-HD-DS2/art/…` | DS2 |
| `bw/art/…` | `Mods/DS2Revival-HD-BW/art/…` | Broken World |

Use separate edition paths when both games have different models or skins at the same location. Include all dependencies of a model. The packager writes the matching `modinfo.ini` files. Use the default mod loader with loose files and base-game mods enabled. Keep changes to gameplay, executables, settings and replacement icons for recognized portrait keys out of this pack.

Run `python -I tools/package.py` and `python -I tools/test_packages.py` after building the plugins. Check both games on a clean install, with the pack and after removal. Confirm that only the intended art changes and that stock portraits still work.

## Painted menu panels

Set `Mode=borderless`, `WideMenus=1`, `NativeMenus=1` and `WideMenusBackdrop=painted` in `[Display]`, then restart. The shared `art/revival/menus/book.bmp` supplies the sides of the loading screen. The BW folder adds `art/revival/menus/hall.bmp`. DS2Widescreen reads these two 2172 × 724 bottom-up 24-bit BMPs directly from the installed HD folders. If a panel is missing, the renderer uses the game's textures. Choose `hall` to use those textures even with HD installed.

With an empty list, the HD ZIP contains a shared mod descriptor and an inventory reporting zero replacements. Players can skip it. On update, remove the previous HD folders listed in that version's README first to avoid retaining retired files.
