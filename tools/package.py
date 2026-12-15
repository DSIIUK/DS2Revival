"""Build the player package (dist/DS2Revival + dist/DS2Revival.zip). Players never run an installer: they unzip it into
the folder with DungeonSiege2.exe (drag and drop; also to update, replacing files) and delete files to turn things off.

usage:
  python -I tools/package.py                         build dist/DS2Revival (+ .zip)
  python -I tools/package.py --with-controller       same plus an opt-in 'Optional - controller' folder (not installed)
  python -I tools/package.py --install "E:\\...\\Dungeon Siege 2"
                                                     developer tool: copy what the zip holds into a game folder, as
                                                     extracting the zip there would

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
import hashlib, importlib.util, os, shutil, sys, zipfile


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
MOD_PACKS = ['BestiaryFix']   # mods/modloader/packs/<name>/* ships as Mods\<name>\* (loaded by DS2ModLoader like a player's own mod)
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

Widescreen menus
----------------
Use borderless mode. Open Options > Revival > Menus, enable Wide menus and Native menu resolution, then restart. The beach and interface now use the full width of the monitor. If you prefer the previous layout, switch Native menu resolution off.

In Broken World, choose Stretched edge or Mirrored picture for Broken World menu backdrop. Side bars preserves the original 4:3 painting.

Playing together
----------------
Open Multiplayer and choose Internet or LAN. For Internet play, create a Revival account or sign in with an existing one. A relay helps players behind routers. Use the same edition and gameplay mods as your party. See https://dsii.uk/hosting for hosting help.

Broken World
------------
The expansion is optional. Put your own expansion files in the Broken World folder so that Broken World\DungeonSiege2.exe sits beside its version.ini and version.dll. Launch from Steam. Hold Shift during startup to play the base game. Both editions share the main scripts folder and settings.

Your game
---------
- Options > Revival shows what each setting does and when it takes effect. To reset settings, close the game and rename DS2Revival.ini as a backup.
- Press Insert for photo mode. The Camera settings control zoom, pitch and how far you can see.
- Mods\BestiaryFix corrects missing monster entries. Choose Options > Revival > Bestiary to adjust it.
- Put other mods in separate folders under Mods. See https://git.dsii.uk/dsii/DS2Revival for file formats and load order.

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
    for pack in MOD_PACKS:
        os.makedirs(os.path.join(DIST, 'Mods', pack))
        for n in sorted(os.listdir(os.path.join(ROOT, 'mods', 'modloader', 'packs', pack))):
            copy_crlf(os.path.join(ROOT, 'mods', 'modloader', 'packs', pack, n), os.path.join(DIST, 'Mods', pack))
    # The fonts of [Display] HudText (scripts\\fonts): Ringbearer with the complete contents of its original archive (its
    # licence allows free distribution only that way), Village (freeware, Mark F. Heiman) with its author's read-me.
    # Cinzel (mods/widescreen/fonts/Cinzel) is kept private by the owner's decision of 2026-11-03: not in the zip, not in the public export.
    for face in ('Ringbearer', 'Village'):
        shutil.copytree(os.path.join(ROOT, 'mods', 'widescreen', 'fonts', face), os.path.join(DIST, 'scripts', 'fonts', face))
    if with_controller:   # opt-in preview: a folder beside scripts\, never loaded until the player copies it in
        opt = os.path.join(DIST, 'Optional - controller')
        os.makedirs(opt)
        shutil.copy(os.path.join(MODS, 'DS2Controller.asi'), opt)
        copy_crlf(os.path.join(ROOT, 'mods', 'controller', 'DS2Controller.ini'), opt)
        with open(os.path.join(opt, 'README.txt'), 'w', newline='\r\n') as f:
            f.write(CONTROLLER_README)
    z = DIST + '.zip'
    with zipfile.ZipFile(z, 'w', zipfile.ZIP_DEFLATED) as zf:
        for base, _, files in sorted(os.walk(DIST)):
            for n in sorted(files):
                full = os.path.join(base, n)
                zf.write(full, os.path.relpath(full, DIST))   # files at the root: extract straight into the game folder
    print('built', DIST, 'and', z)


def sha(p):
    return hashlib.sha256(open(p, 'rb').read()).hexdigest()


def ours(folder):
    vd = os.path.join(folder, 'version.dll')
    return not os.path.exists(vd) or sha(vd) == sha(os.path.join(DIST, 'version.dll'))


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
