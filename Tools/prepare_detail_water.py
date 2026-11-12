from pathlib import Path
import runpy
import unreal
root=Path(__file__).resolve().parents[1]
dest='/Game/Naval/WaterDetail';name='T_WaterDetailMoments'
unreal.EditorAssetLibrary.make_directory(dest)
task=unreal.AssetImportTask();task.filename=str(root/'Assets/WaterDetail'/f'{name}.dds')
task.destination_path=dest;task.destination_name=name;task.automated=True;task.replace_existing=True;task.save=False
unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
tex=unreal.load_asset(dest+'/'+name)
if not isinstance(tex,unreal.Texture2D):raise RuntimeError('Detail moments failed import')
tex.set_editor_property('srgb',False)
tex.set_editor_property('compression_settings',unreal.TextureCompressionSettings.TC_HDR)
tex.set_editor_property('compression_no_alpha',False)
tex.set_editor_property('address_x',unreal.TextureAddress.TA_WRAP)
tex.set_editor_property('address_y',unreal.TextureAddress.TA_WRAP)
tex.set_editor_property('filter',unreal.TextureFilter.TF_TRILINEAR)
tex.set_editor_property('mip_gen_settings',unreal.TextureMipGenSettings.TMGS_SIMPLE_AVERAGE)
unreal.EditorAssetLibrary.save_loaded_asset(tex)
for script in ('build_source_clouds.py', 'build_source_sky.py', 'build_source_tonemap.py', 'build_reference_water.py'):
    runpy.run_path(str(root / 'Tools' / script), run_name='__main__')
runpy.run_path(str(root/'Tools/prepare_density_water.py'),run_name='__main__')
runpy.run_path(str(root/'Tools/refresh_ship_materials.py'),run_name='__main__')
runpy.run_path(str(root/'Tools/build_source_vfx.py'),run_name='__main__')
runpy.run_path(str(root/'Tools/build_secondary_battery.py'),run_name='__main__')
unreal.log('FINE_WATER_WAKE_AND_SHIP_READY')
