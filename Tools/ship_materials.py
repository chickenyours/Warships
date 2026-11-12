"""Rebuild Gneisenau materials from extracted source textures."""

from pathlib import Path
import unreal

ASSETS = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.MaterialEditingLibrary
DESTINATION = '/Game/Naval/Gneisenau'
SURFACE_MAPS = {
    'SHIPMAT_PBS_Hull': 'GSB017_Gneisenau_1943_Hull_mg',
    'SHIPMAT_PBS_DeckHouse': 'GSB017_Gneisenau_1943_DeckHouse_mg',
}


def load_source_surface_maps():
    source = Path(__file__).resolve().parents[1] / 'Assets/Ship/Textures'
    destination = DESTINATION + '/Textures'
    result = {}
    for material, name in SURFACE_MAPS.items():
        path = destination + '/' + name
        texture = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else None
        filename = source / (name + '.png')
        if texture is None and filename.is_file():
            task = unreal.AssetImportTask()
            task.filename = str(filename)
            task.destination_path = destination
            task.destination_name = name
            task.automated = True
            TOOLS.import_asset_tasks([task])
            texture = ASSETS.load_asset(path)
            if not isinstance(texture, unreal.Texture2D):
                raise RuntimeError('Could not import source metallic/gloss texture: ' + name)
            texture.set_editor_property('srgb', False)
            texture.set_editor_property('compression_settings', unreal.TextureCompressionSettings.TC_MASKS)
            ASSETS.save_loaded_asset(texture)
        if texture is not None:
            result[material] = texture
    return result


def _constant(material, value):
    node = EDIT.create_material_expression(material, unreal.MaterialExpressionConstant)
    node.set_editor_property('r', value)
    return node


def _color_signal(material, texture_sample, code):
    node = EDIT.create_material_expression(material, unreal.MaterialExpressionCustom)
    node.set_editor_property('output_type', unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    node.set_editor_property('code', code)
    pin = unreal.CustomInput()
    pin.set_editor_property('input_name', 'Sample')
    node.set_editor_property('inputs', [pin])
    if not EDIT.connect_material_expressions(texture_sample, 'RGB', node, 'Sample'):
        raise RuntimeError('Could not connect source texture to ship material')
    return node


def build_materials(manifest, textures):
    materials = {}
    surface_maps = load_source_surface_maps()
    for name, record in manifest['materials'].items():
        path = DESTINATION + '/' + name
        material = ASSETS.load_asset(path)
        if material is None:
            material = TOOLS.create_asset(name, DESTINATION, unreal.Material,
                                          unreal.MaterialFactoryNew())
        if not isinstance(material, unreal.Material):
            raise RuntimeError('Expected a Material at ' + path)
        count = EDIT.get_num_material_expressions(material)
        while count:
            EDIT.delete_all_material_expressions(material)
            remaining = EDIT.get_num_material_expressions(material)
            if remaining >= count:
                raise RuntimeError('Could not clear old material graph: ' + path)
            count = remaining

        mode = record['mode']
        source_name = record['source_material']
        material.set_editor_property('two_sided', mode in ('masked', 'glass'))
        material.set_editor_property('shading_model', unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
        material.set_editor_property('blend_mode', {
            'opaque': unreal.BlendMode.BLEND_OPAQUE,
            'masked': unreal.BlendMode.BLEND_MASKED,
            'glass': unreal.BlendMode.BLEND_TRANSLUCENT,
        }[mode])
        material.set_editor_property('opacity_mask_clip_value', 0.35)

        color = EDIT.create_material_expression(material, unreal.MaterialExpressionTextureSample)
        color.set_editor_property('texture', textures[record['texture']])
        color.set_editor_property('sampler_type', unreal.MaterialSamplerType.SAMPLERTYPE_COLOR)
        EDIT.connect_material_property(color, 'RGB', unreal.MaterialProperty.MP_BASE_COLOR)
        if mode == 'masked':
            EDIT.connect_material_property(color, 'A', unreal.MaterialProperty.MP_OPACITY_MASK)
        if mode == 'glass':
            EDIT.connect_material_property(_constant(material, 0.22), '',
                                           unreal.MaterialProperty.MP_OPACITY)

        metallic_output = ''
        if source_name in surface_maps:
            # ship_material_001: t4.r is gloss, t4.g is metallic.
            packed = EDIT.create_material_expression(material, unreal.MaterialExpressionTextureSample)
            packed.set_editor_property('texture', surface_maps[source_name])
            packed.set_editor_property('sampler_type', unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
            roughness = _color_signal(material, packed, 'return 1.0 - Sample.r;')
            metallic, metallic_output = packed, 'G'
        elif source_name in SURFACE_MAPS:
            # Existing asset sets can still build with their previous appearance.
            warm = ('float Warm=saturate((Sample.r-Sample.b-.010)*26.0)'
                    '*saturate((Sample.r-Sample.g+.003)*30.0);')
            metallic = _color_signal(material, color,
                warm + 'return lerp(.40,.025,Warm);')
            roughness = _color_signal(material, color,
                warm + 'return lerp(.41,.63,Warm);')
        elif 'SHIPWIRE' in source_name:
            metallic = _constant(material, 0.48)
            roughness = _constant(material, 0.50)
        elif mode == 'masked':
            metallic = _constant(material, 0.28)
            roughness = _constant(material, 0.52)
        elif mode == 'glass':
            metallic = _constant(material, 0.0)
            roughness = _constant(material, 0.12)
        elif 'Gun' in source_name or 'Director' in source_name:
            metallic = _constant(material, 0.38)
            roughness = _constant(material, 0.42)
        else:
            metallic = _constant(material, 0.30)
            roughness = _constant(material, 0.48)
        if not EDIT.connect_material_property(metallic, metallic_output, unreal.MaterialProperty.MP_METALLIC):
            raise RuntimeError('Could not connect metallic for ' + name)
        EDIT.connect_material_property(roughness, '', unreal.MaterialProperty.MP_ROUGHNESS)

        normal_name = None
        if source_name.startswith('SHIPMAT_PBS_DeckHouse'):
            normal_name = 'GSB017_Gneisenau_1943_DeckHouse_n.png'
        elif source_name.startswith('SHIPMAT_PBS_Hull'):
            normal_name = 'GSB017_Gneisenau_1943_Hull_n.png'
        if normal_name in textures:
            normal = EDIT.create_material_expression(material, unreal.MaterialExpressionTextureSample)
            normal.set_editor_property('texture', textures[normal_name])
            normal.set_editor_property('sampler_type', unreal.MaterialSamplerType.SAMPLERTYPE_NORMAL)
            EDIT.connect_material_property(normal, 'RGB', unreal.MaterialProperty.MP_NORMAL)
        EDIT.recompile_material(material)
        ASSETS.save_loaded_asset(material)
        materials[name] = material
    unreal.log(f'WARSHIPS_SHIP_MATERIALS_READY count={len(materials)} source_surface_maps={len(surface_maps)}')
    return materials
