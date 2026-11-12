"""Import the WoWS LK001 sky dome, authored HDR skies, and Sunny probe.

Inputs in Assets/OceanV4:
  SM_SourceSky.fbx (source LK001_moving geometry, 1474 triangles, original UVs)
  01_Solomon_HDR172_Cloudy_rgba16f.dds (BC6H decoded to linear RGBA16F)
  Dock_HDR_48_Cloudy_rgba16f.dds (BC6H decoded to linear RGBA16F)
  00_ocean_HDR054_Cloudy_rgba16f.dds (Sunny sky, linear RGBA16F)
  T_OceanSunnyProbe.dds (Sunny probe, six RGBA16F faces and nine source mips)
  T_OceanSunnySceneProbe.dds (same probe remapped to UE world axes)

The mesh is not an invented sphere. Source UV0 is used without a procedural
latitude/longitude replacement. Sky motion is deliberately held at its static
source UV state; reproducing the moving-sky shader is a separate task.

The C++ sky component must keep zero yaw, remain centred on the camera, have
collision and shadow casting disabled, and be hidden from the water-only
planar capture. Materials apply the original UV-centred skyDomeYaw rotation.
HDR values stay linear; 2**13.2 is the explicitly requested
UE exposure-domain adapter, not an original WoWS light-unit claim.

Run main() or UnrealEditor-Cmd -ExecutePythonScript=<this file>.
"""
from pathlib import Path
import runpy
import struct
import unreal

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / 'Assets' / 'OceanV4'
DEST = '/Game/Naval/OceanV4'
ASSETS = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.MaterialEditingLibrary
SUNNY_PROBE = 'T_OceanSunnyProbe'
SUNNY_SCENE_PROBE = 'T_OceanSunnySceneProbe'

PROFILES = {
    'Solomon': {
        'filename': '01_Solomon_HDR172_Cloudy_rgba16f.dds',
        'texture': 'T_SolomonSourceSky', 'material': 'M_SolomonSourceSky',
        'width': 4096, 'sky_luminance': 0.2, 'source_yaw_degrees': 149.3902,
        'source_weather': '01_solomon_islands/Cloudy',
    },
    'Dock': {
        'filename': 'Dock_HDR_48_Cloudy_rgba16f.dds',
        'texture': 'T_DockSourceSky', 'material': 'M_DockSourceSky',
        'width': 2048, 'sky_luminance': 1.0, 'source_yaw_degrees': 233.5902,
        'source_weather': 'Dock/Default',
    },
    'OceanSunny': {
        'filename': '00_ocean_HDR054_Cloudy_rgba16f.dds',
        'texture': 'T_OceanSunnySourceSky', 'material': 'M_OceanSunnySourceSky',
        # moving_sky_box_002 samples g_environmentLightingFactors.x. The
        # native uploader at 0x140a25f60 writes exp2(hdrMapExposureOffset).
        # Ocean Sunny's offset is 0; its separate skyLumMultiplier is .25.
        'width': 4096, 'sky_luminance': 1.0, 'source_yaw_degrees': 43.54,
        'source_weather': '00_CO_ocean/Sunny',
    },
}


def import_task(filename, name, options=None):
    task = unreal.AssetImportTask()
    task.set_editor_property('filename', str(filename))
    task.set_editor_property('destination_path', DEST)
    task.set_editor_property('destination_name', name)
    task.set_editor_property('automated', True)
    task.set_editor_property('replace_existing', True)
    task.set_editor_property('save', False)
    if options is not None:
        task.set_editor_property('options', options)
    TOOLS.import_asset_tasks([task])
    result = ASSETS.load_asset(DEST + '/' + name)
    if result is None:
        imported = task.get_objects()
        if len(imported) == 1:
            result = imported[0]
    if result is None:
        raise RuntimeError('Import failed: ' + str(filename))
    return result


