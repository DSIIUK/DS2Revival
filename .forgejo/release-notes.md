DS2 Revival {tag} for Dungeon Siege II (Steam v2.3) and Broken World.

**Install or update:** drag the contents of `DS2Revival.zip` into the folder with `DungeonSiege2.exe` and allow it to
replace files. No installer, no Python. Your settings are kept: they live in `DS2Revival.ini` next to `DungeonSiege2.exe`, which the plugins
create on the first start. The zip does not contain it, so an update never overwrites it. New settings are added to it with their
comments, and the explanatory comments of an older file are brought up to date once (your values and your own comments stay).
Don't own Broken World? Delete the `Broken World` folder from the zip.
Broken World owners: put the expansion in the `Broken World` folder as before; `Broken World\version.ini` makes the
loader there use the main `scripts` folder's plugins (the old `Broken World\scripts\DS2Revival.asi` is no longer needed and is
renamed to `.asi.old` at the first start of the game).
Linux / Steam Deck: set the Steam launch option `WINEDLLOVERRIDES="version=n,b" %command%`.
Windows 11 with Smart App Control on may refuse the new plugin files at first: see "If Windows blocks the plugins" below.

**{tag} is a test build, not a release.** It is 1.5.9 plus the changes below. Please try it and report what is wrong, missing or
unclear; the settings page in particular is new and has only been tested on our own PCs.
- **Every setting in the game: Options > Revival.** The Options menu has a fifth tab, "Revival", with every setting of `DS2Revival.ini`
  that is a switch, a choice or a number (124 of them), sorted into 17 categories (Window, Menus, Interface, Image quality, Camera, ...).
  Pick the category with the `<` `>` buttons at the top; six settings per page. The explanation of the setting you point at (or focus with a
  controller) is shown at the bottom, with a "More" button when it is long. A setting that does nothing with your other choices is greyed out
  and says why. Numbers have a slider. Changes are written to `DS2Revival.ini` when you press OK; Cancel drops them. The camera's fog
  distance and Keep view apply at once, everything else at the next start of the game. Three buttons under the settings: "Open log", "Open
  game folder" and "Restore defaults" (the shown category only; it asks first). Text values (paths, host names, key names) are not on the
  page; edit the file for those. Works in the main menu and in the world, in Dungeon Siege II and Broken World, with mouse and controller.
  The page is English; a Polish game gets Polish category names, buttons and the most used labels (the explanations stay English). Don't
  want it? `[RevivalUI] Enabled=0`. New plugin file: `scripts\DS2RevivalUI.asi`.
  Not tested yet: the game's own exclusive fullscreen (`Mode=off` / `fullscreen`), a physical controller (tested with a simulated one),
  other translated games, and the Polish wording.
- **Preview: a "Revival" button in the main menu** (off by default; turn on "Revival button (preview)" under Options > Revival > Menus, then
  restart the game). It opens a menu of our own, the future home of player tools such as a save browser, a save fixer and a map viewer.
  So far those entries only say "Coming soon"; "Version and Log" shows the DS2 Revival version and where the log is. We'd like to know
  whether the button and the menu work and look right on your screen, with mouse and controller (mouse clicks on it have not been tested
  by us yet).
- **Hero inventory pages are off by default again (`[Fixes] InventoryPages=1`); the Storage Vault keeps its 9 pages.** Pages on the hero's own
  inventory are off again after player feedback. If your settings file still has the old default `9` it changes to `1` once at the first
  start; a value you set yourself stays. Items already on a hero's pages 2 and up are not lost: at the next single player load they are moved
  to new Storage Vault pages (a short note "Moved to Vault pages X-Y" appears on the vault, and the log lists them). Saving waits until the
  move is safely in the save. Thanks to InconspicuousBlackVan for the feedback.
- **See the world further out without things popping in: `[Camera] ViewDistance`** (metres, `50` to `90`, e.g. `75`; empty = off, as
  before). The game only loads the ground and the objects about 45 m around your party, and its fog hides where that ends. With
  `FogDistance` (1.5.8) you can see past that line, so trees, rocks and monsters appear in front of you as you walk. ViewDistance makes
  the game load the land and the objects further out, so they are already there when they come into view. What is loaded beyond the
  game's own 45 m is only shown: nothing there acts until you come as close as the game would let it, and from then on it behaves as
  before. Tested: a monster first loaded 65 m away noticed the party and attacked at the same distance as without the setting (16.6 m
  against 16.0 m). Use it together with `FogDistance`, for example `ViewDistance=75` and `FogDistance=25`. Cost measured on one PC: no
  measurable change in frame rate, about 40 MB more memory at 75 in the busiest town, loading and teleports not slower. Dungeon Siege II
  single player only: it switches itself off in multiplayer and in Broken World. Also tested: saving, loading and teleporting, an
  elevator ride in the Act 1 town. This test build is for finding out whether anything in the world behaves differently with it on: if
  you see something, say where. Suggested by Bati.

