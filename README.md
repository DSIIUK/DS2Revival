# DS2 Revival

[Download the latest ZIP](https://git.dsii.uk/dsii/DS2Revival/releases/latest) · [Installation guide](https://dsii.uk/install) · [Troubleshooting](https://dsii.uk/faq) · [Report a problem](https://github.com/DSIIUK/DS2Revival/issues) · [All releases](https://git.dsii.uk/dsii/DS2Revival/releases)

DS2 Revival restores online and LAN play for Dungeon Siege II on Steam, adds widescreen support and lets you launch your own copy of Broken World. The plugins run inside the game. Your original executable stays intact.

**Multiplayer does not need OpenSpy.** [OpenSpy's public servers shut down](https://openspy.net/) in December 2026. DS2 Revival runs on its own free server and relay, so its multiplayer works as before.

## Start playing

1. In Steam, right-click Dungeon Siege II and choose **Manage → Browse local files**.
2. Extract `DS2Revival.zip` there. You should see `version.dll` beside `DungeonSiege2.exe`. Updating an existing installation keeps your `DS2Revival.ini`.
3. Launch from Steam. Open **Multiplayer** to play together or **Options → Revival** to adjust the game.

For Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Which download do I need?

**DS2Revival.zip** includes multiplayer, fixes, the scaled HUD and HD portraits for heroes, companions and pets. Companion and pet portraits can also be drawn from the 3D models in your installed game files. To try that, turn on **3D companion and pet portraits** under **Options → Revival → HD features**.

**DS2Revival-HD.zip** is optional HD artwork. See [What HD means here](#what-hd-means-here). Its README lists the replacements in that build. Everything in it is on as soon as it is installed: the companion and pet portraits, the side panels of Broken World's main menu and the dragons beside the loading picture. The panels need borderless mode and make the menus use the full width of the screen. **HD menu panels** under **Options → Revival → HD features** turns them off (`HdMenuPanels=0` in `[Display]`), and **Loading screen dragons** does the same for the dragons (`LoadingDragons=0`). **All HD features** on the same page switches everything HD on or off at once. If the pack is missing or in the wrong folder, that page says so and explains how to install it. Extract it to the same game folder and leave the mod loader enabled. To update or remove it, close the game and remove the HD folders listed in its README. Keep your other mods.

Each ZIP has a matching `.sha256` file. You only need the checksum for the download you want to verify.

## What HD means here

The goal is the game you remember, one to one in look and feel, only sharper.

- **Regenerated, not upscaled.** The artwork in `DS2Revival-HD.zip` is made new at a higher resolution with AI image tools. It is not the old files run through an upscaler. The aim is to match the original picture as exactly as possible, 1:1: the same pose, camera angle, shapes and colours, with more detail.
- **Curated.** The original game is the reference. Each piece is picked by hand and checked in the game, and anything that changes the character of the original stays out.
- **Piece by piece.** This is not a full HD remake. So far the pack has the portraits of every companion and pet in both games, the side panels for the Broken World menu hall and two dragons for the wall beside the loading picture. The panels and the dragons fill the space beside the original 4:3 picture, which stays as it was. They have no original: they are new, painted to match it.

The main download has no replacement artwork. When the interface is scaled up, it draws the text from TrueType fonts and renders hero portraits at 256×256 instead of 64×64. Without the HD pack, companion and pet portraits do not meet the goal. They are the game's own 64-pixel pictures, enlarged and cleaned up by the plugin, so they look sharper but gain no new detail.

## Settings and presets

**Options → Revival** in the game has every switch. Nearly all of them apply as soon as you press OK, and the page names the few that need a restart. To find one, type a word or two into **Search settings** at the top of the page (or press Ctrl+F): matching settings from every category appear, and Esc takes you back. If that is more than you want to look through, start with the first category, **Presets**: **Recommended**, **HD UI**, **Just multiplayer**, **Just the Bestiary**, **Just the fixes**, **Original look** or **Best performance**. You can save three presets of your own. They are small files in the folder `DS2Revival presets`, so you can copy or share them.

## Native menus

In borderless mode, open **Options → Revival → Menus**. Enable **Wide menus** and **Native menu resolution**. The beach fills the display and your last hero moves to the right on wider screens. Broken World uses a painted backdrop. Choose **Stretched edge** or **Mirrored picture** to extend it. Switch native resolution off to restore the previous menu layout.

## Report a problem or suggest something

[Open an issue on GitHub](https://github.com/DSIIUK/DS2Revival/issues). You need a free GitHub account. Without one, write to contact@dsii.uk. The source code and releases live on git.dsii.uk, but there is no sign-up there, so issues are kept on the GitHub mirror.

For a problem, tell us:

- which game you play (Dungeon Siege II or Broken World) and your DS2 Revival version
- whether you are on Windows or Linux, and which display mode you use
- what you did, what happened and what you expected

Attach `scripts\logs\DS2Revival.log` from the game folder. Issues are public, so check the log for personal information first.

## Plugins

| Entry folder | Plugin | What it does |
|---|---|---|
| `mods/multiplayer/` | DS2Multiplayer.asi | online/LAN play through the replacement server, relay for hosts behind routers, 8-player modes |
| `mods/fixes/` | DS2Fixes.asi | input, saves, performance, gameplay fixes and diagnostics |
| `mods/fixes/display/` | DS2Widescreen.asi | display fixes for window mode, resolution, optional native menus, frame rate and interface scaling, plus camera and photo settings |
| `mods/graphics/` | DS2Graphics.asi | image quality settings, graphics effects and portrait corrections |
| `mods/brokenworld/` | DS2BrokenWorld.asi | runs Broken World from a subfolder, imports Steam heroes, CPUID frame-rate fix |
| `mods/modloader/` | DS2ModLoader.asi | drop-in mods: `Mods\<name>\` tanks (.ds2res/.ds2map) and loose files, with a load order; glTF models (.glb/.gltf) used directly (converted in process into `Mods\.cache`; stb_image for PNG/JPEG) |
| `mods/revivalui/` | DS2RevivalUI.asi | the "Revival" tab in the game's Options menu: every switch, choice and number of DS2Revival.ini, with its explanation; optional Revival button in the main menu (preview) |
| `mods/online/` | DS2Online.asi | the MMO (early test): the button in the Multiplayer menu, the other players in the world, chat, and the copies of your characters. It connects to the server only when you choose the button; `[Multiplayer] Mmo=0` takes the button away |
| `mods/common/` | | shared helpers: signature search, import hooks, logging, ini |
| `mods/bestiary/` | DS2ModLoader.asi | Bestiary corrections and the recipe shipped in `Mods/BestiaryFix/` |
| [`mods/hd/`](mods/hd/README.md) | Optional artwork | replacement models and textures for the file overlay |

### Finding feature code

The folders below are relative to `mods/`. Both compilers use `FEATURE_DIRS` in [mods/build.py](mods/build.py) to link each feature into an existing plugin. Players install the same core ZIP and can add the HD overlay separately.

| Plugin | Feature folders |
|---|---|
| DS2Multiplayer | `directplay/`, `identity/`, `lobby/` (including version checks), `network/`, `news/`, `relay/` |
| DS2Fixes | `diagnostics/`, `gameplay/`, `input/`, `party/` (larger parties), `performance/`, `radar/`, `saves/`, `startup/`, `text/`, `vault/` |
| Display fixes (DS2Widescreen) | `camera/` (including photo mode), `hud/` (including fonts and shaders), `menus/`, `movement/` (walking with keys, camera behind the hero), `portraits/` (HUD and fallback) |
| DS2Graphics | `filtering/`, `glow/`, `portraits/capture/`, `postfx/` (SMAA, MSAA, SSAO and sharpening), `shaders/`, `shadows/` |
| DS2BrokenWorld | `bwlaunch/` (launcher, paths and sound), `bwperformance/`, `bwinput/`, `savecompat/` (edition checks and hero import), `kerth/` |
| DS2RevivalUI | `options/` (page, settings, live changes and translations), `revivalmenu/` (main menu) |
| DS2Online | none, all in `mods/online/` |
| DS2ModLoader | `bestiary/`, `datapatch/`, `gltf/`, `portraits/models/` (model rendering from mounted game files) |

Display fixes live under `mods/fixes/display/`. The existing `DS2Widescreen.asi` file and `[Plugins] DS2Widescreen` switch let you control them separately from game fixes. Use `[Display]`, `[Camera]` and `[Photo]` to adjust individual settings.

Only direct source files in each listed folder compile into that plugin. Register a new feature folder once in `FEATURE_DIRS`. Keep scratch tools and tests in subfolders. Use `tools/pack_layout.py` for files players actually need.

The plugins are plain C++ DLLs (renamed `.asi`) loaded by
[Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) (`version.dll`, MIT licence). They
patch the running game in memory only: no game file is modified and nothing runs outside the game process.

## Build

Requirements: Windows, Visual Studio 2022 or Build Tools with "Desktop development with C++", Python 3.10+.

1. `python mods/build.py --release` builds `build/mods/*.asi` (x86, `/O2 /MT`, static CRT, Windows system libraries only).
2. Put Ultimate ASI Loader's x86 `dinput8.dll` at `build/asiloader/dinput8.dll`.
3. `python tools/package.py` builds both ZIPs and their checksums in `dist/`. Run `python -I tools/test_packages.py` to verify the files.

On Linux (x86_64), `python3 tools/ci_build.py` does all three with clang-cl and lld-link (clang/lld 19 or
newer; Ubuntu 24.04: `apt install clang-20 lld-20`): it downloads the x86 MSVC CRT and Windows SDK with
[xwin](https://github.com/Jake-Shadle/xwin) (pinned versions; this accepts Microsoft's license for them) and
the pinned Ultimate ASI Loader release (SHA-256 checked), builds the eight plugins with the same flags
(`mods/build.py --release --clang`), checks them (x86 DLL, no CRT DLL imports) and writes
`dist/DS2Revival.zip`, `dist/DS2Revival-HD.zip` and each archive's SHA-256 file.

## CI and releases

`.forgejo/workflows/build.yml` builds and checks separate core and HD artifacts on pushes to `main` and `ci`. Version tags publish both ZIPs and both checksum files on Forgejo and the GitHub mirror.

## Release contents

| File | Source |
|---|---|
| `version.dll` | Ultimate ASI Loader x86, unmodified upstream release (renamed `dinput8.dll`) |
| `scripts/*.asi` | `mods/`, built by `mods/build.py` |
| `Mods/BestiaryFix/` | Core recipes from `mods/bestiary/` |
| `Mods/DS2Revival-HD*/` | HD ZIP only, from the explicit list in `mods/hd/files.txt` |
| `Broken World/version.dll`, `Broken World/version.ini` | the loader and its settings (`mods/common/bw_version.ini`: `LoadExtraPlugins`), which load the main `scripts` folder's plugins into the Broken World process (one set of plugins for both games; harmless without the expansion) |
| (no ini) | `DS2Revival.ini` (next to `DungeonSiege2.exe`) is not in the zip: the plugins create it on the first start from the default text compiled into them (`mods/common/DS2Revival.ini`, turned into a header by `mods/build.py`), so a drag-and-drop update never overwrites the settings |
| `DS2Revival README.txt`, `THIRD-PARTY-NOTICES.txt` | written by `tools/package.py`; `tools/third_party/` |

## Tools

- `tools/tank.py`: read, extract and write the game's Tank archives (`.ds2res`, `.ds2map`, `.ds2party`).
- `tools/siegelet.py`: build a small playable map (siegelet) from regions of an existing map.
- `tools/bw_cpuid_sites.py`: regenerates `mods/bwperformance/cpuid_sites.h` from a Broken World exe (needs `capstone`).

## Adding mods

Give each mod its own folder under `Mods`. Place .ds2res and .ds2map archives there or use loose files under art, world or ui. Later folders take priority. To change the order, put one folder name per line in `Mods\load_order.txt`. A minus sign before a name disables that mod. Within a folder, loose files take priority over archives.

- Put a .glb or .gltf named after the target .asp in your mod folder. For an explicit path, match the game's art directory. Animations named after a .prs replace the corresponding clip. The loader rebuilds converted files under `Mods\.cache` when the source changes.
- For a mod specific to one edition, set `Games=ds2` or `Games=bw` under `[Mod]` in its modinfo.ini. Broken World also reads its own Mods folder after the main game's.
- If a mod fails to load, check `scripts\logs\DS2Revival.log`. Players should use matching gameplay mods in multiplayer.

## Network

DS2Multiplayer resolves the game's old GameSpy host names to the server in `[Network] Server` (default
`use1.dsii.uk`) and connects only there; everything else is the game's own DirectPlay traffic.

## Credits

- Bati found the slowdown of Polish and other translated games over a long session and helped to pin it down (`TextIndex`, `TextListLimit`).
- Finoderi tested DS2 Revival and sent detailed reports (Linux / Proton windows, Broken World saves, the pointer in fullscreen).
- ThirteenAG (Ultimate ASI Loader), the SMAA authors, Pete Klassen (Ringbearer font), Mark F. Heiman (Village font), Microsoft (Sylfaen font, used from Windows, not included): `tools/third_party/THIRD-PARTY-NOTICES.txt`.
- SiegeTheDay and the Dungeon Siege modding community, whose published mods showed how some problems were fixed; none of their files are redistributed.
