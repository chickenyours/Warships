"""Import original particle atlases and build their UE soft-particle materials."""
from pathlib import Path
import runpy
import unreal

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "Assets/SourceVfx"
DEST = "/Game/Naval/SourceVfx"
ASSETS = unreal.EditorAssetLibrary
EDIT = unreal.MaterialEditingLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
helpers = runpy.run_path(str(ROOT / "Tools/bootstrap_scene.py"))
expression = helpers["expression"]
connect = helpers["connect"]
custom = helpers["custom"]
link = helpers["property_link"]
FLOAT4 = unreal.CustomMaterialOutputType.CMOT_FLOAT4
FLOAT3 = unreal.CustomMaterialOutputType.CMOT_FLOAT3
FLOAT1 = unreal.CustomMaterialOutputType.CMOT_FLOAT1

MATERIALS = {
    "M_BowSpray": ("Smoke_run_7x7", "Smoke_run_splashy_7x7_MVEA", None, "spray"),
    "M_MuzzleCurved": ("Smoke_curved_7x7", None, "fire_yellow_1_HDR", "muzzle"),
    "M_MuzzleRound": ("Smoke_sphere_7x7", None, "fire_yellow_1_HDR", "muzzle"),
    "M_MuzzleSoot": ("Smoke_run_7x7", None, None, "soot"),
    "M_ImpactFlash": ("Smoke_sphere_7x7", None, "fire_pale_yellow_AP", "fire"),
    "M_ImpactSmoke": ("Smoke_curved_7x7", None, "fire_yellow_3_HDR", "smoke"),
    "M_ImpactRoundSmoke": ("Smoke_sphere_7x7", None, "fire_yellow_3_HDR", "smoke"),
    "M_SprayColumn": ("Water_expl_1_6x6", None, None, "water"),
    "M_SpraySheets": ("Water_expl_2_6x6", None, None, "water"),
    "M_SprayMist": ("Smoke_run_7x7", None, None, "water"),
    "M_GroundDust": ("Smoke_curved_7x7", None, "fire_yellow", "smoke"),
    "M_GroundBurst": ("Smoke_with_trails_7x7", None, "fire_yellow_2", "smoke"),
    "M_ImpactDebris": ("Metal_6x6", None, "fire_yellow_CLAMP_3_HDR", "fire"),
}


def texture(name, *, color=False, normal=False, mips=False):
    path = f"{DEST}/{name}"
    asset = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else None
    if asset is None:
        hdr = SOURCE / f"{name}.dds"
        filename = hdr if hdr.is_file() else SOURCE / f"{name}.png"
        if not filename.is_file():
            raise RuntimeError(f"Missing original VFX texture {name}")
        task = unreal.AssetImportTask()
        task.filename = str(filename)
        task.destination_path = DEST
        task.destination_name = name
        task.automated = True
        TOOLS.import_asset_tasks([task])
        asset = ASSETS.load_asset(path)
        if not isinstance(asset, unreal.Texture2D):
            raise RuntimeError(f"Could not import original VFX texture {filename}")
        asset.set_editor_property("srgb", color)
        compression = (unreal.TextureCompressionSettings.TC_HDR if filename.suffix == ".dds"
                       else unreal.TextureCompressionSettings.TC_NORMALMAP if normal
                       else unreal.TextureCompressionSettings.TC_DEFAULT if color
                       else unreal.TextureCompressionSettings.TC_MASKS)
        asset.set_editor_property("compression_settings", compression)
        asset.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_FROM_TEXTURE_GROUP
                                  if mips else unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
        asset.set_editor_property("address_x", unreal.TextureAddress.TA_CLAMP)
        asset.set_editor_property("address_y", unreal.TextureAddress.TA_CLAMP)
        asset.set_editor_property("never_stream", True)
        ASSETS.save_loaded_asset(asset)
    return asset


