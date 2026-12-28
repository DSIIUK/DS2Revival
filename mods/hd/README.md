# Optional artwork

DS2Revival provides multiplayer, fixes, the HUD and the model portrait renderer in the core download. Players can add replacement art separately with `DS2Revival-HD.zip`. New mechanics, maps and characters belong in a separate expansion project.

## What belongs here

The goal is the original game, one to one in look and feel, only sharper.

- **Regenerate, do not upscale.** Make each piece new at the higher resolution, with the original as the reference. An enlarged or sharpened copy of the original file does not qualify.
- **Match it 1:1.** Aim for the same picture, as exactly as possible: pose, camera angle, outline, shapes and colours. Added detail must not move or change anything.
- **Curate.** Compare each piece with the original in the game, at normal size and close up. Leave out anything that changes its shape, colours or mood.
- **Say what is new.** Some pieces have no original, such as the side panels beside the 4:3 menu and loading pictures. Match the style of the original and leave the original picture in the middle unchanged.

## Add a file

Add only original or redistributable replacements cleared for public distribution. Keep game extracts, working files and screenshots outside this folder. Put a replacement at the same relative path the game loads, then list that file explicitly in `files.txt`. Use one forward-slash path per line. Only listed files enter the HD archive.

| Source under `mods/hd/` | Installed path | Games |
|---|---|---|
| `both/art/…` | `Mods/DS2Revival-HD/art/…` | Both |
| `ds2/art/…` | `Mods/DS2Revival-HD-DS2/art/…` | DS2 |
| `bw/art/…` | `Mods/DS2Revival-HD-BW/art/…` | Broken World |

Use separate edition paths when both games have different models or skins at the same location. Include all dependencies of a model. The packager writes the matching `modinfo.ini` files. Use the default mod loader with loose files and base-game mods enabled. Keep changes to gameplay, executables and settings out of this pack.

Run `python -I tools/package.py` and `python -I tools/test_packages.py` after building the plugins. Check both games on a clean install, with the pack and after removal. Confirm that only the intended art changes and that the portraits fall back to the game's own pictures without the pack.

## Companion and pet portraits

`art/revival/portraits/<icon>.bmp` replaces the plugin's enlargement of a companion or pet icon in the scaled party panel. `<icon>` is the name of the game's own 64 × 64 icon without `b_gui_ig_`, for example `m_i_p-e-drevin`. The 19 icons of the base game are in `both/` and the 12 that Broken World brings are in `bw/`, seven of them for characters that also have a base game icon. Each file is a 256 × 256 bottom-up 32-bit BMP with straight alpha. The plugin recognizes the icon by its pixels, so a mod with its own icon keeps it. DS2Widescreen reads the files from the installed HD folders. If one is missing, it enlarges the game's icon as before. `[Display] HdPortraits=0` shows the game's own icons for every hero, companion and pet, and `ModelPortraits=1` draws the 3D models instead.

The pictures were painted with an AI image tool from the original icon as the reference, then laid on that icon: position, size and rotation first, then what single features were still off. Head turn, gaze, outline and colours have to match the icon. The outline is the icon's own. The [portrait skill](../../.agents/skills/ds2-portrait-remaster/references/regenerated.md) has the steps and the measurements.

## Painted menu panels

They are on as soon as the pack is installed and the game runs in borderless mode (`Mode=borderless`, the default). `[Display] HdMenuPanels`, **HD menu panels** under **Options → Revival → HD features**, turns them off. The switch acts like `WideMenus=1`, `NativeMenus=1` and `WideMenusBackdrop=painted` together, and only when the pack for the running game is installed. There is one panel, `art/revival/menus/hall.bmp` in the BW folder, for Broken World's main menu. DS2Widescreen reads this bottom-up 24-bit BMP directly from the installed HD folder: 1696 × 768 with the left side in columns 0 to 847 and the right side in 848 to 1695. Since 1.6.3 `hall.bmp` is painted outwards from the game's own hall and drawn on the same plane, so that the walls go on where the game's picture ends. If it is missing, the renderer uses the game's textures. `WideMenusBackdrop=hall` uses those textures even with HD installed, as long as `HdMenuPanels=0`.

## Dragons of the loading screen

The sides of both games' loading screens are the game's own wall, continued by the plugin (`mods/menus/loadwall.h`). `art/revival/menus/dragons.bmp` (in `both/`) lays a dragon over that wall on each side: one relief, mirrored, so that both face the picture. It is on as soon as the pack is installed, in every window mode. `[Display] LoadingDragons`, **Loading screen dragons** under **Options → Revival → HD features**, turns it off.

The file is a bottom-up 32-bit BMP of 1000 × 1200 pixels with premultiplied alpha, two pixels to a unit of the 800 × 600 screen. Where alpha is 0 the player's own wall shows. The pixels are 2.125 times as bright as on the screen, so that the dark tones keep their steps. The tone is that of the game's picture (green 0.27 of red, no blue). The painting was made with an AI image tool from the wall and a dragon of our own, then lit and placed by a script. No pixel of the game's picture is in it.

The painted `book.bmp` of older packs is no longer read and can stay in the folder.

## One switch for everything

`[Display] HdFeatures`, **All HD features** on the same page, decides over every HD feature at once: portraits, menu panels, the dragons of the loading screen and HD material lighting. `off` turns all of them off, `on` turns all of them on and `custom` (the default) leaves each one to its own switch. A new kind of HD art needs its own switch in that group and has to obey `HdFeatures` (`mods/common/hdfeatures.h`).

With an empty list, the HD ZIP contains a shared mod descriptor and an inventory reporting zero replacements. Players can skip it. On update, remove the previous HD folders listed in that version's README first to avoid retaining retired files.
