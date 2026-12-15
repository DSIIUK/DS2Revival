# DS2 Revival

[Download the latest ZIP](https://git.dsii.uk/dsii/DS2Revival/releases/latest) · [Installation guide](https://dsii.uk/install) · [Troubleshooting](https://dsii.uk/faq) · [All releases](https://git.dsii.uk/dsii/DS2Revival/releases)

DS2 Revival restores online and LAN play for Dungeon Siege II on Steam, adds widescreen support and lets you launch your own copy of Broken World. The plugins run inside the game. Your original executable stays intact.

## Start playing

1. In Steam, right-click Dungeon Siege II and choose **Manage → Browse local files**.
2. Extract the ZIP there. You should see `version.dll` beside `DungeonSiege2.exe`. Updating an existing installation keeps your `DS2Revival.ini`.
3. Launch from Steam. Open **Multiplayer** to play together or **Options → Revival** to adjust the game.

For Linux or Steam Deck, set Steam Launch Options to `WINEDLLOVERRIDES="version=n,b" %command%`.

## Native menus

In borderless mode, open **Options → Revival → Menus**. Enable **Wide menus** and **Native menu resolution**, then restart. The beach fills the display and your last hero moves to the right on wider screens. Broken World uses a painted backdrop. Choose **Stretched edge** or **Mirrored picture** to extend it. Switch native resolution off to restore the previous menu layout.

## Plugins

| Folder | Plugin | What it does |
|---|---|---|
| `mods/multiplayer/` | DS2Multiplayer.asi | online/LAN play through the replacement server, relay for hosts behind routers, 8-player modes |
| `mods/widescreen/` | DS2Widescreen.asi | borderless window at native resolution, optional native menus, frame cap at the refresh rate, Hor+ field of view and camera options (zoom, pitch), the mouse pointer in the game's own exclusive fullscreen (`ExclusiveCursor`) |
| `mods/graphics/` | DS2Graphics.asi | anti-aliasing, texture filtering, ambient occlusion and sharpening |
| `mods/fixes/` | DS2Fixes.asi | system-wide keyboard lag, cursor stutter, camera drag at high frame rates |
| `mods/brokenworld/` | DS2BrokenWorld.asi | runs Broken World from a subfolder, imports Steam heroes, CPUID frame-rate fix |
| `mods/modloader/` | DS2ModLoader.asi | drop-in mods: `Mods\<name>\` tanks (.ds2res/.ds2map) and loose files, with a load order; glTF models (.glb/.gltf) used directly (converted in process into `Mods\.cache`; stb_image for PNG/JPEG) |
| `mods/revivalui/` | DS2RevivalUI.asi | the "Revival" tab in the game's Options menu: every switch, choice and number of DS2Revival.ini, with its explanation; optional Revival button in the main menu (preview) |
| `mods/common/` | | shared helpers: signature search, import hooks, logging, ini |

The plugins are plain C++ DLLs (renamed `.asi`) loaded by
[Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader) (`version.dll`, MIT licence). They
patch the running game in memory only: no game file is modified and nothing runs outside the game process.

## Build

Requirements: Windows, Visual Studio 2022 or Build Tools with "Desktop development with C++", Python 3.10+.

1. `python mods/build.py --release` builds `build/mods/*.asi` (x86, `/O2 /MT`, static CRT, Windows system libraries only).
2. Put Ultimate ASI Loader's x86 `dinput8.dll` at `build/asiloader/dinput8.dll`.
3. `python tools/package.py` writes `dist/DS2Revival/` and `dist/DS2Revival.zip`.

On Linux (x86_64), `python3 tools/ci_build.py` does all three with clang-cl and lld-link (clang/lld 19 or
newer; Ubuntu 24.04: `apt install clang-20 lld-20`): it downloads the x86 MSVC CRT and Windows SDK with
[xwin](https://github.com/Jake-Shadle/xwin) (pinned versions; this accepts Microsoft's license for them) and
the pinned Ultimate ASI Loader release (SHA-256 checked), builds the seven plugins with the same flags
(`mods/build.py --release --clang`), checks them (x86 DLL, no CRT DLL imports) and writes
`dist/DS2Revival.zip` and `dist/DS2Revival.zip.sha256`.

## CI and releases

`.forgejo/workflows/build.yml` runs `tools/ci_build.py` on the project's own CI runner: every push to `main`
uploads the zip as a workflow artifact, and every `v*` tag publishes a release with `DS2Revival.zip` and
`DS2Revival.zip.sha256` attached (`tools/ci_release.py`).

## Release contents

| File | Source |
|---|---|
| `version.dll` | Ultimate ASI Loader x86, unmodified upstream release (renamed `dinput8.dll`) |
| `scripts/*.asi` | `mods/`, built by `mods/build.py` |
| `Broken World/version.dll`, `Broken World/version.ini` | the loader and its settings (`mods/common/bw_version.ini`: `LoadExtraPlugins`), which load the main `scripts` folder's plugins into the Broken World process (one set of plugins for both games; harmless without the expansion) |
| (no ini) | `DS2Revival.ini` (next to `DungeonSiege2.exe`) is not in the zip: the plugins create it on the first start from the default text compiled into them (`mods/common/DS2Revival.ini`, turned into a header by `mods/build.py`), so a drag-and-drop update never overwrites the settings |
| `DS2Revival README.txt`, `THIRD-PARTY-NOTICES.txt` | written by `tools/package.py`; `tools/third_party/` |

## Tools

- `tools/tank.py`: read, extract and write the game's Tank archives (`.ds2res`, `.ds2map`, `.ds2party`).
- `tools/siegelet.py`: build a small playable map (siegelet) from regions of an existing map.
- `tools/bw_cpuid_sites.py`: regenerates `mods/brokenworld/cpuid_sites.h` from a Broken World exe (needs `capstone`).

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
