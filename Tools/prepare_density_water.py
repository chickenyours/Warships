"""Import selected foam detail only; preserve external package source identities."""
from pathlib import Path
import runpy,sys
import unreal
root=Path(__file__).resolve().parents[1]
assets=unreal.EditorAssetLibrary
dest='/Game/Naval/FoamDensity'
assets.make_directory(dest)
for source,name in [('Foam_Texture.png','T_FoamFilm'),('Foam_Texture_Normal.png','T_FoamFilmNormal')]:
    path=dest+'/'+name
    if not assets.does_asset_exist(path):
        task=unreal.AssetImportTask()
        task.filename=str(root/'Assets/FoamDensity'/source)
        task.destination_path=dest; task.destination_name=name
        task.automated=True; task.save=False
        unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    tex=assets.load_asset(path)
    if not isinstance(tex,unreal.Texture2D): raise RuntimeError(path)
    tex.set_editor_property('srgb',False)
    tex.set_editor_property('compression_settings',unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
    tex.set_editor_property('address_x',unreal.TextureAddress.TA_WRAP)
    tex.set_editor_property('address_y',unreal.TextureAddress.TA_WRAP)
    tex.set_editor_property('filter',unreal.TextureFilter.TF_TRILINEAR)
    tex.set_editor_property('mip_gen_settings',unreal.TextureMipGenSettings.TMGS_SIMPLE_AVERAGE)
    assets.save_loaded_asset(tex)
sys.argv.append('--ocean-only')
runpy.run_path(str(root/'Tools/build_fft_materials.py'),run_name='__main__')
unreal.log('DENSITY_WATER_READY')
