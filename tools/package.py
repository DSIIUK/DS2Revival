"""Build the player package (dist/DS2Revival) and optionally install it into a game folder.

usage:
  python -I tools/package.py                         build dist/DS2Revival (+ .zip)
  python -I tools/package.py --install "E:\\...\\Dungeon Siege 2" [--server HOST]
Installs: version.dll (Ultimate ASI Loader) and the plugins in scripts\\ (each works on its own; deleting one
turns it off), plus scripts\\DS2Multiplayer.ini (kept if present; new settings are merged in). --server sets
[Network] Server. An older all-in-one install (ds2fix.asi / ds2fix.ini / server.txt) is migrated: settings
that differ from the defaults move into the new plugins' ini files and the old files are removed (the old ini
is kept as ds2fix.ini.old). A "Broken World" subfolder gets the loader and plugins too. Never touches game
files; refuses to overwrite a version.dll that is not the ASI loader.
"""
import hashlib, os, shutil, sys, zipfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
DIST = os.path.join(ROOT, 'dist', 'DS2Revival')
LOADER = os.path.join(ROOT, 'build', 'asiloader', 'dinput8.dll')   # Ultimate ASI Loader (x86)
MODS = os.path.join(ROOT, 'build', 'mods')
PLUGINS = ['DS2Multiplayer', 'DS2Widescreen', 'DS2Fixes', 'DS2BrokenWorld']
SHIPPED_INI = 'DS2Multiplayer.ini'

DEFAULT_SERVER = 'use1.dsii.uk'   # the public revival server

# Old ds2fix.ini settings -> (new plugin, section, key, default). Only values that differ from the default move.
OLD_SETTINGS = {
    ('multiplayer', 'enablemenubutton'): ('DS2Multiplayer', 'Multiplayer', 'EnableMenuButton', '1'),
    ('multiplayer', 'fixstartguard'): ('DS2Multiplayer', 'Multiplayer', 'FixStartGuard', '1'),
    ('multiplayer', 'skipfirewallprompt'): ('DS2Multiplayer', 'Multiplayer', 'SkipFirewallPrompt', '1'),
    ('multiplayer', 'directconnecttimeout'): ('DS2Multiplayer', 'Multiplayer', 'DirectConnectTimeout', '60'),
    ('multiplayer', 'lobbyserver'): ('DS2Multiplayer', 'Multiplayer', 'LobbyServer', '1'),
    ('network', 'relay'): ('DS2Multiplayer', 'Network', 'Relay', 'auto'),
    ('network', 'singlelanaddress'): ('DS2Multiplayer', 'Network', 'SingleLanAddress', '1'),
    ('network', 'virtualcdkey'): ('DS2Multiplayer', 'Network', 'VirtualCdKey', '1'),
    ('network', 'cdkeyhash'): ('DS2Multiplayer', 'Network', 'CdKeyHash', ''),
    ('network', 'productid'): ('DS2Multiplayer', 'Network', 'ProductId', '00000-000-0000000-00000'),
    ('network', 'distroid'): ('DS2Multiplayer', 'Network', 'DistroId', '0'),
    ('display', 'mode'): ('DS2Widescreen', 'Display', 'Mode', 'borderless'),
    ('display', 'resolution'): ('DS2Widescreen', 'Display', 'Resolution', 'desktop'),
    ('display', 'retrydevicereset'): ('DS2Widescreen', 'Display', 'RetryDeviceReset', '1'),
    ('display', 'noglobalkeyboardhook'): ('DS2Fixes', 'Fixes', 'NoGlobalKeyboardHook', '1'),
    ('brokenworld', 'launch'): ('DS2BrokenWorld', 'BrokenWorld', 'Launch', 'auto'),
    ('brokenworld', 'acceptsteamparties'): ('DS2BrokenWorld', 'BrokenWorld', 'AcceptSteamParties', '1'),
    ('brokenworld', 'acceptcontentcrcs'): ('DS2BrokenWorld', 'BrokenWorld', 'AcceptContentCrcs', 'D4EE6791'),
    ('brokenworld', 'basegame'): ('DS2BrokenWorld', 'BrokenWorld', 'BaseGame', ''),
}

