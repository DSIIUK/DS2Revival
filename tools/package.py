"""Build DS2Revival.zip and DS2Revival-HD.zip with SHA-256 sidecars. Players unzip core into
the folder with DungeonSiege2.exe (drag and drop; also to update, replacing files) and delete files to turn things off.

usage:
  python -I tools/package.py                         build both packages in dist/
  python -I tools/package.py --with-controller       same plus an opt-in 'Optional - controller' folder (not installed)
  python -I tools/package.py --install "E:\\...\\Dungeon Siege 2"
                                                     developer tool: copy only the core files to a game folder

The zip holds version.dll (Ultimate ASI Loader) and the plugins in scripts\\ (each works on its own; deleting one turns it
off), a "Broken World" folder with version.dll and version.ini (mods/common/bw_version.ini: its LoadExtraPlugins line makes the
ASI loader load the main scripts folder's plugins into the Broken World process - one set of plugins for both games, no plugin
file of its own; harmless without the expansion: DS2BrokenWorld starts Broken World only when Broken World\\DungeonSiege2.exe
exists), a readme. It does NOT hold DS2Revival.ini: a
drag-and-drop update would overwrite the player's settings. The plugins create DS2Revival.ini next to DungeonSiege2.exe on their first start
from the default text compiled into them (mods/common/DS2Revival.ini is the one source; mods/build.py generates a header
from it), move the values of older per-plugin inis (DS2Multiplayer.ini, ...) into it and rename those to .old, and add the
settings a later version brings (mods/common/settings_file.h; tools/test_settings_ini.py tests it).
The plugins in the zip are those in mods/build.py RELEASE. --install never touches game files; it refuses to overwrite a
version.dll that is not the ASI loader. (Finer glow is done in memory by DS2Graphics; no data mod is written.)
"""
if __name__ == '__main__' and {'-h', '--help'} & {*__import__('sys').argv[1:]}: print(__doc__); raise SystemExit
import importlib.util, os, shutil, sys, zipfile
from pathlib import Path

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from pack_layout import ARCHIVES, HD_MODS, MOD_PACKS, PACK_FILES, checksum_line, hd_files, sha256


ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIST = os.path.join(ROOT, 'dist', 'DS2Revival')
LOADER = os.path.join(ROOT, 'build', 'asiloader', 'dinput8.dll')   # Ultimate ASI Loader (x86)
MODS = os.path.join(ROOT, 'build', 'mods')


def release_plugins():
    """The plugins of the release: mods/build.py RELEASE (one list, so a plugin ships as soon as it is in it)."""
    spec = importlib.util.spec_from_file_location('ds2_mods_build', os.path.join(ROOT, 'mods', 'build.py'))
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return list(mod.RELEASE)


PLUGINS = release_plugins()
BW_FOLDER = 'Broken World'
BW_INI = os.path.join(ROOT, 'mods', 'common', 'bw_version.ini')   # ships as "Broken World\version.ini" (the loader's settings)
README_NAME = 'DS2Revival README.txt'   # not README.txt: extracted into the game folder it must not replace a file of the game