def material(name):
    path = f"{DEST}/{name}"
    mat = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else None
    if mat is None:
        mat = TOOLS.create_asset(name, DEST, unreal.Material, unreal.MaterialFactoryNew())
    while EDIT.get_num_material_expressions(mat):
        EDIT.delete_all_material_expressions(mat)
    return mat


def save_material(mat):
    EDIT.recompile_material(mat)
    if not ASSETS.save_loaded_asset(mat):
        raise RuntimeError(f"Could not save material {mat.get_name()}")


def build(name, atlas, motion, ramp, mode):
    mat = material(name)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_ALPHA_COMPOSITE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", True)
    mat.set_editor_property("translucency_pass", unreal.MaterialTranslucencyPass.MTP_BEFORE_DOF)
    coords = [expression(mat, unreal.MaterialExpressionTextureCoordinate, coordinate_index=i) for i in range(3)]

    def tex(name):
        asset = texture(name)
        sampler = (unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR
                   if (SOURCE / f"{name}.dds").is_file() else unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
        return expression(mat, unreal.MaterialExpressionTextureObject, texture=asset, sampler_type=sampler)

    inputs = {"Atlas": tex(atlas + "_LM"), "Motion": tex(motion or atlas + "_MVEA"),
              "UV0": coords[0], "UV1": coords[1], "Blend": coords[2]}
    # Original particles_024 uses the lightmapped (B,G) motion vectors and
    # blends adjacent atlas frames before sampling the colour ramp.
    code = """
float2 Warp0=Texture2DSample(Motion,MotionSampler,UV0).bg*2-1;
float2 Warp1=Texture2DSample(Motion,MotionSampler,UV1).bg*2-1;
float2 A=UV0-Warp0*(Blend.x*Blend.y);
float2 B=UV1+Warp1*((1-Blend.x)*Blend.y);
"""
    if mode in ("muzzle", "soot"):
        code += """
// Keep motion-vector samples inside their own cells as the smoke grows.
float2 CellA=floor(UV0*7), CellB=floor(UV1*7);
A=clamp(A,(CellA+.007)/7,(CellA+.993)/7);
B=clamp(B,(CellB+.007)/7,(CellB+.993)/7);
float2 CardUV=frac(UV0*7);
float2 Edge=min(CardUV,1-CardUV);
float Feather=smoothstep(0,.14,min(Edge.x,Edge.y));
"""
    code += """
float4 LM=lerp(Texture2DSample(Atlas,AtlasSampler,A),Texture2DSample(Atlas,AtlasSampler,B),Blend.x);
float3 LightWeights=pow(saturate(LM.rgb),2.2);
float Illum=dot(LightWeights,float3(.35,.45,.20));
float Opacity=LM.a;
"""
    if mode == "spray":
        code += """
float4 MV=lerp(Texture2DSample(Motion,MotionSampler,A),Texture2DSample(Motion,MotionSampler,B),Blend.x);
Opacity=MV.a*.75;
float3 RGB=(.34+.44*Illum+MV.r*.12)*float3(.80,.91,1.0);
"""
    elif mode == "water":
        code += "float3 RGB=(.33+.45*Illum)*float3(.81,.92,1.0);\n"
    elif mode in ("muzzle", "soot"):
        # Recover the billowing shape from the source light map, with a darker
        # diffuse range for gun soot under UE's daylight exposure.
        code += """
Opacity*=Feather;
float3 RGB=lerp(float3(.020,.017,.015),float3(.185,.167,.150),Illum);
"""
        if mode == "muzzle":
            inputs["Ramp"] = tex(ramp)
            inputs["Lighting"] = expression(mat, unreal.MaterialExpressionTextureCoordinate, coordinate_index=3)
            code += """
float4 Fire=Texture2DSample(Ramp,RampSampler,float2(1-LightWeights.r,.5));
RGB+=Fire.rgb*Fire.a*Lighting.x*.82;
"""
    else:
        inputs["Ramp"] = tex(ramp)
        inputs["Lighting"] = expression(mat, unreal.MaterialExpressionTextureCoordinate, coordinate_index=3)
        code += """
float4 Fire=Texture2DSample(Ramp,RampSampler,float2(1-LightWeights.r,.5));
float3 RGB=(.055+.20*Illum)+Fire.rgb*Fire.a*Lighting.x;
"""
    data = custom(mat, code + "return float4(RGB,Opacity);", inputs, FLOAT4)
    vertex = expression(mat, unreal.MaterialExpressionVertexColor)
    opacity = custom(mat, "return saturate(Data.a*TintAlpha);",
                     {"Data": data, "TintAlpha": vertex}, FLOAT1)
    connect(vertex, opacity, "TintAlpha", "A")
    soft = expression(mat, unreal.MaterialExpressionDepthFade,
                      fade_distance_default=150.0 if mode == "spray" else 260.0)
    connect(opacity, soft, "Opacity")
    color = custom(mat, "return Data.rgb * Tint.rgb * (4*9410.137) * Alpha;",
                   {"Data": data, "Tint": vertex, "Alpha": soft}, FLOAT3)
    link(soft, unreal.MaterialProperty.MP_OPACITY)
    link(color, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    save_material(mat)


def shell_emission_material(name):
    mat = material(name)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_ADDITIVE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_UNLIT)
    mat.set_editor_property("two_sided", True)
    mat.set_editor_property("translucency_pass", unreal.MaterialTranslucencyPass.MTP_BEFORE_DOF)
    return mat


def build_shell_body(name, tint):
    sampler = unreal.MaterialSamplerType
    mat = material(name)
    mat.set_editor_property("blend_mode", unreal.BlendMode.BLEND_OPAQUE)
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_DEFAULT_LIT)
    diffuse = expression(mat, unreal.MaterialExpressionTextureSample,
                         texture=texture("CPA001_Shell_Main_a", color=True, mips=True),
                         sampler_type=sampler.SAMPLERTYPE_COLOR)
    normal = expression(mat, unreal.MaterialExpressionTextureSample,
                        texture=texture("CPA001_Shell_Main_n", normal=True, mips=True),
                        sampler_type=sampler.SAMPLERTYPE_NORMAL)
    masks = expression(mat, unreal.MaterialExpressionTextureSample,
                       texture=texture("CPA001_Shell_Main_mg", mips=True),
                       sampler_type=sampler.SAMPLERTYPE_MASKS)
    ramp = expression(mat, unreal.MaterialExpressionTextureObject,
                      texture=texture("incandescenceMap"), sampler_type=sampler.SAMPLERTYPE_MASKS)
    link(diffuse, unreal.MaterialProperty.MP_BASE_COLOR, "RGB")
    link(normal, unreal.MaterialProperty.MP_NORMAL, "RGB")
    link(masks, unreal.MaterialProperty.MP_METALLIC, "G")
    roughness = custom(mat, "return max(.16,1-Gloss);", {"Gloss": masks}, FLOAT1)
    connect(masks, roughness, "Gloss", "R")
    link(roughness, unreal.MaterialProperty.MP_ROUGHNESS)
    emissive = custom(mat, """
float4 Hot=Texture2DSample(Ramp,RampSampler,float2(saturate(Heat),.5));
return lerp(Hot.rgb,SHELL_TINT,Hot.a)*Hot.a*(9410.137*.68);
""".replace("SHELL_TINT", tint), {"Heat": masks, "Ramp": ramp}, FLOAT3)
    connect(masks, emissive, "Heat", "A")
    link(emissive, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    save_material(mat)
    return mat


def build_shell_head(name, tint):
    head = shell_emission_material(name)
    uv = expression(head, unreal.MaterialExpressionTextureCoordinate)
    packed = expression(head, unreal.MaterialExpressionTextureObject,
                        texture=texture("CPA000_trail_head_alpha_a", mips=True),
                        sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
    emission = custom(head, """
float3 M=Texture2DSample(HeadMap,HeadMapSampler,UV).rgb;
float Silhouette=pow(saturate(1-abs(UV.y*2-1)),2);
return SHELL_TINT * (M.g*.6+M.b*.4) * Silhouette * (9410.137*.15);
""".replace("SHELL_TINT", tint), {"HeadMap": packed, "UV": uv}, FLOAT3)
    link(emission, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    save_material(head)
    return head


def build_shell():
    cyan, white = "float3(.53,.855,.925)", "float3(1.,1.,1.)"
    mat = build_shell_body("M_ShellBody", cyan)
    head = build_shell_head("M_ShellHead", cyan)
    build_shell_body("M_SecondaryShellBody", white)
    build_shell_head("M_SecondaryShellHead", white)
    for name, atlas, strength, tint in (("M_ShellTrailOwn", "Trail_GK_Own", 1.14, cyan),
                                       ("M_ShellTrail", "Trail_GK", .85, cyan),
                                       ("M_SecondaryShellTrail", "Trail_PMK_Own", 1.70, white)):
        trail = shell_emission_material(name)
        trace = expression(trail, unreal.MaterialExpressionTextureSample,
                           texture=texture(atlas), sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_MASKS)
        emission = custom(trail, f"return Trace.rgb * {tint} * (9410.137*{strength});",
                          {"Trace": trace}, FLOAT3)
        link(trace, unreal.MaterialProperty.MP_OPACITY, "A")
        link(emission, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
        save_material(trail)

    name = "SM_SourceShell"
    path = f"{DEST}/{name}"
    mesh = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else None
    if mesh is None:
        options = unreal.FbxImportUI()
        options.set_editor_property("automated_import_should_detect_type", False)
        options.set_editor_property("mesh_type_to_import", unreal.FBXImportType.FBXIT_STATIC_MESH)
        options.set_editor_property("import_as_skeletal", False)
        options.set_editor_property("import_materials", False)
        options.set_editor_property("import_textures", False)
        data = options.static_mesh_import_data
        data.set_editor_property("combine_meshes", True)
        data.set_editor_property("auto_generate_collision", False)
        data.set_editor_property("generate_lightmap_u_vs", False)
        data.set_editor_property("convert_scene", True)
        data.set_editor_property("convert_scene_unit", True)
        data.set_editor_property("force_front_x_axis", False)
        data.set_editor_property("normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
        task = unreal.AssetImportTask()
        task.filename = str(SOURCE / f"{name}.fbx")
        task.destination_path = DEST
        task.destination_name = name
        task.automated = True
        task.options = options
        TOOLS.import_asset_tasks([task])
        mesh = ASSETS.load_asset(path)
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError("Missing imported artillery shell mesh")
    slots = mesh.get_editor_property("static_materials")
    expected = {"BODY_1": mat, "HEAD_3": head}
    for slot in slots:
        imported = str(slot.get_editor_property("imported_material_slot_name"))
        slot.set_editor_property("material_interface", expected.pop(imported))
    if expected:
        raise RuntimeError(f"Missing shell material slots {tuple(expected)}")
    mesh.set_editor_property("static_materials", slots)
    bounds = mesh.get_bounding_box()
    extent = bounds.max - bounds.min
    if not 560. < extent.x < 600. or not 425. < extent.y < 465.:
        raise RuntimeError(f"Unexpected original shell scale/axis: {bounds}")
    if not ASSETS.save_loaded_asset(mesh):
        raise RuntimeError("Could not save artillery shell mesh")
    unreal.log(f"NAVAL_SOURCE_SHELL_ASSET_READY bounds={bounds} slots=2")


def main():
    ASSETS.make_directory(DEST)
    for name, inputs in MATERIALS.items():
        build(name, *inputs)
    build_shell()
    unreal.log(f"NAVAL_SOURCE_VFX_ASSETS_READY materials={len(MATERIALS)}")


if __name__ == "__main__":
    main()