README = """Dungeon Siege II revival (Steam v2.3, and Broken World)
=======================================================

Install: copy everything in this folder into your Dungeon Siege 2 folder (next to DungeonSiege2.exe).
Nothing of the game is modified. To uninstall, delete version.dll and the scripts folder.

Use it with the unmodified game: it is not meant to be combined with mods that replace DungeonSiege2.exe or
version.dll (e.g. Dungeon Siege II Remastered, OpenSpy's version.dll).

Every fix is a separate plugin in the scripts folder and works on its own. All are on by default;
delete a plugin's .asi file to turn it off.

  version.dll                    Ultimate ASI Loader (loads the plugins)
  scripts\\DS2Multiplayer.asi     online and LAN play without GameSpy:
                                   - re-enables the Multiplayer menu (the Steam build greys it out)
                                   - points the game's online services at the revival server
                                   - gives Steam copies a CD-key identity (per user; your registry's game keys
                                     are never touched)
                                   - fixes the bugs that stop a fresh session from hosting (START button,
                                     lobby server, join timeout, Windows Firewall question, the lobby
                                     staying on screen after leaving it); warns and offers Windows' installer
                                     when DirectPlay (needed for online play) is missing
                                   - up to 8 players: the game's hidden 8-player modes ("Old School Mode":
                                     8 players with their main hero; "Couples Mode++": 6 players with two
                                     characters) can be picked when hosting (only the host needs this)
                                   - relays games through the server when the host is behind a router, so no
                                     port forwarding is needed
  scripts\\DS2Multiplayer.ini     Server = the multiplayer server (edit it to switch servers), Relay
  scripts\\DS2Widescreen.asi      borderless window at your desktop resolution (ultrawide included): the world
                                 is rendered natively, the 800x600 menus are scaled to fit with black bars.
                                 Works with every Steam launch option and with the Steam overlay; a failed
                                 graphics reset (alt-tab, overlay) is retried instead of crashing the game.
  scripts\\DS2Fixes.asi           stops the game from making typing lag in every other program while it runs,
                                 and the stutter while moving or clicking the mouse
  scripts\\DS2BrokenWorld.asi     starts Broken World when it is installed (see below), lets it import
                                 heroes made in the Steam game, and fixes its low frame rate on PCs where
                                 Windows runs its hypervisor (Memory Integrity, WSL2, Hyper-V, Docker...)

Broken World (optional): put the expansion's files in a "Broken World" folder inside your Dungeon Siege 2
folder, then run this installer again (or copy version.dll and the scripts folder's .asi files into it).
Starting the game then starts Broken World; hold Shift while it starts for the original game. No registry
patch is needed. From the expansion's folder only these are used:
  DungeonSiege2.exe, system_detail.gas, system\\EBUEula.dll, Resources\\x*.ds2res, Maps\\x*.ds2map
(the other files duplicate the base game's or belong to the old installer). Plugins deleted from the main
scripts folder are off for Broken World too, and it uses the main folder's settings.

Firewall: double-click "Firewall setup.cmd" once (asks for administrator rights) so other players can
connect to games you host. Port forwarding is optional: with UDP 2302 forwarded to the hosting PC
players connect directly instead of through the relay (Relay=off in DS2Multiplayer.ini to force that).

Optional settings (only if you need them): create scripts\\<plugin>.ini with any of these lines.
  DS2Multiplayer.ini  [Multiplayer] EnableMenuButton=1 FixStartGuard=1 SkipFirewallPrompt=1
                                    DirectConnectTimeout=60 LobbyServer=1 EightPlayers=1
                      [Network]     Server=use1.dsii.uk Relay=auto SingleLanAddress=1 VirtualCdKey=1
  DS2Widescreen.ini   [Display]     Mode=borderless (or window, or off = the game's own video modes)
                                    Resolution=desktop (or e.g. 2560x1440) RetryDeviceReset=1
                                    MaxFps=refresh (or 0 = no cap, or a number)
  DS2Fixes.ini        [Fixes]       NoGlobalKeyboardHook=1 QuietCursor=1
  DS2BrokenWorld.ini  [BrokenWorld] Launch=auto (off = never start Broken World) AcceptSteamParties=1
                                    FastCpuid=1 (the frame-rate fix)
                                    BaseGame= (the Dungeon Siege 2 folder, if Broken World is elsewhere)
"""


