"""Import the extracted Gneisenau parts and set up the reusable ship definition.

Run after the Warships C++ module has compiled. Assets are adjacent to Tools in
the staged project. Imported mesh bounds are checked before saving the definition.
"""
from pathlib import Path
import json
import re
import unreal

asset_library = getattr(unreal, 'NavalAssetLibrary', None)
if asset_library is None:
    raise RuntimeError('Compile the Warships editor module with NavalAssetLibrary before importing ship assets.')

ROOT = Path(__file__).resolve().parent.parent
SOURCE = ROOT / 'Assets/Ship'
DESTINATION = '/Game/Naval/Gneisenau'
ASSETS = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
ASSETS.make_directory(DESTINATION)


def import_fbx(path, yaw=0.0, destination=DESTINATION):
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
    data.set_editor_property('normal_generation_method', unreal.FBXNormalGenerationMethod.MIKK_T_SPACE)
    data.set_editor_property('reorder_material_to_fbx_order', True)
    data.set_editor_property('import_rotation', unreal.Rotator(0.0, yaw, 0.0))
    task = unreal.AssetImportTask()
    task.set_editor_property('filename', str(path))
    task.set_editor_property('destination_path', destination)
    task.set_editor_property('destination_name', path.stem)
    task.set_editor_property('automated', True)
    task.set_editor_property('replace_existing', True)
    task.set_editor_property('save', True)
    task.set_editor_property('options', options)
    TOOLS.import_asset_tasks([task])
    mesh = ASSETS.load_asset(destination + '/' + path.stem)
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError('Static mesh import failed for ' + str(path))
    return mesh


def import_texture(path, destination):
    task = unreal.AssetImportTask()
    task.filename = str(path)
    task.destination_path = destination
    task.automated = True
    task.replace_existing = True
    task.save = True
    TOOLS.import_asset_tasks([task])
    return ASSETS.load_asset(destination + '/' + path.stem)


manifest = json.loads((SOURCE / 'ship_manifest.json').read_text(encoding='utf-8'))
for name, record in manifest['materials'].items():
    if not re.fullmatch(r'[A-Za-z_][A-Za-z0-9_]{0,62}', name):
        raise RuntimeError('Invalid exported material name; regenerate ship assets: ' + name)
    if not (SOURCE / 'Textures' / record['texture']).is_file():
        raise RuntimeError('Missing material texture: ' + record['texture'])
for mesh_name, material_names in manifest['mesh_materials'].items():
    if not all(name in manifest['materials'] for name in material_names):
        raise RuntimeError('Incomplete material slot manifest for ' + mesh_name)
hull = import_fbx(SOURCE / 'SM_GneisenauHull.fbx')
bounds = hull.get_bounding_box()
size = bounds.max - bounds.min
unreal.log('Gneisenau imported bounds in cm: ' + str(size))
yaw_correction = 0.0
if size.y > size.x * 2:
    yaw_correction = 90.0
    hull = import_fbx(SOURCE / 'SM_GneisenauHull.fbx', yaw_correction)
    bounds = hull.get_bounding_box()
    size = bounds.max - bounds.min
if abs(size.x - manifest['hull_dimensions_cm'][0]) > 100:
    raise RuntimeError('Unexpected ship import scale or orientation: ' + str(size))
expected_forward = manifest['hull_bounds_cm'][1][0]
expected_aft = manifest['hull_bounds_cm'][0][0]
if abs(bounds.max.x + expected_aft) < 50 and abs(bounds.max.x - expected_forward) > 50:
    yaw_correction += 180.0
    hull = import_fbx(SOURCE / 'SM_GneisenauHull.fbx', yaw_correction)
    bounds = hull.get_bounding_box()
if abs(bounds.max.x - expected_forward) > 50:
    raise RuntimeError('Ship bow orientation check failed: ' + str(bounds))
imported_meshes = {'SM_GneisenauHull': hull}