def import_dome():
    options = unreal.FbxImportUI()
    options.set_editor_property('import_mesh', True)
    options.set_editor_property('import_as_skeletal', False)
    options.set_editor_property('mesh_type_to_import', unreal.FBXImportType.FBXIT_STATIC_MESH)
    options.set_editor_property('automated_import_should_detect_type', False)
    options.set_editor_property('import_materials', False)
    options.set_editor_property('import_textures', False)
    data = options.static_mesh_import_data
    data.set_editor_property('combine_meshes', True)
    data.set_editor_property('auto_generate_collision', False)
    data.set_editor_property('generate_lightmap_u_vs', False)
    data.set_editor_property('convert_scene', True)
    data.set_editor_property('convert_scene_unit', True)
    data.set_editor_property('force_front_x_axis', False)
    data.set_editor_property('normal_import_method', unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
    mesh = import_task(SOURCE / 'SM_SourceSky.fbx', 'SM_SourceSky', options)
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError('Source sky is not a StaticMesh')
    bounds = mesh.get_bounding_box()
    size = bounds.max - bounds.min
    # Original geometry X/Z diameter 100.274m; vertical Y extent 41.705m.
    # Standard FBX conversion must place that vertical extent on UE Z.
    if not (9900.0 < size.x < 10150.0 and 9900.0 < size.y < 10150.0
            and 4100.0 < size.z < 4250.0):
        raise RuntimeError('Source sky import axis/units changed: ' + str(size))
    unreal.log('SOURCE_SKY_MESH_BOUNDS_CM ' + str(size))
    ASSETS.save_loaded_asset(mesh)
    return mesh


def import_hdr(profile):
    filename = SOURCE / profile['filename']
    # Fail before Unreal import if a tone-mapped substitute or cube was supplied.
    with filename.open('rb') as stream:
        header = stream.read(148)
    h = struct.unpack('<37I', header)
    if not (h[0] == 0x20534444 and h[21] == 0x30315844 and h[32] == 10
            and h[33] == 3 and h[34] == 0 and h[35] == 1
            and h[4] == profile['width'] and h[3] == profile['width'] and h[7] == 1):
        raise RuntimeError('Expected unmodified decoded source HDR Texture2D: ' + str(filename))
    texture = import_task(filename, profile['texture'])
    if not isinstance(texture, unreal.Texture2D):
        raise RuntimeError('Source sky HDR did not import as Texture2D')
    texture.set_editor_property('srgb', False)
    texture.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_HDR)
    texture.set_editor_property('mip_gen_settings', unreal.TextureMipGenSettings.TMGS_LEAVE_EXISTING_MIPS)
    texture.set_editor_property('address_x', unreal.TextureAddress.TA_CLAMP)
    texture.set_editor_property('address_y', unreal.TextureAddress.TA_CLAMP)
    texture.set_editor_property('filter', unreal.TextureFilter.TF_BILINEAR)
    texture.set_editor_property('never_stream', True)
    ASSETS.save_loaded_asset(texture)
    return texture


def node(material, node_class, x, y, **properties):
    result = EDIT.create_material_expression(material, node_class, x, y)
    for name, value in properties.items():
        result.set_editor_property(name, value)
    return result


def link(source, output, target, input_name):
    if not EDIT.connect_material_expressions(source, output, target, input_name):
        raise RuntimeError('Could not connect source sky material input ' + input_name)


