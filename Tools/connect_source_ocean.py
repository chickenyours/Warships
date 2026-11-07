"""Attach the extracted Ocean-map surface and foam texture to the trial assets.

Run after bootstrap_scene.py and import_ship.py. The source plane is a Water-node
export with fallback dimensions, and the destination keeps its own dynamic waves.
"""
from pathlib import Path
import unreal


ROOT = Path(__file__).resolve().parent.parent
ASSETS = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
LIB = unreal.MaterialEditingLibrary
DESTINATION = "/Game/Naval/SourceOcean"
ASSETS.make_directory(DESTINATION)


def import_plane():
    path = DESTINATION + "/SM_SourceOceanPlane"
    mesh = ASSETS.load_asset(path)
    if isinstance(mesh, unreal.StaticMesh):
        return mesh
    options = unreal.FbxImportUI()
    options.set_editor_property("import_mesh", True)
    options.set_editor_property("import_as_skeletal", False)
    options.set_editor_property("automated_import_should_detect_type", False)
    options.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
    options.set_editor_property("import_materials", False)
    options.set_editor_property("import_textures", False)
    data = options.static_mesh_import_data
    data.set_editor_property("auto_generate_collision", False)
    data.set_editor_property("generate_lightmap_u_vs", False)
    data.set_editor_property("convert_scene", False)
    task = unreal.AssetImportTask()
    task.filename = str(ROOT / "Assets" / "SM_SourceOceanPlane.obj")
    task.destination_path = DESTINATION
    task.destination_name = "SM_SourceOceanPlane"
    task.automated = True
    task.replace_existing = True
    task.save = True
    task.options = options
    TOOLS.import_asset_tasks([task])
    mesh = ASSETS.load_asset(path)
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError("Source ocean plane import failed")
    return mesh


def node(material, expression_type, **properties):
    result = LIB.create_material_expression(material, expression_type)
    for name, value in properties.items():
        result.set_editor_property(name, value)
    return result


def connect(source, target, pin):
    if not LIB.connect_material_expressions(source, "", target, pin):
        raise RuntimeError("Cannot connect material input " + pin)


def custom(material, code, inputs, output):
    result = node(material, unreal.MaterialExpressionCustom, code=code, output_type=output)
    custom_inputs = []
    for name in inputs:
        custom_input = unreal.CustomInput()
        custom_input.set_editor_property("input_name", name)
        custom_inputs.append(custom_input)
    result.set_editor_property("inputs", custom_inputs)
    for name, source in inputs.items():
        connect(source, result, name)
    return result


mesh = import_plane()
bounds = mesh.get_bounding_box()
size = bounds.max - bounds.min
if size.z > min(size.x, size.y) * .1:
    raise RuntimeError("Source ocean plane must lie in XY before backdrop use. Imported size=" + str(size))

material = ASSETS.load_asset("/Game/Naval/M_Ocean")
foam = ASSETS.load_asset(DESTINATION + "/FoamMapHighFreq")
if not isinstance(material, unreal.Material) or not isinstance(foam, unreal.Texture2D):
    raise RuntimeError("Run bootstrap_scene.py and import_ship.py before the ocean connection step")
base = LIB.get_material_property_input_node(material, unreal.MaterialProperty.MP_BASE_COLOR)
marker = "Imported Ocean-map FoamMapHighFreq overlay"
if base and base.get_editor_property("desc") == marker:
    unreal.log("WARSHIPS_SOURCE_OCEAN_ALREADY_CONNECTED")
else:
    if base is None:
        raise RuntimeError("Ocean base-color expression is missing")
    position = node(material, unreal.MaterialExpressionWorldPosition)
    time = node(material, unreal.MaterialExpressionScalarParameter, parameter_name="WaveTime", default_value=0.0)
    coordinates = custom(material, "return P.xy/4200.0 + float2(T*.006,-T*.003);",
                         {"P": position, "T": time}, unreal.CustomMaterialOutputType.CMOT_FLOAT2)
    texture_sample = node(material, unreal.MaterialExpressionTextureSample, texture=foam)
    connect(coordinates, texture_sample, "UVs")
    # Crest mask uses the same long-wave coefficients as the existing WPO. The
    # source texture supplies breakup detail while the destination controls motion.
    overlay = custom(material, """
float4 Phase = P.x*float4(.00026,-.00041,.00110,-.00210)
             + P.y*float4(.00011,.00051,.00084,.00140)
             - T*float4(.52,.79,1.16,1.64);
float Height = dot(float4(105,47,23,9),sin(Phase));
float Crest = pow(smoothstep(110,180,Height),2);
float Breakup = smoothstep(.55,.92,Foam.g);
return lerp(Base,float3(.46,.57,.58),Crest*Breakup*.12);
""", {"P": position, "T": time, "Foam": texture_sample, "Base": base},
                     unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    overlay.set_editor_property("desc", marker)
    if not LIB.connect_material_property(overlay, "", unreal.MaterialProperty.MP_BASE_COLOR):
        raise RuntimeError("Could not connect source foam overlay")
    LIB.layout_material_expressions(material)
    LIB.recompile_material(material)
    ASSETS.save_loaded_asset(material)
mesh.set_material(0, material)
ASSETS.save_loaded_asset(mesh)
unreal.log("WARSHIPS_SOURCE_OCEAN_COMPLETE")
