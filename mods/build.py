"""Build the ASI plugins with the modern MSVC x86 toolset (static CRT, no redistributable needed).

usage: python -I mods/build.py [--deploy DIR]
Outputs build/mods/<name>.asi (+ .ini copied alongside). --deploy copies them into DIR/scripts/.
The decomp itself uses VS.NET 2003 (AGENTS.md rule 7); mods are free to use a current compiler.
"""
import glob, os, shutil, subprocess, sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
OUT = os.path.join(ROOT, 'build', 'mods')
# source folder -> plugin name (build/mods/<name>.asi)
PLUGINS = {'multiplayer': 'DS2Multiplayer', 'widescreen': 'DS2Widescreen', 'fixes': 'DS2Fixes',
           'brokenworld': 'DS2BrokenWorld', 'ds2dev': 'ds2dev'}
VSWHERE_DIR = r'C:\Program Files (x86)\Microsoft Visual Studio\Installer'


def vcvars32():
    path = subprocess.check_output([os.path.join(VSWHERE_DIR, 'vswhere.exe'), '-latest', '-products', '*',
                                    '-requires', 'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
                                    '-property', 'installationPath'], text=True).strip()
    return os.path.join(path, 'VC', 'Auxiliary', 'Build', 'vcvars32.bat')


def build(folder, name):
    srcdir = os.path.join(ROOT, 'mods', folder)
    srcs = ' '.join('"%s"' % s for s in sorted(glob.glob(os.path.join(srcdir, '*.cpp'))))
    obj = os.path.join(OUT, 'obj', name) + '/'  # not os.sep: a trailing \" escapes the quote for cl
    os.makedirs(obj, exist_ok=True)
    out = os.path.join(OUT, name + '.asi')
    # A .bat keeps cmd.exe from mangling the quoted paths (the repo path contains spaces).
    bat = os.path.join(OUT, 'obj', 'build_%s.bat' % name)
    with open(bat, 'w') as f:
        f.write('@echo off\n')
        f.write('call "%s" >nul\n' % vcvars32())
        f.write('cl /nologo /std:c++17 /O2 /Oy- /MT /LD /EHsc /W4 /permissive- /DWIN32_LEAN_AND_MEAN /DNOMINMAX '
                '/Fo"%s" %s /link /OUT:"%s" /PDB:"%s" /DEBUG /PDBALTPATH:%%%%_PDB%%%% user32.lib kernel32.lib advapi32.lib ws2_32.lib gdi32.lib\n'
                % (obj, srcs, out, os.path.join(OUT, name + '.pdb')))
        f.write('exit /b %errorlevel%\n')
    env = dict(os.environ)
    # vcvars32.bat breaks on quoted PATH entries (the DirectX SDK installer adds one); unquote them here only.
    entries = [e.strip().strip('"') for e in env.get('PATH', '').split(';') if e.strip()]
    env['PATH'] = ';'.join([VSWHERE_DIR] + entries)
    r = subprocess.run(['cmd.exe', '/d', '/c', bat], capture_output=True, text=True, env=env)
    print(r.stdout[-4000:], r.stderr[-2000:])
    if r.returncode:
        sys.exit('build of %s failed' % name)
    for ini in glob.glob(os.path.join(srcdir, '*.ini')):
        shutil.copy(ini, OUT)
    print('built', out)
    return out


def main():
    built = []
    for folder, name in PLUGINS.items():
        if os.path.isdir(os.path.join(ROOT, 'mods', folder)):   # the source release has no ds2dev (test harness)
            build(folder, name)
            built.append(name)
    if '--deploy' in sys.argv:
        dst = os.path.join(sys.argv[sys.argv.index('--deploy') + 1], 'scripts')
        os.makedirs(dst, exist_ok=True)
        for name in built:   # only this build's plugins (never a stale one left in build/mods)
            shutil.copy(os.path.join(OUT, name + '.asi'), dst)
        for f in glob.glob(os.path.join(OUT, '*.ini')):
            if not os.path.exists(os.path.join(dst, os.path.basename(f))):
                shutil.copy(f, dst)  # keep the user's edited ini
        print('deployed to', dst)


if __name__ == '__main__':
    main()