def build_material(profile, texture, horizon_probe=None):
    path = DEST + '/' + profile['material']
    material = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else None
    if material is None:
        material = TOOLS.create_asset(profile['material'], DEST, unreal.Material, unreal.MaterialFactoryNew())
    if not isinstance(material, unreal.Material):
        raise RuntimeError('Expected Material at ' + path)
    count = EDIT.get_num_material_expressions(material)
    while count:
        EDIT.delete_all_material_expressions(material)
        remaining = EDIT.get_num_material_expressions(material)
        if remaining >= count:
            raise RuntimeError('Could not clear source sky graph')
        count = remaining
    material.set_editor_property('material_domain', unreal.MaterialDomain.MD_SURFACE)
    material.set_editor_property('blend_mode', unreal.BlendMode.BLEND_OPAQUE)
    material.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_UNLIT)
    material.set_editor_property('two_sided', True)
    material.set_editor_property('is_sky', True)
    material.set_editor_property('use_material_attributes', False)
    uv = node(material, unreal.MaterialExpressionTextureCoordinate, -1000, -160, coordinate_index=0)
    yaw = node(material, unreal.MaterialExpressionScalarParameter, -1000, -20,
               parameter_name='SourceSkyYawDegrees', default_value=profile['source_yaw_degrees'])
    # moving_sky_box VS_000: original packed input UV is centred on (0,0).
    # The geometry decoder added .5. Recreate that input and the exact 2D
    # rotation; do not rotate the mesh as well.
    # Native 0x14028af58..78: Orientation = sincos(yaw*0.01745329424738884),
    # stored (sin, cos). VS_000 lines 190..193 then rotates and adds .5.
    rotated = node(material, unreal.MaterialExpressionCustom, -710, -160,
                   output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT2,
                   code='float s,c; sincos(Yaw*0.01745329424738884,s,c); '
                        'float2 q=UV-0.5; return float2(q.x*c-q.y*s,q.x*s+q.y*c)+0.5;')
    inputs = []
    for name in ('UV', 'Yaw'):
        entry = unreal.CustomInput()
        entry.set_editor_property('input_name', name)
        inputs.append(entry)
    rotated.set_editor_property('inputs', inputs)
    link(uv, '', rotated, 'UV')
    link(yaw, '', rotated, 'Yaw')
    sample = node(material, unreal.MaterialExpressionTextureObject, -450, -160,
                  texture=texture, sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)
    # Separate source coefficient and UE transfer constant for transparent review.
    coefficient = node(material, unreal.MaterialExpressionScalarParameter, -700, 100,
                       parameter_name='SourceSkyLuminance', default_value=profile['sky_luminance'])
    transfer = node(material, unreal.MaterialExpressionScalarParameter, -700, 240,
                    parameter_name='UEExposureDomainScale', default_value=2.0**13.2)
    code = 'float3 Sky=Texture2DSample(SkyHDR,SkyHDRSampler,Coords).rgb*SourceGain;\n'
    bindings = {'SkyHDR': sample, 'Coords': rotated, 'SourceGain': coefficient, 'UEScale': transfer}
    if horizon_probe is not None:
        bindings.update({
            'HorizonProbe': node(material, unreal.MaterialExpressionTextureObjectParameter, -470, 400,
                                 parameter_name='SourceSkyHorizonProbe', texture=horizon_probe,
                                 sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR),
            'ToEye': node(material, unreal.MaterialExpressionCameraVectorWS, -460, 530),
            'RangeEnabled': node(material, unreal.MaterialExpressionScalarParameter, -460, 620,
                                 parameter_name='SourceWaterRange', default_value=0.),
        })
        for name, value in {'Color': (0,.04,.10,.002), 'Shape': (6.667,.05,0,.327),
                            'Sky': (0,.2,2,1)}.items():
            bindings['Fog' + name] = node(material, unreal.MaterialExpressionVectorParameter, -690, 400,
                                          parameter_name='SourceRangeFog' + name,
                                          default_value=unreal.LinearColor(*value))
        cloud_tools = runpy.run_path(str(ROOT / "Tools/build_source_clouds.py"))
        if not ASSETS.does_asset_exist("/Game/Naval/SourceClouds/T_SourceCloudRayJitter"):
            cloud_tools["main"]()
        bindings["Cloud"] = cloud_tools["sky_cloud_expression"](material, bindings["ToEye"], bindings["HorizonProbe"])
        code += 'Sky=Sky*(1.0-Cloud.a)+Cloud.rgb;\n'
        # moving_sky_box_002: same low-angle PMREM fog color as the sea.
        # Sunny's authored fog sun alpha is zero.
        code += r'''
if (RangeEnabled>.5)
{
    float3 Ray=normalize(-ToEye);
    float Horizon=saturate((FogSky.y-Ray.z)/max(.0001,FogSky.y-FogSky.x-.0001));
    float3 Probe=TextureCubeSampleLevel(HorizonProbe,HorizonProbeSampler,float3(-Ray.y,Ray.z,Ray.x),2.0).rgb;
    Sky=lerp(Sky,lerp(FogColor.rgb,Probe,FogShape.w),Horizon*Horizon);
}
'''
    radiance = node(material, unreal.MaterialExpressionCustom, -140, -100,
                    output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3,
                    code=code + 'return Sky*UEScale;')
    inputs = []
    for name in bindings:
        entry = unreal.CustomInput()
        entry.set_editor_property('input_name', name)
        inputs.append(entry)
    radiance.set_editor_property('inputs', inputs)
    for name, source in bindings.items():
        link(source, 'RGBA' if name in ('FogShape', 'FogSky') else '', radiance, name)
    if not EDIT.connect_material_property(radiance, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR):
        raise RuntimeError('Could not connect source sky radiance')
    EDIT.recompile_material(material)
    ASSETS.save_loaded_asset(material)
    return material


