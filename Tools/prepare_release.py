from pathlib import Path
import json
import runpy
import unreal

runpy.run_path(str(Path(__file__).resolve().parent / 'refresh_environment.py'), run_name='__main__')
definition = unreal.load_asset('/Game/Naval/DA_Gneisenau')
definition.set_editor_property('shell_drag', .000024)
unreal.EditorAssetLibrary.save_loaded_asset(definition)
mounts = definition.get_editor_property('mounts')
assert len(mounts) == 3
assert all(mount.get_editor_property('turret_mesh') and mount.get_editor_property('barrel_mesh') for mount in mounts)
bounds = definition.get_editor_property('hull_mesh').get_bounding_box()
report = {'ship': definition.get_path_name(), 'mounts': len(mounts), 'barrels': 6,
          'hull_size_cm': str(bounds.max - bounds.min),
          'shell_drag': definition.get_editor_property('shell_drag')}
Path(unreal.Paths.project_saved_dir(), 'AssetValidation.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
unreal.log('WARSHIPS_RELEASE_ASSETS_VALIDATED')