**1.5.9: music and clean sound in Broken World, and the region name in the middle of the screen again.**
- **Broken World: music, and no crackling, when its folder has no `system\mss`** (part of `[BrokenWorld] SystemDllSearch=1`). Broken World
  loads two add-ons of its sound system from its own `system\mss` folder: the decoder for its music and the mixer for sounds placed in the
  world. Our install page said that folder was not needed, and Revival already let Broken World take its other sound and video files from
  the main game's `system` folder, so a Broken World folder copied the way the page described played no music, and the teleporters and other
  sounds in the world crackled. Now the main game's `system\mss` (the same files) is used when Broken World has none; a Broken World folder
  that has its own is not changed. If you copied `system\mss` into your Broken World folder by hand, you can keep it. Thanks to Finoderi
  for the report and the tests that found it.
- **The region name ("The Town of ...") is in the middle of the screen again after a load** with HudScale above 1 (the default on 1080p and
  larger screens). When the game named the region while a save was still loading, the name could appear on the right edge of the screen,
  two thirds down (seen at 3440x1440 with HudScale 2); the next region's name was always right. Now it is moved to its place when the
  interface is scaled. Tested in Dungeon Siege II; not tested in Broken World.

**1.5.8: see further before the fog.**
- **New setting `[Camera] FogDistance`** (metres, off by default, at most `40`): the fog starts and ends that much further out at every zoom,
  so you see more of the land around you (the game stops drawing where the fog ends). The game only loads
  the ground near your party, so too much shows the edge of the world: on Western Greilyn Beach `10` is clean, `20` already shows a flat
  edge against the sky in the distance. Maps whose thick fog is part of their look (the Act 2 forest) lose some of it. Try `10`.
  Compared at full zoom-out in Dungeon Siege II; towns without fog (Kalrathia) don't change. Suggested by Bati.

**1.5.7: ambient occlusion without the dark smudge, in-world movies without blinking, a camera that keeps your view, and a fix for camera dragging in a window.**
- **Ambient occlusion no longer leaves a dark smudge around characters** (new defaults `[Graphics] SSAORadius=1.0`, `SSAOIntensity=6.0`; were
  `2.5` and `4.5`). With the larger radius every character standing near a wall or on bright ground darkened it up to 2.5 metres around them,
  which showed as a dark arch or smudge. The smaller radius keeps the shading in corners, under ledges and where things touch the ground, and the
  higher strength keeps it as visible there. If your settings file still has `2.5` / `4.5` it changes to the new values once at the first start;
  values you set yourself stay. Compared in Kalrathia and Eirulan, Dungeon Siege II, with the same camera.
- **In-world movies no longer blink or look like they play at half speed** with the flip presentation model (`[Display] FlipModel=1`, the
  default since 1.5.0). A movie the game plays inside the world (for example the one at the end of the Valdis scene in the tutorial) draws
  only when the video has a new frame; on the frames in between the game shows the screen again as it was. With the flip model the screen
  then showed the picture from two frames before, so the movie alternated between new and old pictures. Those in-between frames are now
  simply not sent: the screen keeps the last picture, as without the flip model. Measured on the Steam game: 85 of 546 movie frames
  alternated before, none after; normal play is unchanged. Not tested on NVIDIA cards; if a movie looks wrong there, `FlipModel=0` is the
  old behaviour. Thanks to Klim for the report.
- **The camera keeps your view after loading a save or teleporting** (new settings in `[Camera]`: `KeepView=1`, `StartDistance`,
  `StartPitch`). The game puts the camera back at each map's start view on every load and teleport (usually as far out and as flat as it
  goes), so you had to zoom in again every time. Now the distance and angle you last chose come back; the game still keeps them inside
  each map's limits, and the direction the camera faces is the game's as before. Nothing changes until you zoom or tilt once.
  `StartDistance` (metres) and `StartPitch` (degrees) give a fixed view to arrive with instead, e.g. `10` and `45`. `KeepView=0` turns
  it off. Tested in single player in Broken World and Dungeon Siege II; not tested in multiplayer. Suggested by Klim.
- **Rotating the camera with the middle mouse button in a window** (`[Display] SteadyCameraDrag=1`): when the game ran in a window smaller
  than the screen and you let go of the button outside the window, the game missed the release, so the camera kept turning and the
  pointer showed outside. The window now keeps the mouse for the length of the drag. The game's own exclusive fullscreen keeps its own drag.
  Tested with simulated drags in a window and in borderless mode, in Dungeon Siege II and Broken World.

