"""Build a small Dungeon Siege II map (siegelet) from regions of an existing map, plus generated objects.

usage: python -I tools/siegelet.py SOURCE_MAP OUT.ds2map [--clutter N] [--name NAME]
  SOURCE_MAP  e.g. "...\\Dungeon Siege 2\\Maps\\World.ds2map"
  --clutter N  place an N x N square of small objects beside the road (the "fps after walking past clutter" test)

The first test map: one region of the retail world (a1_06_04_desroad, a long desert road) copied unchanged,
its start group made the default (single player and multiplayer), under a new map name. A map is a tank
holding world/maps/<name>/: main.gas ([t:map]), info/start_positions.gas, regions/<region>/... Each region
directory carries its compiled dir.lqd22 next to the .gas files; a directory whose .gas we change loses its
dir.lqd22 so that the engine reads the text.
"""
import os, re, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from tank import Tank, pack_tree

SRC_MAP = 'ds2_world'
REGION = 'a1_06_04_desroad'
START_NODE = '0x6E364D7F'           # start group a1_06_04_desroad (id 1604) in the retail start_positions.gas
START_POS = (-3.032398, 0.051265, 0.680686)


def map_main(name, screen):
    return '''[t:map,n:map]
{
	description = "DS2 Revival test map";
  b dev_only = false;
	screen_name = "%s";
	timeofday = 16h0m;
	show_intro = false;
  b use_node_mesh_index = true;
  f world_frustum_radius = 45.000000;
  f world_interest_radius = 4.000000;
  f mp_party_level = 0.0;
	[camera]
	{
	  f azimuth = 0.5600000;
	  f distance = 18.000000;
	  f farclip = 70.000000;
	  f fov = 60.000000;
	  f max_azimuth = 85.000000;
	  f max_distance = 18.000000;
	  f min_azimuth = 32.000000;
	  f min_distance = 3.0000000;
	  f nearclip = 0.5000000;
	  f orbit = 3.1400000;
		position = 0.000000,0.000000,0.000000,0x00000000;
	}
	[worlds]
	{
		[mercenary]
		{
			screen_name = "Mercenary";
			description = "Parties of all levels can play here.";
			required_level = 0;
		}
	}
}
''' % screen


def start_positions():
    x, y, z = START_POS
    pos = '%f,%f,%f,%s' % (x, y, z, START_NODE)
    sp = ''.join('''		[start_position]
		{
		  i id = %d;
			position = %s;
			[camera]
			{
			  f azimuth = 0.500000;
			  f distance = 20.000000;
			  f orbit = 0.000000;
				position = %s;
			}
		}
''' % (i, pos, pos) for i in range(1, 9))
    return '''[start_positions]
{
	[t:start_group,n:revival_test_start]
	{
	  f clothmap_pos_x = 0.000000;
	  f clothmap_pos_y = 0.000000;
	  f clothmap_pos_z = 0.000000;
	  b default = true;
		description = "Desert road";
	  b dev_only = false;
	  b enabled = true;
	  i id = 1;
		mood_name = "";
	  b mp_default = true;
		screen_name = "Desert road";
%s		[world_levels]
		{
		}
	}
}
''' % sp


MAP_LEVEL_OURS = ('main.gas', 'info/start_positions.gas', 'index/stitch_index.gas', 'index/dir.lqd22')
# index/stitch_index.gas joins regions: per region GUID, (node, door, far node, far door) across region borders.
# Following a stitch into a region that is not in the map dereferences a missing node (crash in the siege
# engine's node lookup, 0x6ab7b0 -> null at 0x6e22e8), so a one-region map has an empty index.
STITCH_INDEX = '[stitch_index]\n{\n}\n'


def main():
    args = sys.argv[1:]
    src, out = args[0], args[1]
    name = args[args.index('--name') + 1] if '--name' in args else 'revival_test'
    t = Tank(src)
    base = 'world/maps/%s/' % SRC_MAP
    root = 'world/maps/%s/' % name
    files = [(root + 'main.gas', map_main(name, 'Revival Test').encode('latin1')),
             (root + 'info/start_positions.gas', start_positions().encode('latin1')),
             (root + 'index/stitch_index.gas', STITCH_INDEX.encode('latin1'))]
    prefix = base + 'regions/%s/' % REGION
    for f in t.files:
        p = f['path']
        if p.startswith(prefix):
            files.append((root + p[len(base):], t.read(f)))
        elif p.startswith(base) and '/regions/' not in p and p[len(base):] not in MAP_LEVEL_OURS:
            # map-level data the loader expects (info, moods, radar, index): retail copies; info/ loses its
            # dir.lqd22 because start_positions.gas is ours, the map root's because main.gas is ours
            if p[len(base):] in ('dir.lqd22', 'info/dir.lqd22'):
                continue
            files.append((root + p[len(base):], t.read(f)))
    open(out, 'wb').write(pack_tree(t, files))
    print('wrote %s: %d files, map %s, region %s' % (out, len(files), name, REGION))


if __name__ == '__main__':
    main()