README = r"""DS2 Revival for Dungeon Siege II (Steam v2.3)
=============================================

Install or update
-----------------
1. Close the game. In Steam, right-click Dungeon Siege II and choose Manage > Browse local files.
2. Extract the contents of DS2Revival.zip here. Check that version.dll sits beside DungeonSiege2.exe.
3. Start from Steam. Open Options > Revival to check that the plugins loaded.

An update replaces the Revival files. Your settings live in DS2Revival.ini, which the game creates on first launch. Keep that file when updating. If another mod already supplies version.dll or replaces the game executable, check compatibility before copying files.

Linux and Steam Deck
--------------------
In Steam > Properties > Launch Options, enter this line exactly.

WINEDLLOVERRIDES="version=n,b" %command%

Settings and presets
--------------------
Options > Revival in the game has every switch. Nearly all of them apply as soon as you press OK, and the page names the few that need a restart. The first category, Presets, sets everything in one go: Recommended, HD UI, Just multiplayer, Just the Bestiary, Just the fixes, Original look or Best performance. You can also save three presets of your own.

Widescreen menus
----------------
Use borderless mode. Open Options > Revival > Menus, and enable Wide menus and Native menu resolution. The beach and interface now use the full width of the monitor. If you prefer the previous layout, switch Native menu resolution off.

In Broken World, choose Stretched edge or Mirrored picture for Broken World menu backdrop. Side bars preserves the original 4:3 painting.

Party portraits and optional artwork
------------------------------------
The scaled native HUD and the HD hero portraits need no other download. The regenerated companion and pet portraits are in DS2Revival-HD.zip. To draw companion and pet portraits from the 3D models in your game files instead, turn on 3D companion and pet portraits under Options > Revival > HD features.

DS2Revival-HD.zip is a separate, optional download. Its README lists the artwork included in that build. If you use it, extract it beside DungeonSiege2.exe after installing the main ZIP. The game loads the replacement artwork through the Mods folder.

What HD means here
------------------
The goal is the game you remember, one to one in look and feel, only sharper. The artwork in DS2Revival-HD.zip is regenerated at a higher resolution with AI image tools, not upscaled from the old files. The aim is to match the original picture as exactly as possible, 1:1: the same pose, camera angle, shapes and colours, with more detail. Each piece is picked by hand and checked in the game against the original. It is a work in progress, not a full HD remake.

Hero portraits are rendered at the higher resolution. Without DS2Revival-HD.zip, companion and pet portraits do not meet that goal. They are the game's own 64-pixel pictures, enlarged and cleaned up by the plugin.

Playing together
----------------
Open Multiplayer and choose Internet or LAN. For Internet play, create a Revival account or sign in with an existing one. A relay helps players behind routers. Use the same edition and gameplay mods as your party. See https://dsii.uk/install#firewall for help with hosting.

The MMO (early test)
--------------------
One world that is always there, where you see, meet and talk to everybody else who is in it. Open Multiplayer and choose MMO. The game does not connect to it before you do. Your characters in the GameSpy Vault stay as they are, because you play copies of them there. Players of Dungeon Siege II and of Broken World meet in the same world, each with the characters of their own game. To take the button away: Options > Revival > Multiplayer.

Broken World
------------
The expansion is optional. Put your own expansion files in the Broken World folder so that Broken World\DungeonSiege2.exe sits beside its version.ini and version.dll. Launch from Steam. Hold Shift during startup to play the base game. Options > Revival > Broken World sets which game starts and can change to the other one from the main menu. Both editions share the main scripts folder and settings.

Your game
---------
- Options > Revival shows what each setting does and when it takes effect. To reset settings, close the game and rename DS2Revival.ini as a backup.
- Press Insert for photo mode. The Camera settings control zoom, pitch and how far you can see.
- Mods\BestiaryFix corrects missing monster entries. Choose Options > Revival > Bestiary to adjust it.
- Mods\QuestFixes gives companions who join late the skill points of quests they missed. Choose Options > Revival > Game fixes to adjust it.
- Put other mods in separate folders under Mods. Options > Revival > Mods lists them: switch one on or off, change the order, or start once without them. If a mod keeps the game from reaching the main menu, the next start leaves your mods out and opens that list. Holding Ctrl during startup leaves them out too. See https://git.dsii.uk/dsii/DS2Revival for file formats and load order.

Troubleshooting
---------------
If you see no Revival tab, check the folder layout and scripts\logs\DS2Revival.log. Windows can block unsigned plugins. See https://dsii.uk/faq#antivirus for help.

To report a problem, include the game edition, the steps that caused it and the relevant log. Check for personal information before sharing it. Contact contact@dsii.uk.

To remove Revival, close the game and remove only files listed in the original ZIP. Keep your saves, custom mods and any unrelated plugins in scripts. You can leave DS2Revival.ini in place for a future installation.

Guide    https://dsii.uk/install
FAQ      https://dsii.uk/faq
Source   https://git.dsii.uk/dsii/DS2Revival
"""


def copy_crlf(src, folder, name=None):
    """Copy a text file for players with Windows line endings, whatever the checkout's (a Linux CI checkout
    has LF)."""
    data = open(src, 'rb').read().replace(b'\r\n', b'\n').replace(b'\n', b'\r\n')
    with open(os.path.join(folder, name or os.path.basename(src)), 'wb') as f:
        f.write(data)