**1.5.6: pages for your heroes' inventories, no more crash with too many items, a smoother game when hovering in translated versions, and a safeguard for the Kalrathia rebellion quest.**
- **Hero inventories have pages** (new setting `[Fixes] InventoryPages`, default `9`, up to `20`; `1` = the game's single pack). Arrows and
  "Page N of M" sit under the pack in the inventory (`I`) and under each hero's panel in Open All (`V`); hired companions get their own pages too, pets
  keep the game's own. It works like the Storage Vault pages of 1.5.5: only the page you are looking at holds real items, the other pages are kept in
  your save file (in its journal), and page 1 is always the real pack, so a game without the plugin shows page 1 and keeps the other pages untouched in
  the save; with the plugin back they return. Worn items, spell-book spells and stasis items are never moved. Saving always stores page 1 in the pack.
  **Single player only for now:** in multiplayer the pack is the game's single page and your other pages wait in the save. Tested in Dungeon Siege II
  and Broken World (switching, saving on another page, restarting, dismissing and rehiring a companion in the same session, 2 and 4 heroes in `V`), and in
  a multiplayer game on host and joiner (no arrows, pages untouched in the save).
- **No more crash when a hero carries too many items** (`[Fixes] RescueOversizedHeroes=1`). The game can load at most 255 things into one hero: carried
  and worn items and the spells inside spell books all count. A hero with more (easy with an inventory-enlarging mod) made the game hang or crash while
  loading, often already on the hero-select screen or before the main menu, because that screen builds the hero with all its gear. Now the items above
  the limit are moved to the hero's inventory pages while the save loads, and the game starts normally; nothing is lost (a save is refused while the moved
  items are not safely stored yet). With `InventoryPages=1` the moved items wait in the save until pages are turned on. When the inventory window is
  open the plugin also warns at 250 and refuses a page that would take a hero past the limit. Tested with a player's real save (290 items, with the
  1920x1080 inventory mod installed) in Broken World and with 305 items in Dungeon Siege II. Not active in multiplayer: an oversized hero joining a
  multiplayer game still fails as in the unmodified game. Thanks to NukeXIII for the save files.
- **Translated versions: the frame rate no longer drops while the cursor is on a hero or an enemy** (part of `[Fixes] TextMeasureCache=1`, on by
  default). In Polish, Czech, Russian and the other versions with a `Language.dll`, the box at the top of the screen that names what is under the cursor
  measured every one of its characters through Windows on every frame. Measured in Polish Broken World with the cursor on the hero: 93 fps before, 159
  fps after (161 with the cursor on the ground); on an enemy 88 -> 186 fps; Polish Dungeon Siege II 194 -> 268 fps. English was not affected. Thanks to
  Bati for the report.
- **Kalrathia, the rebellion quest (Act 3): a safeguard for Morden that stay green** (`[Fixes] FixRebellionMorden=1`). Players report that two of the
  Morden stay friendly and cannot be killed, so the count never reaches 29 and "Clear the Morden" cannot be finished. While that task is active and the
  count is 23 or more, a Morden that stays neutral next to your party for 20 seconds gets the game's own switch sent again, and a count that is already
  past 29 (old saves) finishes the task the way the last kill does. Nothing changes in a game that works. The original bug was not reproduced in our
  tests (the safeguard was tested with forced neutral Morden in single player); not tested in multiplayer.
- **Known (fixed in 1.5.7):** with ambient occlusion on (the default since 1.5.3), some players saw a dark smudge on bright ground around
  characters; 1.5.7 changes the SSAO defaults to remove it.