definition_path = '/Game/Naval/DA_Gneisenau'
definition = ASSETS.load_asset(definition_path)
if definition is None:
    factory = unreal.DataAssetFactory()
    factory.set_editor_property('data_asset_class', unreal.ShipDefinition)
    definition = TOOLS.create_asset('DA_Gneisenau', '/Game/Naval', unreal.ShipDefinition, factory)
if definition is None:
    raise RuntimeError('Could not create ShipDefinition data asset')

mounts = []
for part in manifest['turrets']:
    turret = import_fbx(SOURCE / part['body'], yaw_correction)
    barrels = import_fbx(SOURCE / part['barrels'], yaw_correction)
    imported_meshes[Path(part['body']).stem] = turret
    imported_meshes[Path(part['barrels']).stem] = barrels
    mount = unreal.NavalMount()
    mount.set_editor_property('position', unreal.Vector(*part['mount_cm']))
    mount.set_editor_property('rest_yaw', part['default_yaw_degrees'])
    mount.set_editor_property('traverse_limit', 145.0)
    mount.set_editor_property('turret_mesh', turret)
    mount.set_editor_property('barrel_mesh', barrels)
    mount.set_editor_property('barrel_pivot', unreal.Vector(*part['barrel_pivot_cm']))
    mount.set_editor_property('barrel_length', part['muzzles_relative_to_barrel_cm'][0][0])
    # Runtime places the two muzzles at +/- half this spacing.
    mount.set_editor_property('barrel_spacing', 375.0)
    mounts.append(mount)

definition.set_editor_property('display_name', 'GNEISENAU')
definition.set_editor_property('hull_mesh', hull)
definition.set_editor_property('mounts', mounts)
definition.set_editor_property('max_speed_knots', 32.0)
definition.set_editor_property('movement_scale', 2.61)
definition.set_editor_property('rudder_shift', 14.7)
definition.set_editor_property('turning_radius_meters', 830.0)
definition.set_editor_property('muzzle_speed_meters', 820.0)
definition.set_editor_property('shell_drag', 0.000024)
definition.set_editor_property('reload_seconds', 26.0)
definition.set_editor_property('turret_degrees_per_second', 5.0)
ASSETS.save_loaded_asset(definition)

# Rebuild materials from explicit source-image metadata. FBX's generated
# materials lose source alpha-test semantics and retain stale nodes on reimport.
textures = {}
for path in sorted((SOURCE / 'Textures').glob('*.png')):
    texture = import_texture(path, DESTINATION + '/Textures')
    if path.stem.endswith('_n'):
        # BC5 stores signed tangent X/Y and reconstructs positive Z. The source
        # DDS blue channel contains packed data and must not be used as normal Z.
        texture.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_NORMALMAP)
        texture.set_editor_property('srgb', False)
        texture.set_editor_property('flip_green_channel', False)
    else:
        texture.set_editor_property('srgb', True)
    ASSETS.save_loaded_asset(texture)
    textures[path.name] = texture