def import_probe(name):
    probe = import_task(SOURCE / (name + '.dds'), name)
    if not isinstance(probe, unreal.TextureCube):
        raise RuntimeError('Reflection probe did not import as a TextureCube: ' + name)
    probe.set_editor_property('srgb', False)
    probe.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_HDR)
    probe.set_editor_property('mip_gen_settings', unreal.TextureMipGenSettings.TMGS_LEAVE_EXISTING_MIPS)
    if not ASSETS.save_loaded_asset(probe):
        raise RuntimeError('Could not save reflection probe: ' + name)
    unreal.log('SOURCE_SKY_PROBE 00_CO_ocean/Sunny texture=' + probe.get_path_name())
    return probe


def main():
    required = [SOURCE / 'SM_SourceSky.fbx', SOURCE / (SUNNY_PROBE + '.dds'),
                SOURCE / (SUNNY_SCENE_PROBE + '.dds')]
    required += [SOURCE / profile['filename'] for profile in PROFILES.values()]
    missing = [str(p) for p in required if not p.is_file()]
    if missing:
        raise RuntimeError('Missing source sky inputs: ' + ', '.join(missing))
    ASSETS.make_directory(DEST)
    mesh = import_dome()
    result = {'mesh': mesh}
    sunny_probe = import_probe(SUNNY_PROBE)
    for name, profile in PROFILES.items():
        texture = import_hdr(profile)
        material = build_material(profile, texture, sunny_probe if name == 'OceanSunny' else None)
        result[name] = {'material': material, 'source_yaw_degrees': profile['source_yaw_degrees']}
        unreal.log('SOURCE_SKY_PROFILE ' + profile['source_weather'] + ' material=' + material.get_path_name()
                   + ' source_yaw=' + str(profile['source_yaw_degrees']))
    result['OceanSunny']['probe'] = sunny_probe
    # Water's shader samples the native cube with D.xzy. The scene cube
    # encodes that transform with face permutations and exact texel swaps,
    # so UE's skylight can sample the same radiance with the world vector D.
    result['OceanSunny']['scene_probe'] = import_probe(SUNNY_SCENE_PROBE)
    mesh.set_material(0, result['Solomon']['material'])
    ASSETS.save_loaded_asset(mesh)
    unreal.log('SOURCE_SKY_BUILD_PASS original topology/UV0, linear HDR, explicit UE exposure transfer')
    return result


if __name__ == '__main__':
    main()