**1.5.5: a bigger Storage Vault, save files that no longer grow, a crash fix for saving, and full-size inventories for 4 to 6 heroes.**
- **The Storage Vault has pages** (new setting `[Fixes] StashPages`, default `9`, up to `20`; `1` = the game's single page). Arrows and
  "Page N of M" sit on the vault window, in the game's own look. The game loads at most 255 items into the vault and silently drops the
  rest, which is how older stash mods lost items, so only the page you are looking at holds real items: the other pages are kept in your
  save file (in its journal) and come back when you turn to them, with no 255-item limit across pages. Page 1 is always the real vault,
  so a game without the plugin still shows page 1 and keeps the other pages untouched in the save; with the plugin back they return.
  **Single player only for now:** in a multiplayer game (hosting, joining, or Party Mode alone) the vault shows page 1, exactly like the
  unmodified game, and your other pages wait in the save until you play single player again. Tested in Dungeon Siege II and Broken World
  (single player: pages, saving, restarting, more than 255 items in total; multiplayer: the single page on host and joiner, other pages
  untouched). A single page can still hold more than 255 items if it is filled with spell books full of spells; the game itself has the
  same limit. Suggested by Finoderi; the older Uberstash and Storage Vault mods found the 255-item limit first.
- **Save files no longer grow at every load** (`[Fixes] FixSaveStringGrowth=1`). Since the original release, every text the game reads
  from a save came back one character longer and was written out again, so each load and save added a byte per text to your party file,
  for ever. The premade Broken World heroes on the game disc already carry up to 23 extra bytes per quest-journal entry. Texts now keep
  their stored length, and the quest journal of an old save loses its padding at the next save (a premade Broken World hero's journal
  shrinks by about half). Tested in single player in both games and in multiplayer with the fix on one side only, both ways.
- **Fixed: a crash ("Exception Detected") when the game saves** and something else holds the hero's radar (minimap) file: antivirus or
  cloud-sync software, a second game on the same save folder, or a read-only leftover (`[Fixes] SafeRadarSave=1`). The party is saved
  and the radar file keeps its previous version until a save succeeds again. Tested in Broken World multiplayer and Dungeon Siege II
  single player; not in a Dungeon Siege II multiplayer game.
- **Open All (V) with 4 to 6 heroes shows the full-size inventory panels** of one to three heroes, spread across the screen, when the
  interface is wide enough (`[Display] WideInventories=1`; about 1000 pixels of layout for 4 heroes, 1250 for 6, after `HudScale`: 1080p
  and 1440p with `HudScale=auto`, ultrawide). Narrower interfaces keep the game's compact view. Not tested in multiplayer.

**1.5.4 was a hotfix for 1.5.3:** it removed two experimental settings sections (`[Online]` and `Dedicated` / `DedicatedFps` in
`[Multiplayer]`) that 1.5.3 had written into `DS2Revival.ini`, once, and only while they still held the values 1.5.3 wrote.

**1.5.3: a mouse pointer that grows with the interface, the original Village font for body text, ambient occlusion on by default, a crash fix for heroes made with other game data, and more fixes.**
- **The mouse pointer keeps its size next to the interface** (new setting `[Display] CursorScale`, default `auto`). The game draws its pointer 32 pixels big
  whatever the screen, so at 1440p it looked small and at 4K tiny beside the enlarged interface. Now the pointer is enlarged by the whole number nearest to the
  interface scale (the `HudScale` in the world, the menus' own enlargement in the main menu; 1080p, 1440p and 2160p give 2, 2 and 3) with crisp pixels, and the tip stays
  exactly where the mouse is. `1` keeps the game's own pointer; `2`, `3` and `4` force a size. With `Mode=window` and `Mode=off` the interface is not enlarged, so `auto`
  leaves the pointer alone there. The RTX Remix profile uses the same code.
- **Ambient occlusion (SSAO) is on by default, stronger, and keeps working after a teleport.** Corners, the foot of walls and the ground under
  overhangs get soft shading (`[Graphics] SSAO=on`, `SSAORadius=2.5`, `SSAOIntensity=4.5`). Until now it was an experimental option, off by default, and
  even when switched on it stopped at the first teleport of a session: the game's screen fade stays switched on (invisible) after a teleport and erased
  the depth that SSAO reads, every frame. That is fixed (fades look the same as before), and the old strength (1.5 / 3.0) was hardly visible. A
  `DS2Revival.ini` from 1.5.2 or older that still has the old values (off, 1.5, 3.0) gets the new ones once at the first start; values you set
  yourself are kept, and `SSAO=off` turns it off again. Cost: nothing measurable on AMD and with DXVK; on NVIDIA cards together with MSAA about half a
  millisecond of processor time per frame at 1080p (measured on an RTX 4070), far below the frame limit. Tested through teleports in the Steam game and
  Broken World, single player and as multiplayer host, and through device resets (alt-tab) and minimise / restore in the Steam game.
- **Body text from the original Village font.** The journal, the Handbook tips and the dialogue are drawn in the game's Village face. With the interface scaled up (`HudScale` above 1, `HudText=ttf`, the default) that text now comes from the original Village TrueType font (by Mark F. Heiman, freeware, in `scripts\fonts\Village`) at your screen's resolution, instead of a sharper upscale of the game's small letters; a letter the font does not have keeps the upscale. New setting `[Display] HudTextVillageFontFile` (empty = the upscale as before). The comments of `HudTextFontFile` and `HudTextFontFile2` now say what each font is for.
- **Quest-log pages and small counts from Sylfaen.** The pages of the quest log (and the Lore and Bestiary page numbers) and the small counts are the game's Slyph face, which was made from Microsoft's Sylfaen, the font that comes with Windows (the original game disc installed it too). With `HudText=ttf` (the default) that text is now drawn from your own copy of Sylfaen at your screen's resolution, fitted into the game's letter cells so layout and sizes do not change. Nothing of Sylfaen is included or copied. New setting `[Display] HudTextSlyphFontFile` (default `sylfaen.ttf`, looked up in the Windows fonts folder; empty or missing, for example on Linux/Proton without it, = the sharper upscale as before; the log says so). With this, no part of the English text is enlarged from the small bitmap letters any more when all three fonts are found. Credits: Sylfaen is by Microsoft.
- The Cinzel font (the open-licence stand-in for Ringbearer of `HudText=ofl`) is no longer included in `scripts\fonts`, and `HudTextFontFile2` and `HudText=ofl` are no longer listed in `DS2Revival.ini`; `HudText=ttf` (Ringbearer and Village shipped, Sylfaen from Windows) is what ships.
- **A single-player hero made with other game data no longer crashes the Steam game.** Heroes from another install or a mod are listed because of `[BrokenWorld] AcceptAnySaveSinglePlayer=1` (the default). If such a hero carried items that your game does not have, the game crashed at the main menu, about 12 seconds after the start, and again on Continue. Now that hero gets no 3D figure, the hero screen leaves it out, and Continue shows the game's own message box ("This hero was made with other game data and uses items this game does not have, so it cannot be loaded.") instead of loading it. Heroes whose game data merely differs, without missing items, load as before. Single player on the Steam game only (the Broken World exe did not crash on it). Tested with heroes made from a test hero by renaming two items to ones the game does not have (main menu, Continue, hero screen); not tested with a hero from a real mod, with Next / Start on the hero screen, or in multiplayer.
- **Two small fixes of the base game, both on by default** (`[Fixes] FixMaxBuffsMessage=1`, `FastCpuProbe=1`). The message "<name> cannot retain any more buffs / debuffs" looked at the caster instead of the target: it was missing when the target was full and appeared when only the caster was full. It now checks the target, in the Steam game and Broken World; the refusal and the limits are unchanged, only your own screen is affected, and the game's content id is the same with the fix on or off, so players with and without it can join each other. Tested with buffs; the debuff message uses the same code but was not tried. And the start-up speed measurement, which kept one processor core busy for a full second at every start, now takes a tenth of a second and reports the same speed (within 0.1% in our test); the start to the main menu was about a second quicker (12.4 s against 13.3 s on average, within the scatter of the runs). Steam game only.
- **Broken World from the retail disc:** the plugin no longer ends the game. The disc's own `DungeonSiege2.exe` (SecuROM still active) used to be closed within 3 seconds of the start by the plugin's speed fix. On that exe it now only provides the install paths and leaves its other Broken World fixes off, and the game reaches the main menu and stays running. Most players use the common no-CD exe, where nothing changes. Only the start to the main menu was tested on the disc exe, not a game.
- Thanks to Amlidos' Dungeon Siege II Remastered, which found the crash and the two small fixes first.

**1.5.2: sharp text in translated games, and two fixes.**
- **Polish, Czech, Hungarian, Russian and other translated games: the interface text is sharp again, now at your screen's full resolution.** These games
  (the ones with a `Language.dll`) draw their text themselves as a small picture of each line. Since 1.5.0 the interface is drawn straight onto the screen
  (`HudRender=native`), and that small picture was stretched with a soft filter, so the text looked blurry with the interface scaled up. Now each line is drawn
  again with the game's own font at the screen's resolution, with the same weight, outline and place as the game's; layout and sizes do not change. New setting
  `[Display] HudTextLocalized`: `hd` (the default), `sharp` (the small picture enlarged with crisp edges, the look of 1.4.2) or `game` (the soft look of 1.5.0).
  English and the western languages are not affected. Thanks to Bati for the report. Tested in Polish Broken World at 1.5x and 2x (inventory, pause menu,
  item labels) and the Polish Steam game.
- The dark backdrop behind the pause, defeat, teleport and message-box menus covers the whole screen at any size and `HudScale` (in Broken World it stopped
  short of the edges).
- Online login: a game whose registry key holds only patched placeholder data no longer stops at "Could not find a valid CDKey" (base game), and Broken World
  no longer sends an all-zero key. Genuine retail keys are still used as they are.

**1.5.1 was a hotfix for 1.5.0:** with the interface scaled up (`HudScale` above 1: by default on any screen from about 1080p up) the journal's **Map** tab
and the inventory's **View** were drawn too small in the top-left corner of their windows, in borderless and exclusive fullscreen. Thanks to Finoderi, who found it
and tracked it to the settings file. 1.5.0 draws the interface straight onto the screen (`HudRender=native`, the new default), and these two windows draw their picture
into a small area of their own that was not enlarged with the rest. That area and its depth clear are now enlarged too, so the map fills the parchment and your hero
stands in the View panel again. Older test builds showed the same fault when they read `HudRender=native` from a newer `DS2Revival.ini`. Tested in single player on
Broken World at 2x and on the Steam game at 1.5x. Everything below is what 1.5.0 brought.

**1.5.0: the long-session fix for translated games, crisp interface text, a smoother borderless window, and the fixes of 1.4.3 that was never released.**
What changed since 1.4.2:

- **Polish, Russian, Czech and other translated games: no more slowdown while you play** (`[Fixes] TextIndex=1`, `TextListLimit=400`, both on by default). Thanks to Bati, who found
  the slowdown and helped to pin it down. These games draw their text with the game's own TrueType path, which keeps a list of every string it has drawn and searches it from
  the start for each new one; the list only grows. In our Polish Broken World test (a conversation replayed again and again) the frame rate fell from 236 to 73 as the list
  grew to 10,000 strings; with the fix the list stays at a few hundred strings and the frame time stays flat (measured on a 3440x1440 AMD PC and on an NVIDIA RTX 4070 PC).
  Four 62-minute Polish Broken World sessions with real kills and loot (left on the ground or picked up) showed no frame-rate decline that depends on loot. We have not shown that
  this explains every slowdown a player has seen: if your game still gets slower over hours, send `scripts\logs\DS2Revival.log` (it now has a line a minute, see below).
  Also in this group: item labels are no longer redrawn over and over (`TextCacheKeep`, `TextMeasureCache`).
- **Crisp interface text when the interface is scaled up** (`HudScale` above 1): headings and labels from the original Ringbearer TrueType font at your screen's full resolution, body text with a sharper upscale; the interface is drawn straight onto the screen (`[Display] HudText=ttf`, `HudRender=native`). The power bar's orbs are laid out again after the world loads. Fonts in `scripts\fonts`: Ringbearer by Pete Klassen (free, with its complete original archive), Cinzel by Natanael Gama (SIL Open Font License). Games that draw their text with TrueType themselves (Polish and the like) keep the game's text, enlarged as before.
- **Smoother borderless and window mode on Windows** (`[Display] FlipModel=1`): the game draws with Direct3D 9Ex and the flip presentation model, so Windows can show a monitor-sized window directly like exclusive fullscreen. It is not used under DXVK, Wine / Proton, with a `d3d9.dll` from another program in the game folder, with the RTX Remix profile or in `Mode=fullscreen` / `Mode=off`; the log says why. One Direct3D device is kept for the whole session with it (`ReuseDevice`). If Windows refuses the flip device the plugin turns the flip model off for the session and the game's normal device is used (the log says so).
- `Mode=fullscreen`: the pointer no longer runs to a corner, 32-bit colour is requested (no 16-bit modes on current drivers), `MaxFps=0` turns vsync off, leaving to the menu no longer fails with a lost device, and a reset that keeps failing gives up after 10 seconds.
- Shift, Ctrl or Alt no longer stay "held" in the game after Alt+Tab (the camera wheel stopped working with one stuck).
- Broken World: the speed fix works without a Steam `DungeonSiege2.exe` next to it (it is rebuilt from the Broken World exe's own copies; the log says where the bytes came from); the crossover master code (`CrossKey`) is kept on Steam, so the codes from dsii.uk/crossover work; new `[BrokenWorld] CrossoverShop` (0 = off, the default; 1 = the two armors, 2 = all ten) offers the crossover-code items at Kerth without a code, host only.
- The news banner shows only on the menu.
- Window mode: no "resolution higher than your desktop" box in `Mode=window` / `Mode=off`; under Linux / Proton resizing and maximizing keep the picture, the menu keeps its shape, and the minimap filter works.
- **A line a minute in the log** (`[Logging] SessionLog=1`): frames per second, the slowest frames, memory, threads and the text list. A report of "it gets slower after hours" then arrives with numbers. An opt-in profiler (`[Fixes] Profile=1`, off by default) is for bug reports when we ask for it.
- Fewer antivirus false positives: every plugin has a version resource, `Firewall setup.cmd` and `firewall-setup.ps1` are no longer in the zip (Windows asks to allow the game when you first host), and Broken World loads the plugins through `Broken World\version.ini`: the old `DS2Revival.asi` there is renamed to `.old` when the game starts through the Steam exe.
- On the website (not in the zip): a page for every item and every creature (`/items`, `/bestiary`) with where it drops, `/ini` (edit your settings file in the browser), `/crossover` (codes for Broken World's crossover items) and `/decomp` (how far the decompilation is).

**Default changes in 1.5.0.** These settings are on by default now. A `DS2Revival.ini` from 1.4.2 or earlier gets them once at the first start; a value you set yourself is kept.
- Crisp text: `[Display] HudText=ttf` and `HudRender=native`. To turn it off: `HudText=game` (the game's own text) and `HudRender=layer` (the interface as in 1.4.2).
- Flip model: `[Display] FlipModel=1`. To turn it off: `FlipModel=0`.
- Translated games: `[Fixes] TextIndex=1` and `TextListLimit=400` (strings not drawn for 120 seconds are freed and drawn again when needed). To turn it off: `TextIndex=0` and `TextListLimit=0`.
- `[Logging] SessionLog=1` writes the one line a minute.

**Known limits.** The flip model and the freed-string list were tested on Windows with Direct3D 9, in English and in a Polish test setup, on the Steam game and Broken World; they are new in a release. If something looks wrong, the three switches above bring back the 1.4.2 behaviour, and `DS2Revival.log` helps us. Tooltips with the pointer over an item and item names lying on the ground were not part of the text tests.

**Credits.** Bati: the Polish and translated-text slowdown. Finoderi: testing and detailed reports (Linux / Proton windows, Broken World saves, the pointer in fullscreen). ThirteenAG (Ultimate ASI Loader), the SMAA authors, Pete Klassen (Ringbearer), Mark F. Heiman (Village), SiegeTheDay and the Dungeon Siege modding community whose mods showed how some problems were fixed. The full list of third-party parts is `THIRD-PARTY-NOTICES.txt` in the zip.

**1.4.2: more frames per second, and SSAO together with anti-aliasing.**
- **6-15% more frames per second** (measured on an NVIDIA PC with Windows' own Direct3D 9: +6% on Greilyn Beach,
  +11% in the Act 1 town; similar on an AMD PC with DXVK). Three costs in every frame are gone: the game read one setting
  from the Windows registry for every party member in every frame (now kept for a second, `[Fixes] ConfigReadCache=1`); two of our
  plugins re-installed each other's Direct3D hooks in every frame; and our hook checks asked Windows about memory every frame
  (now cached). Found with a new function-level profiler of the game's main thread.
- **SSAO works with MSAA.** The experimental ambient occlusion (`[Graphics] SSAO=on`, still off by default) used to switch itself off
  with multisampling, which is part of the default anti-aliasing. It now gets a single-sampled depth: resolved by the driver on AMD
  and DXVK, or drawn a second time on NVIDIA (about 0.5 ms per frame at 1080p).

**1.4.1 was a hotfix for 1.4.0:** Broken World could crash right after the opening cutscene of a new game when the game ran in
exclusive fullscreen (`Mode=fullscreen` or `Mode=off`) with DXVK (`d3d9.dll` from DXVK in the game folder; every Linux / Steam Deck
player has it through Proton). The game window's message handlers ended up calling each other in a circle until the game ran out
of stack. DXVK's window handling loses track of the window when the game replaces its fullscreen device, and photo mode's key
handler (since 1.4.0 attached too late) or another program's handler closed the circle; we reproduced it without our display plugin
too. Photo mode now attaches when the window is created, and with DXVK in exclusive fullscreen the plugin keeps one Direct3D
device and resets it instead of letting the game replace it (`ReuseDevice`, switched on by itself in that case). Borderless, the
default, was not affected. Everything below is what 1.4 brought.

**1.4 brought wider menus, a Broken World that runs about 1.5 times faster, a steady minimap, a real exclusive-fullscreen mode (`Mode=fullscreen`), and fixes for "alive but dead", the T-posed first frame and window freezes.**

## Picture and display
- **Wider menus** (`[Display] WideMenus=1`, on by default). Dungeon Siege II's menus used to be a 4:3 picture with bars. Now the
  menu shows the game's real 3D scene wider, up to 16:9, with the empty sky filled in; beyond that, blurred bars. Broken World's
  menu is one flat 4:3 picture, so it keeps its shape with the new blurred bars at the sides.
  `WideMenus=0` brings back the plain 4:3 menu.
- **Blurred bars instead of black ones** (`[Display] MenuBars=blur`, the new default; `black`, `blurlight` and `mirror` can be
  chosen). The bars beside a menu show a dark, strongly blurred copy of the menu and move with it.
- **A steadier minimap.** The round corner map used to shimmer when the camera turned, and at 1.5x and 2x scale it showed a row
  pattern and blocks, because it was drawn small and then enlarged with the rest of the interface. It is now drawn at your
  screen's real resolution (`[Display] RadarNative=1`). In our test the row pattern is gone and the crawl of the thin lines
  fell from 9.1 (unmodified game) to 2.3-3.9; `RadarFilter=smooth` is the soft, steady default and `point` the game's own
  crisp look. Clicks on the map and its buttons were checked at 1.5x and 2x, in Dungeon Siege II and Broken World. No change at
  `HudScale=1`.
- **No T-posed frame after loading** (`[Fixes] HideFirstWorldFrame=1`). The unmodified game draws the first frame of the world
  before it has played the first animation, so for one frame every character stands with its arms spread. On a fast PC that
  lasts a few milliseconds and nobody sees it; on Linux / DXVK with an empty shader cache (after a driver update or a restart)
  it stayed on screen for about 0.4 seconds, longer on slower drivers. That frame is no longer shown: the loading screen
  stays up one frame longer instead. This is the base game's behaviour, not something the plugins started.
- **`Mode=off` and `Mode=window`.** `Mode=off` (the game's own display handling) never turned DS2 Revival off, only the window
  management; this version makes that clearer and fixes two things found while testing a report: an explicit `Resolution=`
  is now honoured in `Mode=off` (it was ignored, and Broken World's world started at 800x600), and in `Mode=window` under
  Wine / Proton the interface is resized to the screen when the game leaves it at the menu size. Under Wine the exclusive-pointer
  fix stays off (the Windows 10 pointer problem does not exist there). On Linux we recommend the default `Mode=borderless` or
  `Mode=off`, not `Mode=window`. Three reports from that tester could not be reproduced and are listed in the FAQ.
- **`Mode=fullscreen`: the game's own exclusive fullscreen at your screen's size, whatever the Steam launch option says.** Until now
  you got exclusive fullscreen only with `Mode=off` and the Steam launch option set to the original method; with "For modern
  setups" (`fullscreen=false`) the game opened a small window. `[Display] Mode=fullscreen` always switches the display to
  `Resolution` (default `desktop` = your monitor's native size) and gives the game the screen: the interface scale (`HudScale`),
  the native minimap, anti-aliasing and the exclusive-fullscreen pointer work there; the menus run at 800x600 / 1024x768 as in the
  unmodified game (the wide menus and bars are borderless-only). Measured on a 3440x1440 165 Hz Radeon RX 7900 XTX PC (Steam single
  player, the same spot, uncapped): fullscreen 391 frames/s, every one shown, Windows reports "Independent Flip", the slowest 1%
  of frames at 335 frames/s; the same spot in the default borderless window 269 presented, 157 shown, "Composed", slowest 1% 70.
- **Why borderless is not as smooth as fullscreen (and what costs frames).** Dungeon Siege II hands its frames to Windows the old
  Direct3D 9 way (a "copy" swap chain). In a window Windows has to compose that: the desktop compositor copies every frame, shows at
  most one per screen refresh and now and then misses one (a hitch about every 20 frames at 165 Hz); the game's own fullscreen
  bypasses that. Modern games use the "flip" model, which Windows can put on the screen directly even in a borderless window, so
  they do not have this problem; for Direct3D 9 that needs Direct3D 9Ex, which we are working on. None of it is our code (about
  0.05 ms of the frame). Separately, a wide screen shows more of the world than a 4:3 one (`[Camera] FOV=auto`),
  which is about twice the draw calls and so a lower frame rate in every mode; `FOV=game` brings back the original view and speed.
  Pick borderless for convenience (alt-tab, overlays, second monitor), `Mode=fullscreen` for the best frame rate and smoothness.
- **No more freezes when the window is moved or resized, or the display changes.** The game waited without a limit for Direct3D to
  report that the device was usable again; while the device stayed lost (a display change, an overlay or another program taking
  the screen) that wait never ended inside the window procedure and Windows showed "not responding" (we reproduced it with a
  simulated lost device). The wait is now capped at 3 seconds and the game
  carries on (the log says how long the device was lost). In `Mode=window` and `Mode=off`, dragging the window's edge used to rebuild
  the whole renderer for every pixel of movement (about a second each); now it is rebuilt once when you let go
  (`[Display] SmoothResize=1`). In our test 20 size changes became one rebuild. Moving a window between monitors never froze in our
  tests; a real mouse drag was not run.
- **Broken World's menu keeps its 4:3 shape** with the new blurred bars at the sides (`[Display] WideMenusBackdrop=bars`, the
  default); Dungeon Siege II's menu is widened as before.
- **Experimental SSAO hardening.** A bar at the fog border seen with SSAO on could not be reproduced, but empty pixels (sky,
  far plane) no longer count as occluders and the shading fades out into the fog. SSAO is still off by default.

## Broken World
- **About 1.5 times the frame rate, from the copy protection no longer running** (`[BrokenWorld] BindSlots=1`, on by default).
  Broken World's 2006 copy protection sends about 2,450 of the game's calls through a table it fills in as it goes, and one
  small, very busy function runs inside its virtual machine. On start-up the plugin now fills in that table in memory and
  rebuilds that one function from your own Steam `DungeonSiege2.exe` (v2.3, which must be where the plugin finds it); no game
  code or file is shipped or changed. Measured on a PC where Windows runs its hypervisor, three Broken World campaign spots,
  uncapped: 292 / 284 / 174 fps at 3840x2160 against 191 / 177 / 130 with v1.3's fix and 35 / 33 / 30 with none; the protection's
  share of the busiest thread fell from 21-32% to under 1%. The 1920x1080 rates are the same (the main thread, not the graphics
  card, is the limit). With a frame cap (75 or 120) both versions hold the cap; the gain is spare time per frame. Not measured:
  a PC without the hypervisor. Steam heroes still import, and a loopback multiplayer game and a 20-minute soak ran clean. If the
  binding cannot be applied (another exe, no Steam v2.3 exe found), the log says so and v1.3's `FastCpuid` does the job as before.
- **Fewer Direct3D devices alive at once.** A report of a crash on Continue after a long multiplayer game showed old Direct3D
  devices piling up (each keeps a lot of the 32-bit game's memory). Our plugins were not the ones keeping them, but they did hold
  the old device for a moment after the new one existed; that is fixed. The crash itself was not reproduced. For a case where
  something outside the game (an overlay) keeps the old devices alive, there is an experimental `[Display] ReuseDevice=1`
  (default 0): one device for the whole session. The log now has one line per device with the thread count and free memory, so a
  report can show whether devices pile up.

## Fixes
- **"Alive but dead".** When the last conscious hero fell but a level-up (experience arriving just after the killing blow)
  stood them up again, the game still showed "Defeat / Respawn" and sent the party back to the start with 25% of its gold
  gone. Now the pending defeat is cancelled and you play on: no respawn, no gold loss (`[Fixes] LevelUpRevive=1`). Single
  player only. A real defeat is unchanged. Checked in Dungeon Siege II and Broken World; the multiplayer case is left alone.

## Settings and logs
- **One log per game start.** All plugins now write one file, `scripts\logs\DS2Revival.log` (`DS2Revival.bw.log` for Broken
  World), each line tagged with the plugin's name; the last three runs are kept. The old per-plugin logs are removed once.
- **Quiet by default** (`[Logging] Detail=0`): about 36 lines per session instead of 148, with what helps to find a problem.
  `Detail=1` adds every patch address and the fine detail; only for bug reports when we ask. Please send `DS2Revival.log`
  (and `.bw.log`) with a report.
- **Comments in `DS2Revival.ini` are kept current.** Explanatory comments of an older file are replaced once by the current text
  when they are text we shipped; your own or edited comments, commented-out settings, your values and your own keys stay. Nothing
  is rewritten when nothing differs. The `[Settings] Version` line becomes 3.

## If Windows blocks the plugins
The plugins are not code-signed. On Windows 11 with **Smart App Control** on, a newly released unsigned file can be refused
until Windows has seen it often enough to trust it. The game then starts without the plugins: no Multiplayer button, no
`scripts\logs\DS2Revival.log`. The FAQ explains what to check and what the options are.

## Website
- The FAQ answers the new questions: logs, `Mode=off` and `Mode=window`, the T-pose, the menus and Smart App Control. The
  roadmap marks "alive but dead" as fixed.

Earlier notes: v1.3.0 (4x MSAA + SMAA by default, the pointer in exclusive fullscreen, a message when game versions differ,
editions' saves recognised): {repo_url}/releases/tag/v1.3.0. v1.2.2 (the settings file next to `DungeonSiege2.exe`, logs in
`scripts\logs`): {repo_url}/releases/tag/v1.2.2. Everything new in v1.2.0 (no DirectPlay install, DS2Graphics, a 720p-sized
interface everywhere, photo mode, one settings file, Broken World fixes and more): {repo_url}/releases/tag/v1.2.0

Roadmap: https://dsii.uk/roadmap. Questions or problems: contact@dsii.uk.
