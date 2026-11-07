"""Run with UnrealEditor-Cmd -ExecutePythonScript=<this file> to create the trial assets.

All meshes, materials and wave expressions in this script are original prototype
content. Imported World of Warships models are handled by the separate importer.
"""
import os
import unreal


LIB = unreal.MaterialEditingLibrary
ASSETS = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
NAVAL = "/Game/Naval"


def expression(material, expression_type, **properties):
    node = LIB.create_material_expression(material, expression_type)
    for key, value in properties.items():
        node.set_editor_property(key, value)
    return node


def scalar(material, name, value):
    return expression(material, unreal.MaterialExpressionScalarParameter,
                      parameter_name=name, default_value=float(value))


def constant(material, value):
    return expression(material, unreal.MaterialExpressionConstant, r=float(value))


def vector(material, name, color):
    return expression(material, unreal.MaterialExpressionVectorParameter,
                      parameter_name=name, default_value=unreal.LinearColor(*color))


def connect(source, target, pin, output=""):
    if not LIB.connect_material_expressions(source, output, target, pin):
        raise RuntimeError("Material connection failed: {}".format(pin))


def property_link(source, prop, output=""):
    if not LIB.connect_material_property(source, output, prop):
        raise RuntimeError("Material output connection failed: {}".format(prop))


def custom(material, code, inputs, output_type):
    node = expression(material, unreal.MaterialExpressionCustom,
                      code=code, output_type=output_type)
    custom_inputs = []
    for name in inputs:
        custom_input = unreal.CustomInput()
        custom_input.set_editor_property("input_name", name)
        custom_inputs.append(custom_input)
    node.set_editor_property("inputs", custom_inputs)
    for name, source in inputs.items():
        connect(source, node, name)
    return node


def material(name, translucent=False, unlit=False):
    path = NAVAL + "/" + name
    mat = unreal.load_asset(path)
    if mat is None:
        mat = TOOLS.create_asset(name, NAVAL, unreal.Material, unreal.MaterialFactoryNew())
    # UE 5.7 removes nodes from the live array it is iterating. Repeat until
    # the graph is empty so stale custom outputs cannot survive regeneration.
    count = LIB.get_num_material_expressions(mat)
    while count:
        LIB.delete_all_material_expressions(mat)
        remaining = LIB.get_num_material_expressions(mat)
        if remaining >= count:
            raise RuntimeError(f"Could not clear material expressions in {path}")
        count = remaining
    mat.set_editor_property("two_sided", True)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_TRANSLUCENT if translucent else unreal.BlendMode.BLEND_OPAQUE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT if unlit else unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    return mat


def save_material(mat):
    LIB.layout_material_expressions(mat)
    LIB.recompile_material(mat)
    ASSETS.save_loaded_asset(mat)