CONTROLLER_README = """DS2Revival controller support (preview, optional)

Not installed by default. To try it: close the game, then copy DS2Controller.asi and DS2Controller.ini from this folder
into the game's scripts folder. Broken World loads it from there too (Broken World\\version.ini lists it) and reads the same DS2Controller.ini. Start the game from
Steam and use an Xbox, PlayStation (4/5), Switch Pro or other standard pad; with Steam Input choose a Gamepad layout (not
a keyboard/mouse or desktop one), or switch Steam Input off for the game. The button prompts follow the pad you hold and show only
while the pad is in use. Delete DS2Controller.asi to remove it. The pad never steers a mouse pointer: menus use a focus
highlight, the world uses the sticks, A/B/X/Y and the LB/RB/Back wheels. Controls and settings are listed in DS2Controller.ini (the controller keeps its own settings file; it is not part of DS2Revival.ini).
Contains SDL3 (zlib licence), see THIRD-PARTY-NOTICES.txt.
"""


def add_loader_and_plugins(folder, plugins):
    """version.dll and scripts\\<plugins>.asi in folder (the game folder; the Broken World folder gets no plugins)."""
    os.makedirs(folder, exist_ok=True)
    shutil.copy(LOADER, os.path.join(folder, 'version.dll'))
    if plugins:
        os.makedirs(os.path.join(folder, 'scripts'))
    for p in plugins:
        shutil.copy(os.path.join(MODS, p + '.asi'), os.path.join(folder, 'scripts'))


def write_zip(folder):
    archive = Path(str(folder) + '.zip')
    with zipfile.ZipFile(archive, 'w', zipfile.ZIP_DEFLATED) as zf:
        for path in sorted(folder.rglob('*')):
            if path.is_file():
                zf.write(path, path.relative_to(folder).as_posix())
    line = checksum_line(archive)
    Path(str(archive) + '.sha256').write_text(line, encoding='ascii', newline='\n')
    print('built %s (%d bytes) sha256 %s' % (archive, archive.stat().st_size, line.split()[0]))


def build_hd(folder, root):
    entries = hd_files(root)
    if folder.is_dir():
        shutil.rmtree(folder)
    folder.mkdir(parents=True)
    # Leave a valid shared mod descriptor even before the first art release.
    games = {'both'} | {name.split('/', 1)[0] for name in entries}
    for game in sorted(games):
        mod = folder / 'Mods' / HD_MODS[game]
        mod.mkdir(parents=True)
        (mod / 'modinfo.ini').write_text('[Mod]\nGames=%s\n' % game, encoding='ascii', newline='\r\n')
    for name in entries:
        game, path = name.split('/', 1)
        dst = folder / 'Mods' / HD_MODS[game] / path
        dst.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(Path(root) / 'mods' / 'hd' / name, dst)
    status = ('\n'.join(entries) if entries else
              'No replacement artwork in this build. You can skip this download.')
    instructions = """DS2Revival HD | optional artwork

The goal is the game you remember, one to one in look and feel, only sharper.
This artwork is regenerated at a higher resolution with AI image tools, not upscaled from the old files.
The aim is to match the original picture as exactly as possible, 1:1: the same pose, camera angle, shapes and colours, with more detail.
Each piece is picked by hand and checked in the game against the original.
It is a work in progress, not a full HD remake.

%d replacement files
%s

Install DS2Revival.zip first. Close the game and extract this ZIP into the same folder as DungeonSiege2.exe.
The companion and pet portraits appear at once when the interface is scaled up (HudScale above 1). ModelPortraits=1 shows the 3D models instead.
To switch every HD feature on or off at once, use All HD features under Options > Revival > HD features (HdFeatures in [Display]).
The side panels fill the space beside the original 4:3 picture of Broken World's main menu, which stays as it was.
The panels also appear at once, in borderless mode. Both games' menus then use the full width of the screen. To turn them off, use HD menu panels on the same page (HdMenuPanels=0 in [Display]).
Enable the mod loader and loose files. Broken World also needs BaseGameMods enabled.
Two dragons are carved into the wall beside the original loading picture. They are new, in the colour and light of that picture, which stays as it was. To turn them off, use Loading screen dragons on the same page (LoadingDragons=0 in [Display]).
To update or remove the pack, close the game and remove only the following folders from Mods before restarting.
%s
Keep your other mods and DS2Revival.ini. The game then shows its own companion and pet portraits again, enlarged.
""" % (len(entries), status, '\n'.join(HD_MODS[g] for g in sorted(games)))
    (folder / 'DS2Revival-HD README.txt').write_text(instructions, encoding='utf-8', newline='\r\n')
    print('HD artwork files:', len(entries))


