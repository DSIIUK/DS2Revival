"""Run after package.py. Check real archives and exercise all three overlay scopes."""
from pathlib import Path
import sys
import tempfile
import unittest
import zipfile

sys.path.insert(0, str(Path(__file__).resolve().parent))
import package
from pack_layout import ARCHIVES, ART_TYPES, HD_MODS, MOD_PACKS, PACK_FILES, hd_files, sha256, verify_checksums

ROOT = Path(package.ROOT)
DIST = ROOT / 'dist'
sys.path.insert(0, str(ROOT))
from mods import build


class Packages(unittest.TestCase):
    def test_feature_ownership(self):
        # Private checkouts also contain developer-only plugins. Every other
        # feature must have one owner in both the checkout and the public export.
        mods = ROOT / 'mods'
        owners = {}
        for plugin, features in build.FEATURE_DIRS.items():
            self.assertIn(build.PLUGINS[plugin], package.PLUGINS)
            sources = {Path(p) for p in build.source_files(plugin)}
            for feature in features:
                self.assertNotIn(feature, build.PLUGINS)
                self.assertNotIn(feature, owners)
                owners[feature] = plugin
                files = set((mods / feature).glob('*.cpp'))
                self.assertTrue(files and files <= sources, feature)
            for path in sources:
                self.assertTrue({'test', 'third_party'}.isdisjoint(path.relative_to(mods).parts), path)
        for path in mods.rglob('*.cpp'):
            folder = path.parent.relative_to(mods)
            if {'test', 'third_party'}.isdisjoint(folder.parts):
                self.assertIn(folder.as_posix(), build.PLUGINS.keys() | owners.keys(), path)
        self.assertFalse(set(build.source_files('fixes')) & set(build.source_files('fixes/display')))
        self.assertEqual(build.PLUGINS['fixes/display'], 'DS2Widescreen')
        self.assertEqual(owners['portraits'], 'fixes/display')
        self.assertEqual(owners['portraits/capture'], 'graphics')
        self.assertEqual(owners['directplay'], 'multiplayer')
        self.assertEqual(owners['portraits/models'], 'modloader')
        self.assertEqual(owners['bestiary'], 'modloader')
        for feature in ('bwlaunch', 'bwperformance', 'bwinput', 'kerth', 'savecompat'):
            self.assertEqual(owners[feature], 'brokenworld')
        for feature in ('options', 'revivalmenu'):
            self.assertEqual(owners[feature], 'revivalui')
        self.assertEqual({build.PLUGINS[p] for p in build.FEATURE_DIRS} | {'DS2Online'}, set(package.PLUGINS))      # the MMO is one folder
        self.assertNotIn('DS2Online', build.BASE_GAME_ONLY)            # Broken World has the MMO, too

    def test_built_archives(self):
        verify_checksums(DIST)
        with zipfile.ZipFile(DIST / ARCHIVES[0]) as core, zipfile.ZipFile(DIST / ARCHIVES[1]) as hd:
            for z in (core, hd):
                self.assertIsNone(z.testzip())
                self.assertEqual(len(z.namelist()), len({n.casefold() for n in z.namelist()}))
            self.assertTrue(set(core.namelist()).isdisjoint(hd.namelist()))
            self.assertFalse(any(Path(n).suffix.lower() in ART_TYPES for n in core.namelist()))
            self.assertEqual({n for n in core.namelist() if n.startswith('Mods/')},
                             {'Mods/%s/%s' % (pack, name) for pack in MOD_PACKS for name in PACK_FILES})
            self.assertEqual({n for n in core.namelist() if n.endswith('.asi')},
                             {'scripts/' + name + '.asi' for name in package.PLUGINS})
            self.assertNotIn('DS2Revival.ini', core.namelist())
            self.assertFalse(any(Path(n).suffix.lower() in ('.cpp', '.h', '.hlsl') for n in core.namelist()))
            for dll in ('DS2ModLoader', 'DS2Widescreen'):
                if b'DS2RenderPartyPortrait' not in core.read('scripts/' + dll + '.asi'):
                    self.fail('model portrait support missing from ' + dll)
            expected = {'DS2Revival-HD README.txt', 'Mods/DS2Revival-HD/modinfo.ini'}
            for entry in hd_files(ROOT):
                game, path = entry.split('/', 1)
                prefix = 'Mods/' + HD_MODS[game] + '/'
                expected.update((prefix + path, prefix + 'modinfo.ini'))
                self.assertEqual(hd.read(prefix + path), (ROOT / 'mods' / 'hd' / entry).read_bytes(), path)
            self.assertEqual(set(hd.namelist()), expected)

    def test_wide_panels(self):
        import struct
        with zipfile.ZipFile(DIST / 'DS2Revival-HD.zip') as hd:
            for scope, name, w, h, bits in [('bw', 'hall', 1696, 768, 24), ('both', 'dragons', 1000, 1200, 32)]:   # (the sizes mods/menus reads)
                path = f"Mods/{HD_MODS[scope]}/art/revival/menus/{name}.bmp"
                data = hd.read(path)
                self.assertEqual(data[:2], b'BM', path)
                self.assertEqual(struct.unpack_from('<iiHHI', data, 18), (w, h, 1, bits, 0), path)
                offset = struct.unpack_from('<I', data, 10)[0]
                self.assertEqual(len(data) - offset, w * h * bits // 8, path)

    def test_portraits(self):
        """Every regenerated portrait has a name the game's portraits are recognised by and the one layout portrait_art.cpp reads."""
        import re, struct
        names = set(re.findall(r'"(x?Objects/[^"]+)"', (ROOT / 'mods/portraits/portrait_fixed.cpp').read_text(encoding='utf-8')))
        found = 0
        for entry in hd_files(ROOT):
            scope, path = entry.split('/', 1)
            if not path.startswith('art/revival/portraits/'):
                continue
            found += 1
            self.assertIn({'both': 'Objects/', 'bw': 'xObjects/'}.get(scope, '?') + Path(path).stem, names, entry)
            data = (ROOT / 'mods' / 'hd' / entry).read_bytes()
            self.assertEqual(len(data), 54 + 256 * 256 * 4, entry)
            self.assertEqual(data[:2] + data[10:14], b'BM' + struct.pack('<I', 54), entry)
            self.assertEqual(struct.unpack_from('<IiiHHI', data, 14), (40, 256, 256, 1, 32, 0), entry)
        self.assertIn(found, (0, len(names)), 'some portraits are missing')

    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.source = self.root / 'mods' / 'hd'
        self.source.mkdir(parents=True)
        self.manifest = self.source / 'files.txt'

    def test_scopes_and_removal(self):
        entries = ['both/art/bitmaps/test.dds', 'ds2/art/meshes/test.asp', 'bw/art/meshes/test.asp']
        self.manifest.write_text('\n'.join(entries))
        for entry in entries + ['both/art/bitmaps/private.dds']:
            p = self.source / entry
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_bytes(b'\x00\r\n\xff' + entry.encode())
        stage = self.root / 'DS2Revival-HD'
        package.build_hd(stage, self.root)
        package.write_zip(stage)
        with zipfile.ZipFile(self.root / ARCHIVES[1]) as z:
            self.assertEqual(len(z.namelist()), 7)
            for scope, mod in [('both', 'DS2Revival-HD'), ('ds2', 'DS2Revival-HD-DS2'), ('bw', 'DS2Revival-HD-BW')]:
                prefix = 'Mods/' + mod + '/'
                entry = next(s for s in entries if s.startswith(scope + '/'))
                self.assertEqual(z.read(prefix + 'modinfo.ini'), ('[Mod]\r\nGames=' + scope + '\r\n').encode())
                self.assertEqual(z.read(prefix + entry.split('/', 1)[1]), (self.source / entry).read_bytes())
        self.manifest.write_text('')
        package.build_hd(stage, self.root)
        self.assertFalse(list(stage.rglob('*.dds')) + list(stage.rglob('*.asp')))
        self.assertIn('No replacement artwork', (stage / 'DS2Revival-HD README.txt').read_text())

    def test_reject_bad_entries(self):
        (self.source / 'bw/art').mkdir(parents=True)
        (self.source / 'bw/art/a.dds').write_bytes(b'fixture')
        for bad in ('../art/test.dds', 'bw/art/../bad.dds', 'both/art/test.asi', 'ds2/world/test.gas',
                    'both/art/C:/test.dds', 'both/art/missing.dds', 'bw/art/a.dds\nbw/art/A.dds'):
            with self.subTest(bad=bad):
                self.manifest.write_text(bad)
                with self.assertRaises(ValueError):
                    hd_files(self.root)

    def test_reject_swapped_checksums(self):
        # Even equal file digests cannot validate a different archive name.
        for name in ARCHIVES:
            (self.root / name).write_bytes(b'fixture')
            other = next(n for n in ARCHIVES if n != name)
            (self.root / (name + '.sha256')).write_text(sha256(self.root / name) + '  ' + other + '\n')
        with self.assertRaises(ValueError):
            verify_checksums(self.root)


if __name__ == '__main__':
    unittest.main()
