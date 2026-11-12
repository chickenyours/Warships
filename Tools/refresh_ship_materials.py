"""Refresh ship BRDFs without reimporting meshes or resetting gameplay data."""
from pathlib import Path
import json
import runpy
import unreal

ROOT = Path(__file__).resolve().parents[1]
DESTINATION = '/Game/Naval/Gneisenau'
ASSETS = unreal.EditorAssetLibrary
manifest = json.loads((ROOT / 'Assets/Ship/ship_manifest.json').read_text(encoding='utf-8'))
names = {record['texture'] for record in manifest['materials'].values()}
names.update({'GSB017_Gneisenau_1943_DeckHouse_n.png',
              'GSB017_Gneisenau_1943_Hull_n.png'})
textures = {}
for name in sorted(names):
    asset = ASSETS.load_asset(DESTINATION + '/Textures/' + Path(name).stem)
    if not isinstance(asset, unreal.Texture2D):
        raise RuntimeError('Imported ship texture is missing: ' + name)
    textures[name] = asset
runpy.run_path(str(ROOT / 'Tools/ship_materials.py'))['build_materials'](manifest, textures)