def build(with_controller=False):
    if os.path.isdir(DIST):
        shutil.rmtree(DIST)
    os.makedirs(DIST)
    add_loader_and_plugins(DIST, PLUGINS)                         # the game folder: version.dll + scripts\*.asi
    # Broken World: the loader and its version.ini (LoadExtraPlugins), which loads the main folder's plugins into the Broken World process
    add_loader_and_plugins(os.path.join(DIST, BW_FOLDER), [])
    copy_crlf(BW_INI, os.path.join(DIST, BW_FOLDER), 'version.ini')
    with open(os.path.join(DIST, README_NAME), 'w', newline='\r\n') as f:
        f.write(README)
    copy_crlf(os.path.join(ROOT, 'tools', 'third_party', 'THIRD-PARTY-NOTICES.txt'), DIST)
    # Mods\BestiaryFix: datapatch.txt + modinfo.ini only (no game data; DS2ModLoader builds the edited copies at start-up)
    for pack, source in MOD_PACKS.items():
        os.makedirs(os.path.join(DIST, 'Mods', pack))
        for n in PACK_FILES:
            copy_crlf(os.path.join(ROOT, 'mods', source, n), os.path.join(DIST, 'Mods', pack))
    # The fonts of [Display] HudText (scripts\\fonts): Ringbearer with the complete contents of its original archive (its
    # licence allows free distribution only that way), Village (freeware, Mark F. Heiman) with its author's read-me.
    # Cinzel (mods/hud/fonts/Cinzel) is kept private by the owner's decision of 2026-11-03: not in the zip, not in the public export.
    for face in ('Ringbearer', 'Village'):
        shutil.copytree(os.path.join(ROOT, 'mods', 'hud', 'fonts', face), os.path.join(DIST, 'scripts', 'fonts', face))
    if with_controller:   # opt-in preview: a folder beside scripts\, never loaded until the player copies it in
        opt = os.path.join(DIST, 'Optional - controller')
        os.makedirs(opt)
        shutil.copy(os.path.join(MODS, 'DS2Controller.asi'), opt)
        copy_crlf(os.path.join(ROOT, 'mods', 'controller', 'DS2Controller.ini'), opt)
        with open(os.path.join(opt, 'README.txt'), 'w', newline='\r\n') as f:
            f.write(CONTROLLER_README)
    hd = Path(DIST).with_name(Path(ARCHIVES[1]).stem)
    build_hd(hd, ROOT)
    write_zip(Path(DIST))
    write_zip(hd)


def ours(folder):
    vd = os.path.join(folder, 'version.dll')
    return not os.path.exists(vd) or sha256(vd) == sha256(os.path.join(DIST, 'version.dll'))


def install(game):
    """What extracting the zip into the game folder does (a developer tool: players unzip it themselves). The
    Broken World part only where Broken World's exe is, so that a test folder does not gain one."""
    if not os.path.isfile(os.path.join(game, 'DungeonSiege2.exe')):
        sys.exit('no DungeonSiege2.exe in %s' % game)
    if not ours(game):
        sys.exit('%s exists and is not our ASI loader - not overwriting' % os.path.join(game, 'version.dll'))
    skip_bw = not os.path.isfile(os.path.join(game, BW_FOLDER, 'DungeonSiege2.exe'))
    if not skip_bw and not ours(os.path.join(game, BW_FOLDER)):
        print('note: %s is not our ASI loader - Broken World left alone' % os.path.join(game, BW_FOLDER, 'version.dll'))
        skip_bw = True
    for base, dirs, files in os.walk(DIST):
        rel = os.path.relpath(base, DIST)
        if rel == BW_FOLDER or rel.startswith(BW_FOLDER + os.sep):
            if skip_bw:
                continue
        dst = game if rel == '.' else os.path.join(game, rel)
        os.makedirs(dst, exist_ok=True)
        for n in files:
            shutil.copy(os.path.join(base, n), os.path.join(dst, n))
    print('copied the package into', game, '(DS2Revival.ini is created by the plugins at the first start)')


if __name__ == '__main__':
    a = sys.argv[1:]
    build('--with-controller' in a)
    if '--install' in a:
        try:
            install(a[a.index('--install') + 1])
        except PermissionError as e:
            sys.exit('cannot replace %s - close the game (and Broken World) and try again' % e.filename)