def plain_material(name, color, roughness, metallic=0.0, glow=0.0):
    mat = material(name)
    tint = vector(mat, "Tint", color)
    property_link(tint, unreal.MaterialProperty.MP_BASE_COLOR)
    property_link(constant(mat, roughness), unreal.MaterialProperty.MP_ROUGHNESS)
    property_link(constant(mat, metallic), unreal.MaterialProperty.MP_METALLIC)
    if glow:
        emission = custom(mat, "return Tint * Glow;", {"Tint": tint, "Glow": scalar(mat, "Glow", glow)},
                          unreal.CustomMaterialOutputType.CMOT_FLOAT3)
        property_link(emission, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    save_material(mat)


def build_ocean():
    mat = material("M_Ocean")
    mat.set_editor_property("tangent_space_normal", False)
    position = expression(mat, unreal.MaterialExpressionWorldPosition)
    time = scalar(mat, "WaveTime", 0.0)
    wave = custom(mat, """
float4 A = float4(105,47,23,9);
float4 Kx = float4(.00026,-.00041,.00110,-.00210);
float4 Ky = float4(.00011,.00051,.00084,.00140);
float4 W = float4(.52,.79,1.16,1.64);
float4 Phase = P.x * Kx + P.y * Ky - T * W;
float Height = dot(A, sin(Phase));
float2 Slope = float2(dot(A * Kx, cos(Phase)), dot(A * Ky, cos(Phase)));
return float4(normalize(float3(-Slope,1)), Height);
""", {"P": position, "T": time}, unreal.CustomMaterialOutputType.CMOT_FLOAT4)
    offset = custom(mat, "return float3(0,0,Wave.w);", {"Wave": wave}, unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    property_link(offset, unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)
    normal = custom(mat, """
float4 Kx = float4(.00026,-.00041,.00110,-.00210);
float4 Ky = float4(.00011,.00051,.00084,.00140);
float4 Phase = P.x*Kx + P.y*Ky - T*float4(.52,.79,1.16,1.64);
float4 Filter = exp(-1.5 * fwidth(Phase) * fwidth(Phase));
float4 Amplitude = float4(105,47,23,9);
float2 Slope = float2(dot(Amplitude*Kx,cos(Phase)*Filter),dot(Amplitude*Ky,cos(Phase)*Filter));
float2 Warp = float2(sin(P.x*.00031+P.y*.00021),sin(P.x*-.00017+P.y*.00037));
float2 Q = P.xy + Warp*420;
float3 SmallPhase = float3(dot(Q,float2(.0021,.0007)),dot(Q,float2(-.0012,.0028)),dot(Q,float2(.0037,-.0019)))
                  - T*float3(1.4,1.7,2.1);
float3 SmallFilter = exp(-1.5 * fwidth(SmallPhase) * fwidth(SmallPhase));
float3 Fine = cos(SmallPhase) * SmallFilter * float3(.012,.008,.004);
Slope += float2(Fine.x*.949-Fine.y*.394+Fine.z*.89,Fine.x*.316+Fine.y*.919-Fine.z*.457);
return normalize(float3(-Slope,1));
""", {"P": position, "T": time, "Wave": wave}, unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    property_link(normal, unreal.MaterialProperty.MP_NORMAL)
    color = custom(mat, """
float Shore = 1-smoothstep(42000,74000,length(P.xy*float2(1,1.25)));
float3 Water = lerp(float3(.006,.034,.052),float3(.023,.115,.125),Shore);
float Crest = pow(saturate((Wave.w-110)/74),5)*.05;
return lerp(Water,float3(.48,.58,.58),Crest);
""", {"P": position, "Wave": wave}, unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    property_link(color, unreal.MaterialProperty.MP_BASE_COLOR)
    property_link(constant(mat, .28), unreal.MaterialProperty.MP_ROUGHNESS)
    property_link(constant(mat, 0.0), unreal.MaterialProperty.MP_METALLIC)
    property_link(constant(mat, .25), unreal.MaterialProperty.MP_SPECULAR)
    save_material(mat)


def build_island():
    mat = material("M_Island")
    position = expression(mat, unreal.MaterialExpressionWorldPosition)
    vertex = expression(mat, unreal.MaterialExpressionVertexColor)
    color = custom(mat, """
float2 Phase = float2(P.x*.008+sin(P.y*.012),P.x*.0011+P.z*.0028);
float2 Filter = exp(-1.5*fwidth(Phase)*fwidth(Phase));
float Grain = .82 + dot(sin(Phase)*Filter,float2(.10,.08));
return C.rgb*Grain;
""", {"P": position, "C": vertex}, unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    property_link(color, unreal.MaterialProperty.MP_BASE_COLOR)
    property_link(constant(mat, .92), unreal.MaterialProperty.MP_ROUGHNESS)
    save_material(mat)
    plain_material("M_Rock", (.21, .20, .17, 1), .92)


def build_foam():
    for name, shoreline in [("M_Foam", False), ("M_Shore", True)]:
        mat = material(name, translucent=True)
        uv = expression(mat, unreal.MaterialExpressionTextureCoordinate)
        time = expression(mat, unreal.MaterialExpressionTime)
        fade = scalar(mat, "Fade", .75 if shoreline else .5)
        tint = vector(mat, "Tint", (.68, .79, .79, 1))
        code = """
float Noise = sin(UV.x*37+sin(UV.y*41+T*.9))*sin(UV.y*31+T*.7);
float Mask = saturate((1-length((UV-.5)*2))*3);
return saturate(Mask*(.44+Noise*.3)*Fade);
"""
        if shoreline:
            code = """
float Wave = .5+.5*sin(UV.y*15-T*1.1+sin(UV.x*5));
float Edge = smoothstep(0,.12,UV.y)*(1-smoothstep(.5,1,UV.y));
float Noise = .55+.45*sin(UV.x*53+sin(UV.y*31+T));
return saturate(Edge*Wave*Noise*Fade);
"""
        opacity = custom(mat, code, {"UV": uv, "T": time, "Fade": fade}, unreal.CustomMaterialOutputType.CMOT_FLOAT1)
        property_link(tint, unreal.MaterialProperty.MP_BASE_COLOR)
        property_link(opacity, unreal.MaterialProperty.MP_OPACITY)
        property_link(constant(mat, .7), unreal.MaterialProperty.MP_ROUGHNESS)
        save_material(mat)


def build_effect():
    mat = material("M_FX", translucent=True)
    tint = vector(mat, "Tint", (1, .35, .06, 1))
    fade = scalar(mat, "Fade", 1)
    glow = scalar(mat, "Glow", 0)
    fresnel = expression(mat, unreal.MaterialExpressionFresnel, exponent=1.2, base_reflect_fraction=.0)
    opacity = custom(mat, "return saturate((1-F)*Fade);", {"F": fresnel, "Fade": fade}, unreal.CustomMaterialOutputType.CMOT_FLOAT1)
    emission = custom(mat, "return Tint * Glow;", {"Tint": tint, "Glow": glow}, unreal.CustomMaterialOutputType.CMOT_FLOAT3)
    property_link(tint, unreal.MaterialProperty.MP_BASE_COLOR)
    property_link(opacity, unreal.MaterialProperty.MP_OPACITY)
    property_link(emission, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    property_link(constant(mat, .9), unreal.MaterialProperty.MP_ROUGHNESS)
    save_material(mat)


def import_audio():
    project_root = unreal.Paths.project_dir()
    source = os.path.join(project_root, "Assets", "Audio")
    if not os.path.isdir(source):
        source = os.path.abspath(os.path.join(os.path.dirname(__file__), "..", "Assets", "Audio"))
    tasks = []
    for filename in sorted(os.listdir(source)):
        if not filename.lower().endswith(".wav"):
            continue
        task = unreal.AssetImportTask()
        task.filename = os.path.join(source, filename)
        task.destination_path = NAVAL + "/Audio"
        task.automated = True
        task.replace_existing = True
        task.save = True
        tasks.append(task)
    TOOLS.import_asset_tasks(tasks)
    for name in ("ocean", "engine"):
        sound = unreal.load_asset(NAVAL + "/Audio/" + name)
        if sound:
            sound.set_editor_property("looping", True)
            ASSETS.save_loaded_asset(sound)


def main():
    ASSETS.make_directory(NAVAL)
    ASSETS.make_directory(NAVAL + "/Audio")
    ASSETS.make_directory("/Game/Maps")
    build_ocean()
    build_island()
    build_foam()
    build_effect()
    plain_material("M_Hull", (.24, .27, .29, 1), .48, .55)
    plain_material("M_Steel", (.24, .27, .29, 1), .48, .55)
    plain_material("M_Deck", (.19, .15, .10, 1), .82)
    plain_material("M_Dark", (.035, .045, .05, 1), .55, .4)
    plain_material("M_Glass", (.025, .055, .07, 1), .13, .6)
    plain_material("M_Tracer", (1, .62, .18, 1), .4, 0, 26000)
    import_audio()
    level_subsystem = unreal.get_editor_subsystem(unreal.LevelEditorSubsystem)
    map_path = "/Game/Maps/Archipelago"
    if not ASSETS.does_asset_exist(map_path):
        if not level_subsystem.new_level(map_path):
            raise RuntimeError("Could not create trial map")
        level_subsystem.save_current_level()
    else:
        level_subsystem.load_level(map_path)
    actors = unreal.get_editor_subsystem(unreal.EditorActorSubsystem)
    if not any(isinstance(actor, unreal.PlayerStart) for actor in actors.get_all_level_actors()):
        actors.spawn_actor_from_class(unreal.PlayerStart, unreal.Vector(-110000, -80000, 2000))
    level_subsystem.save_current_level()
    ASSETS.save_directory(NAVAL, only_if_is_dirty=False, recursive=True)
    unreal.log("WARSHIPS_BOOTSTRAP_COMPLETE")


if __name__ == "__main__":
    main()