editing = unreal.MaterialEditingLibrary
materials = {}
for name, record in manifest['materials'].items():
    path = DESTINATION + '/' + name
    material = ASSETS.load_asset(path)
    if material is None:
        material = TOOLS.create_asset(name, DESTINATION, unreal.Material, unreal.MaterialFactoryNew())
    if not isinstance(material, unreal.Material):
        raise RuntimeError('Expected a Material at ' + path)
    editing.delete_all_material_expressions(material)
    mode = record['mode']
    material.set_editor_property('two_sided', mode in ('masked', 'glass'))
    material.set_editor_property('blend_mode', {
        'opaque': unreal.BlendMode.BLEND_OPAQUE,
        'masked': unreal.BlendMode.BLEND_MASKED,
        'glass': unreal.BlendMode.BLEND_TRANSLUCENT,
    }[mode])
    material.set_editor_property('opacity_mask_clip_value', 0.35)
    color = editing.create_material_expression(material, unreal.MaterialExpressionTextureSample)
    color.set_editor_property('texture', textures[record['texture']])
    color.set_editor_property('sampler_type', unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
    editing.connect_material_property(color, 'RGB', unreal.MaterialProperty.MP_BASE_COLOR)
    if mode == 'masked':
        editing.connect_material_property(color, 'A', unreal.MaterialProperty.MP_OPACITY_MASK)
    if mode == 'glass':
        opacity = editing.create_material_expression(material, unreal.MaterialExpressionConstant)
        opacity.set_editor_property('r', 0.22)
        editing.connect_material_property(opacity, '', unreal.MaterialProperty.MP_OPACITY)
    metallic = editing.create_material_expression(material, unreal.MaterialExpressionConstant)
    metallic.set_editor_property('r', 0.2 if mode == 'opaque' else 0.0)
    roughness = editing.create_material_expression(material, unreal.MaterialExpressionConstant)
    roughness.set_editor_property('r', 0.55 if mode != 'glass' else 0.12)
    editing.connect_material_property(metallic, '', unreal.MaterialProperty.MP_METALLIC)
    editing.connect_material_property(roughness, '', unreal.MaterialProperty.MP_ROUGHNESS)
    source_name = record['source_material']
    normal_name = None
    if source_name.startswith('SHIPMAT_PBS_DeckHouse'):
        normal_name = 'GSB017_Gneisenau_1943_DeckHouse_n.png'
    elif source_name.startswith('SHIPMAT_PBS_Hull'):
        normal_name = 'GSB017_Gneisenau_1943_Hull_n.png'
    if normal_name in textures:
        sample = editing.create_material_expression(material, unreal.MaterialExpressionTextureSample)
        sample.set_editor_property('texture', textures[normal_name])
        sample.set_editor_property('sampler_type', unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
        editing.connect_material_property(sample, 'RGB', unreal.MaterialProperty.MP_NORMAL)
    editing.recompile_material(material)
    ASSETS.save_loaded_asset(material)
    materials[name] = material

warned_imported_slot_readonly = False
for name, mesh in imported_meshes.items():
    material_names = manifest['mesh_materials'][name]
    slots = []
    for material_name in material_names:
        slot = unreal.StaticMaterial(material_interface=materials[material_name],
                                     material_slot_name=material_name)
        # UE 5.7 exposes ImportedMaterialSlotName as VisibleAnywhere, without
        # BlueprintReadWrite, so it is not a Python struct constructor keyword.
        # Runtime assignment uses our verified manifest order and writable slot
        # name; reimport metadata is optional on builds that protect this field.
        try:
            slot.set_editor_property('imported_material_slot_name', material_name)
        except Exception as error:
            if not warned_imported_slot_readonly:
                unreal.log_warning('Imported material slot metadata is read-only; '
                                   'using explicit manifest order: ' + str(error))
                warned_imported_slot_readonly = True
        slots.append(slot)
    mesh.set_editor_property('static_materials', slots)
    if not asset_library.configure_ship_mesh_normals(mesh, True):
        raise RuntimeError('Failed to configure imported normals/Mikk tangents: ' + name)
    ASSETS.save_loaded_asset(mesh)

# These are authored source foam/noise maps. Dynamic FFT displacement is not
# represented by a static normal texture in the extracted resource collection.
ocean = ROOT / 'Assets/OceanTextures'
for path in sorted(ocean.glob('*.png')):
    texture = import_texture(path, '/Game/Naval/SourceOcean')
    if texture and path.stem not in ('Color',):
        texture.set_editor_property('srgb', False)
        ASSETS.save_loaded_asset(texture)
plane = ROOT / 'Assets/SM_SourceOceanPlane.obj'
if plane.exists():
    import_fbx(plane, destination='/Game/Naval/SourceOcean')
ASSETS.save_directory('/Game/Naval')
unreal.log('WARSHIPS_SHIP_IMPORT_OK ' + definition_path)