def copy_crlf(src, folder):
    """Copy a text file for players with Windows line endings, whatever the checkout's (a Linux CI checkout
    has LF)."""
    data = open(src, 'rb').read().replace(b'\r\n', b'\n').replace(b'\n', b'\r\n')
    with open(os.path.join(folder, os.path.basename(src)), 'wb') as f:
        f.write(data)


def build(server='127.0.0.1'):
    if os.path.isdir(DIST):
        shutil.rmtree(DIST)
    os.makedirs(os.path.join(DIST, 'scripts'))
    shutil.copy(LOADER, os.path.join(DIST, 'version.dll'))
    for p in PLUGINS:
        shutil.copy(os.path.join(MODS, p + '.asi'), os.path.join(DIST, 'scripts'))
    ini = os.path.join(DIST, 'scripts', SHIPPED_INI)
    shutil.copy(os.path.join(ROOT, 'mods', 'multiplayer', SHIPPED_INI), ini)
    set_ini_value(ini, 'Network', 'Server', server)
    with open(os.path.join(DIST, 'README.txt'), 'w', newline='\r\n') as f:
        f.write(README)
    copy_crlf(os.path.join(ROOT, 'tools', 'firewall-setup.ps1'), DIST)
    copy_crlf(os.path.join(ROOT, 'tools', 'third_party', 'THIRD-PARTY-NOTICES.txt'), DIST)
    with open(os.path.join(DIST, 'Firewall setup.cmd'), 'w', newline='\r\n') as f:
        f.write('@echo off\npowershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0firewall-setup.ps1" -GameDir "%~dp0."\n')
    z = DIST + '.zip'
    with zipfile.ZipFile(z, 'w', zipfile.ZIP_DEFLATED) as zf:
        for base, _, files in os.walk(DIST):
            for n in files:
                full = os.path.join(base, n)
                zf.write(full, os.path.relpath(full, DIST))   # files at the root: extract straight into the game folder
    print('built', DIST, 'and', z)


def sha(p):
    return hashlib.sha256(open(p, 'rb').read()).hexdigest()


def read_text(path):
    """An ini's lines, or None if it is not plain ASCII/UTF-8 (UTF-16 etc. are never rewritten)."""
    raw = open(path, 'rb').read()
    if raw.startswith((b'\xff\xfe', b'\xfe\xff')) or b'\x00' in raw:
        return None
    try:
        return raw.decode('utf-8-sig').splitlines()
    except UnicodeError:
        return None


def read_any(path):
    """An ini's lines for reading only: UTF-8, UTF-16 (BOM or not) or the ANSI code page."""
    raw = open(path, 'rb').read()
    if raw.startswith((b'\xff\xfe', b'\xfe\xff')):
        return raw.decode('utf-16', errors='replace').splitlines()
    if b'\x00' in raw:
        return raw.decode('utf-16-le', errors='replace').splitlines()
    try:
        return raw.decode('utf-8-sig').splitlines()
    except UnicodeError:
        return raw.decode('mbcs' if os.name == 'nt' else 'latin1', errors='replace').splitlines()


def ini_items(path):
    """(section, key) -> value, lowercase names; empty if the file is missing."""
    out, cur = {}, None
    for line in (read_any(path) if os.path.exists(path) else []):
        t = line.strip()
        if t.startswith('[') and t.endswith(']'):
            cur = t[1:-1].strip().lower()
        elif cur and '=' in t and not t.startswith(';'):
            k, v = t.split('=', 1)
            out[(cur, k.strip().lower())] = v.strip()
    return out


def writable(path):
    """False (with a note) for an existing ini this tool must not rewrite (UTF-16 or another encoding)."""
    if os.path.exists(path) and read_text(path) is None:
        print('note: %s is not plain ASCII/UTF-8 - left exactly as it is; edit it by hand' % path)
        return False
    return True


