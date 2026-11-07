from pathlib import Path
import runpy
import unreal

root = Path(__file__).resolve().parents[1]
runpy.run_path(str(root / 'Tools/import_ship.py'), run_name='__main__')
runpy.run_path(str(root / 'Tools/verify_ue_ship_import.py'), run_name='__main__')
runpy.run_path(str(root / 'Tools/build_fft_materials.py'), run_name='__main__')
assets = unreal.EditorAssetLibrary
profile = assets.load_asset('/Game/Naval/DA_OceanProfile')
if profile is None:
    factory = unreal.DataAssetFactory()
    factory.set_editor_property('data_asset_class', unreal.OceanSpectrumProfile)
    profile = unreal.AssetToolsHelpers.get_asset_tools().create_asset('DA_OceanProfile', '/Game/Naval', unreal.OceanSpectrumProfile, factory)
assert profile is not None
assets.save_loaded_asset(profile)
ship = assets.load_asset('/Game/Naval/DA_Gneisenau')
ship.set_editor_property('world_centimeters_per_meter', 50.0)
ship.set_editor_property('shell_drag', .000024)
assets.save_loaded_asset(ship)
rock = assets.load_asset('/Game/Naval/M_Rock')
if rock:
    unreal.MaterialEditingLibrary.set_material_usage(rock, unreal.MaterialUsage.MATUSAGE_INSTANCED_STATIC_MESHES)
    unreal.MaterialEditingLibrary.recompile_material(rock)
    assets.save_loaded_asset(rock)
assets.save_directory('/Game/Naval')
unreal.log('WARSHIPS_SPECTRAL_ASSETS_READY')