def merge_ini(template, existing):
    """Add settings that exist in the shipped ini but not in the user's (with their comment lines) to the end
    of the matching section of the user's ini. The user's own values and edits are left alone."""
    def parse(lines):
        out, section = {}, None
        for i, line in enumerate(lines):
            t = line.strip()
            if t.startswith('[') and t.endswith(']'):
                section = t[1:-1].lower()
                out.setdefault(section, {'end': i, 'keys': set()})
            elif section and t and not t.startswith(';') and '=' in t:
                out[section]['keys'].add(t.split('=', 1)[0].strip().lower())
            if section and t:
                out[section]['end'] = i
        return out
    tl = open(template, encoding='utf-8').read().splitlines()
    el = read_text(existing)
    if el is None:
        print('note: %s is not plain ASCII/UTF-8 - new settings not merged into it' % existing)
        return []
    have, added, section, comments = parse(el), [], None, []
    inserts = {}   # line index in el -> lines to insert after it
    for line in tl:
        t = line.strip()
        if t.startswith('[') and t.endswith(']'):
            section, comments = t[1:-1].lower(), []
        elif t.startswith(';'):
            comments.append(line)
        elif section and '=' in t:
            key = t.split('=', 1)[0].strip().lower()
            if section not in have:
                el += ['', '[%s]' % section]
                have[section] = {'end': len(el) - 1, 'keys': set()}
            if key not in have[section]['keys']:
                inserts.setdefault(have[section]['end'], []).extend(comments + [line])
                have[section]['keys'].add(key)
                added.append('%s.%s' % (section, key))
            comments = []
        else:
            comments = []
    for idx in sorted(inserts, reverse=True):
        el[idx + 1:idx + 1] = inserts[idx]
    if added:
        with open(existing, 'w', encoding='utf-8', newline='\r\n') as f:
            f.write('\n'.join(el) + '\n')
    return added


def ini_value(path, section, key):
    return ini_items(path).get((section.lower(), key.lower()))


def set_ini_value(path, section, key, value):
    """Set key=value in [section] (file created if missing), keeping every other line and comment. Files that
    are not plain ASCII/UTF-8 are left alone."""
    if not writable(path):
        return False
    lines = read_text(path) if os.path.exists(path) else []
    cur, end, done = None, None, False
    for i, line in enumerate(lines):
        t = line.strip()
        if t.startswith('[') and t.endswith(']'):
            cur = t[1:-1].lower()
            if cur == section.lower():
                end = i
        elif cur == section.lower():
            if t:
                end = i
            if '=' in t and not t.startswith(';') and t.split('=', 1)[0].strip().lower() == key.lower():
                lines[i] = '%s=%s' % (key, value)
                done = True
    if not done:
        if end is None:
            lines += ([''] if lines else []) + ['[%s]' % section]
            end = len(lines) - 1
        lines.insert(end + 1, '%s=%s' % (key, value))
    with open(path, 'w', encoding='utf-8', newline='\r\n') as f:
        f.write('\n'.join(lines) + '\n')
    return True


def read_server_txt(path):
    for line in open(path, encoding='utf-8', errors='replace'):
        t = line.strip()
        if t and not t.startswith(('#', ';')):
            return t
    return ''


def old_install(scripts, game):
    """An older all-in-one install's settings: ({(plugin, section, key): value} that differ from the
    defaults, its server address). Read only; nothing is changed."""
    moved, server = {}, ''
    old_ini = os.path.join(scripts, 'ds2fix.ini')
    if os.path.exists(old_ini):
        items = ini_items(old_ini)
        server = items.get(('network', 'server'), '')
        for (sec, key), value in items.items():
            new = OLD_SETTINGS.get((sec, key))
            if new and value != new[3]:
                moved[new[:3]] = value
    txt = os.path.join(game, 'server.txt')
    if not server and os.path.exists(txt):
        server = read_server_txt(txt)
    return moved, server


def remove_old_plugin(scripts):
    for n in ('ds2fix.asi', 'ds2fix.asi.old', 'ds2fix.log'):
        p = os.path.join(scripts, n)
        if os.path.exists(p):
            os.remove(p)
            print('removed', p)


def ours(folder):
    vd = os.path.join(folder, 'version.dll')
    return not os.path.exists(vd) or sha(vd) == sha(os.path.join(DIST, 'version.dll'))


def install_plugins(folder):
    scripts = os.path.join(folder, 'scripts')
    os.makedirs(scripts, exist_ok=True)
    remove_old_plugin(scripts)
    shutil.copy(os.path.join(DIST, 'version.dll'), os.path.join(folder, 'version.dll'))
    for p in PLUGINS:
        shutil.copy(os.path.join(DIST, 'scripts', p + '.asi'), scripts)


def install(game, server=None):
    if not os.path.isfile(os.path.join(game, 'DungeonSiege2.exe')):
        sys.exit('no DungeonSiege2.exe in %s' % game)
    if not ours(game):
        sys.exit('%s exists and is not our ASI loader - not overwriting' % os.path.join(game, 'version.dll'))
    scripts = os.path.join(game, 'scripts')
    bw = os.path.join(game, 'Broken World')
    has_bw = os.path.isfile(os.path.join(bw, 'DungeonSiege2.exe'))
    # 1. Read everything first.
    moved, old_server = old_install(scripts, game)
    ini = os.path.join(scripts, SHIPPED_INI)
    fresh = not os.path.exists(ini)
    current = '' if fresh else (ini_value(ini, 'Network', 'Server') or '')
    # 2. Binaries (a running game keeps them locked: fails here, before any setting is touched).
    install_plugins(game)
    if has_bw:
        if ours(bw):
            install_plugins(bw)
            print('installed into', bw)
        else:
            print('note: %s is not our ASI loader - Broken World left alone' % os.path.join(bw, 'version.dll'))
    for extra in ('firewall-setup.ps1', 'Firewall setup.cmd', 'README.txt'):
        shutil.copy(os.path.join(DIST, extra), os.path.join(game, extra if extra != 'README.txt' else 'DS2Revival README.txt'))
    # 3. Settings. The shipped ini first, so moved settings land in it with its comments.
    if fresh:
        shutil.copy(os.path.join(DIST, 'scripts', SHIPPED_INI), ini)
        set_ini_value(ini, 'Network', 'Server', '')
    elif writable(ini):
        added = merge_ini(os.path.join(DIST, 'scripts', SHIPPED_INI), ini)
        if added:
            print('added new settings to', ini + ':', ', '.join(added))
    for (plugin, sec, key), value in moved.items():
        target = os.path.join(scripts, plugin + '.ini')
        if ini_value(target, sec, key) is not None and not (fresh and plugin == 'DS2Multiplayer'):
            continue   # the user's own setting in the new ini wins
        if set_ini_value(target, sec, key, value):
            print('moved [%s] %s=%s from ds2fix.ini to %s.ini' % (sec, key, value, plugin))
    # --server wins, then the user's DS2Multiplayer.ini, then an older install's server, then the default.
    chosen = server or current or old_server or DEFAULT_SERVER
    if chosen != ini_value(ini, 'Network', 'Server') and set_ini_value(ini, 'Network', 'Server', chosen):
        print('[Network] Server =', chosen)
    # 4. Retire the old settings last (kept as ds2fix.ini.old).
    old_ini = os.path.join(scripts, 'ds2fix.ini')
    if os.path.exists(old_ini):
        os.replace(old_ini, old_ini + '.old')
        print('kept the old settings as', old_ini + '.old')
    txt = os.path.join(game, 'server.txt')
    if os.path.exists(txt):
        os.remove(txt)
        print('removed server.txt (moved into %s)' % SHIPPED_INI)
    print('installed into', game)


if __name__ == '__main__':
    a = sys.argv[1:]
    server = a[a.index('--server') + 1] if '--server' in a else None
    build(server or DEFAULT_SERVER)
    if '--install' in a:
        try:
            install(a[a.index('--install') + 1], server)
        except PermissionError as e:
            sys.exit('cannot replace %s - close the game (and Broken World) and run the installer again' % e.filename)
