"""Build UE5 FFT water and source-texture wake materials; no maps are changed.

Run with UnrealEditor-Cmd -ExecutePythonScript=<this file>. FFT data comes from
the project's OceanFFT runtime module, not from this script. The optical adapter
and wake compositing are original UE implementations. Extracted WoWS textures
retain their identities in Assets/OceanV2/Textures/manifest.json.

Runtime contract:
  Disp0/1/2: float4(dx, dy, height, 0), metres, wrapped mipmapped textures.
  Grad0/1/2: float4(slopeX, slopeY, foam history, source surface u).
  PatchLengths.xyz: 30000, 6000, 700 centimetres. WaveTime: seconds.
  ShipPosition: world centimetres. ShipForward.xy: unit heading.
  ShipSpeedKnots: signed speed. Mesh wake UV0: across 0..1, along metres / 30.
  Wake vertex RGBA: intensity, normalized speed, side identifier, remaining life.
  Surface wake: WakePoint0..31 RGBA=(worldXcm,worldYcm,createdTime,strength),
  WakePointCount=valid point count, old to new; negative strength breaks a strip.
"""
from pathlib import Path
import json
import runpy
import struct
import sys
import zlib

import unreal


ROOT = Path(__file__).resolve().parents[1]
HELPERS = runpy.run_path(str(Path(__file__).with_name("bootstrap_scene.py")))
expression = HELPERS["expression"]
scalar = HELPERS["scalar"]
constant = HELPERS["constant"]
vector = HELPERS["vector"]
connect = HELPERS["connect"]
property_link = HELPERS["property_link"]
custom = HELPERS["custom"]
material = HELPERS["material"]
save_material = HELPERS["save_material"]
ASSETS = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
DESTINATION = "/Game/Naval/OceanV2"
FLOAT1 = unreal.CustomMaterialOutputType.CMOT_FLOAT1
FLOAT2 = unreal.CustomMaterialOutputType.CMOT_FLOAT2
FLOAT3 = unreal.CustomMaterialOutputType.CMOT_FLOAT3
FLOAT4 = unreal.CustomMaterialOutputType.CMOT_FLOAT4
TEXTURE_NAMES = ("T_FFTZero", "foamTile", "Foam_8x8_foam", "Foam_noise_8x8_foam",
                 "Foam_dop_8x8_foam", "FoamMapLowFreq", "FoamMapHighFreq", "waves_variation")
SOURCE_MASK_NAMES = ("FoamMapLowFreq", "FoamMapHighFreq", "waves_variation", "space_variation_map")
SOURCE_PROBE = DESTINATION + "/T_OceanSourceProbe"


def make_zero_png(path):
    """Small linear zero default, using only Python's standard library."""
    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data) & 0xFFFFFFFF)
    path.parent.mkdir(parents=True, exist_ok=True)
    raw = b"\0" + b"\0\0\0\0" * 4
    path.write_bytes(b"\x89PNG\r\n\x1a\n"
                     + chunk(b"IHDR", struct.pack(">2I5B", 4, 4, 8, 6, 0, 0, 0))
                     + chunk(b"IDAT", zlib.compress(raw * 4)) + chunk(b"IEND", b""))


def load_textures():
    textures = {name: ASSETS.load_asset(DESTINATION + "/" + name) for name in TEXTURE_NAMES}
    for name, texture in textures.items():
        if not isinstance(texture, unreal.Texture2D):
            raise RuntimeError("Missing ocean texture: " + name)
    return textures


def import_textures():
    ASSETS.make_directory(DESTINATION)
    folder = ROOT / "Assets" / "OceanV2" / "Textures"
    make_zero_png(folder / "T_FFTZero.png")
    tasks = []
    for name in TEXTURE_NAMES:
        filename = folder / (name + ".png")
        if not filename.is_file():
            raise RuntimeError("Missing extracted ocean texture: " + str(filename))
        task = unreal.AssetImportTask()
        task.filename = str(filename)
        task.destination_path = DESTINATION
        task.destination_name = name
        task.automated = True
        task.replace_existing = True
        task.save = True
        tasks.append(task)
    TOOLS.import_asset_tasks(tasks)
    result = load_textures()
    for name, texture in result.items():
        # These are data masks, not RGB artwork. A color-space conversion would
        # change wave/foam amplitudes and corrupt the atlas' packed channels.
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
        texture.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
        texture.set_editor_property("address_y", unreal.TextureAddress.TA_WRAP)
        texture.set_editor_property("filter", unreal.TextureFilter.TF_TRILINEAR)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_SIMPLE_AVERAGE)
        if name == "waves_variation":
            texture.set_editor_property("never_stream", True)
        ASSETS.save_loaded_asset(texture)
    return result


def import_source_masks(textures):
    folder = ROOT / "Assets" / "OceanV2" / "SourceMasks" / "Decoded"
    tasks = []
    for name in SOURCE_MASK_NAMES:
        filename = folder / (name + ".dds")
        if not filename.is_file():
            raise RuntimeError("Missing decoded source mips: " + str(filename))
        task = unreal.AssetImportTask()
        task.filename = str(filename)
        task.destination_path = DESTINATION
        task.destination_name = name
        task.automated = True
        task.replace_existing = True
        task.save = False
        tasks.append(task)
    TOOLS.import_asset_tasks(tasks)
    for name, task in zip(SOURCE_MASK_NAMES, tasks):
        imported = task.get_objects()
        if len(imported) != 1 or not isinstance(imported[0], unreal.Texture2D):
            raise RuntimeError("Source DDS import failed: " + name)
        texture = imported[0]
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_LEAVE_EXISTING_MIPS)
        address = unreal.TextureAddress.TA_CLAMP if name == "space_variation_map" else unreal.TextureAddress.TA_WRAP
        texture.set_editor_property("address_x", address)
        texture.set_editor_property("address_y", address)
        texture.set_editor_property("filter", unreal.TextureFilter.TF_TRILINEAR)
        texture.set_editor_property("never_stream", True)
        if not ASSETS.save_loaded_asset(texture):
            raise RuntimeError("Source DDS save failed: " + name)
        textures[name] = texture
    unreal.log("WARSHIPS_SOURCE_MASK_MIPS_IMPORTED count=" + str(len(tasks)))


def texture_object(mat, name, texture):
    return expression(mat, unreal.MaterialExpressionTextureObjectParameter,
                      parameter_name=name, texture=texture,
                      sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)

def packed_parameter(mat, name, default):
    parameter = vector(mat, name, default)
    packed = expression(mat, unreal.MaterialExpressionAppendVector)
    connect(parameter, packed, "A")
    connect(parameter, packed, "B", "A")
    return packed


def load_source_probe():
    probe = ASSETS.load_asset(SOURCE_PROBE) if ASSETS.does_asset_exist(SOURCE_PROBE) else None
    if probe is None:
        task = unreal.AssetImportTask()
        task.filename = str(ROOT / "Assets" / "OceanV3" / "T_OceanSourceProbe.dds")
        task.destination_path = DESTINATION
        task.destination_name = "T_OceanSourceProbe"
        task.automated = True
        task.save = False
        TOOLS.import_asset_tasks([task])
        probe = ASSETS.load_asset(SOURCE_PROBE)
    if not isinstance(probe, unreal.TextureCube):
        raise RuntimeError("The source Ocean probe must import as a TextureCube")
    probe.set_editor_property("srgb", False)
    probe.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_HDR)
    probe.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_LEAVE_EXISTING_MIPS)
    ASSETS.save_loaded_asset(probe)
    return probe


def common_nodes(mat, textures):
    position = expression(mat, unreal.MaterialExpressionWorldPosition,
                          world_position_shader_offset=unreal.WorldPositionIncludedOffsets.WPT_EXCLUDE_ALL_SHADER_OFFSETS)
    wave_position = expression(mat, unreal.MaterialExpressionWorldPosition,
                               world_position_shader_offset=unreal.WorldPositionIncludedOffsets.WPT_CAMERA_RELATIVE_NO_OFFSETS)
    surface_wave_position = expression(mat, unreal.MaterialExpressionWorldPosition,
                                        world_position_shader_offset=unreal.WorldPositionIncludedOffsets.WPT_CAMERA_RELATIVE)
    result = {"P": position,
              "WaveP": wave_position,
              "SurfaceWaveP": surface_wave_position,
              "BinocularFactor": scalar(mat, "OceanBinocularFactor", 0),
              "View": expression(mat, unreal.MaterialExpressionCameraPositionWS),
              "Lengths": vector(mat, "PatchLengths", (30000, 6000, 700, 0)),
              "WavePhase01": packed_parameter(mat, "WavePhase01", (0, 0, 0, 0)),
              "WavePhase2": packed_parameter(mat, "WavePhase2", (0, 0, 0, 0)),
               "WaveWarpPhase01": packed_parameter(mat, "WaveWarpPhase01", (0, 0, 0, 0)),
               "WaveWarpPhase2": packed_parameter(mat, "WaveWarpPhase2", (0, 0, 0, 0)),
              "MacroPhase": vector(mat, "MacroPhase", (0, 0, 0, 0)),
               "MacroWarpStrength": scalar(mat, "MacroWarpStrength", 0),
               "SourceFidelity": scalar(mat, "SourceFidelity", 0),
               "VariationExtra": packed_parameter(mat, "SourceVariationExtra", (0,.5,0,2)),
              "T": scalar(mat, "WaveTime", 0.0),
              "Ship": vector(mat, "ShipPosition", (0, 0, 0, 0)),
              "Forward": vector(mat, "ShipForward", (1, 0, 0, 0)),
              "Speed": scalar(mat, "ShipSpeedKnots", 0.0)}
    # sea_012 writes these derivatives of the interpolated pre-displacement
    # coordinates to RT1. Reuse the same footprint in the UE surface pass.
    result["WaveFootprint"] = custom(mat, "return float4(ddx_coarse(WaveP.xy),ddy_coarse(WaveP.xy));",
                                     {"WaveP": wave_position}, FLOAT4)
    result["Variation"] = texture_object(mat, "WaterVariation", textures["waves_variation"])
    for prefix in ("Disp", "Grad"):
        for index in range(3):
            result[prefix + str(index)] = texture_object(mat, prefix + str(index), textures["T_FFTZero"])
    result["WarpP"] = custom(mat, """
// Match the double-precision CPU query warp. MacroPhase wraps the camera origin
// before conversion to float, keeping phase stable after long-distance travel.
float A=6.28318530718*(MacroPhase.x+WaveP.x/43000.0+WaveP.y/71000.0);
float B=6.28318530718*(MacroPhase.y+WaveP.x/67000.0-WaveP.y/51000.0);
float C=6.28318530718*(MacroPhase.z+WaveP.x/181000.0+WaveP.y/257000.0);
return WaveP.xy+saturate(MacroWarpStrength)*float2(
    2400.0*sin(A)+1300.0*sin(B+1.2)+1500.0*sin(C+.4),
    2200.0*cos(B)+1000.0*cos(A-.7)+1300.0*cos(C-1.1));
""", {"WaveP": wave_position, "MacroPhase": result["MacroPhase"],
       "MacroWarpStrength": result["MacroWarpStrength"]}, FLOAT2)
    # sea_008: warp each FFT band's own UV, after its world phase and before
    # sampling. The far-distance ramp and sin/cos cross offsets are shared by
    # vertex displacement and the sea_037 gradient/moment samples.
    phases = (("WavePhase01.xy", "WaveWarpPhase01.xy"),
              ("WavePhase01.zw", "WaveWarpPhase01.zw"),
              ("WavePhase2.xy", "WaveWarpPhase2.xy"))
    for index, (phase, warp_phase) in enumerate(phases):
        uv = custom(mat, f"""
float L=max(1.0,Lengths.{('xyz'[index])});
float2 Base=WaveP.xy/L+{phase};
float2 WarpBase=WaveP.xy/L+{warp_phase};
float DistanceBW=length(WaveP.xyz)/1500.0;
#if PIXELSHADER
DistanceBW=length(SurfaceWaveP.xyz)/1500.0;
#endif
float Amp=Extra.z*saturate(DistanceBW*.0238095238-.1904761905);
// Native (U,V) follows (-UE.Y,UE.X). Rotate the native offset back
// into the FFT textures' UE axes after evaluating its biased phase.
float2 NativePhase=Extra.w*(float2(-WarpBase.y,WarpBase.x)+.5/256.0);
float2 SourceUV=Base+Amp*float2(sin(NativePhase.x),-cos(NativePhase.y));
float2 HarborUV=WarpP.xy/L+{phase};
return (SourceFidelity>.5 ? SourceUV : HarborUV)+.5/256.0;
""", {"WaveP": wave_position, "SurfaceWaveP": surface_wave_position, "WarpP": result["WarpP"],
        "Lengths": result["Lengths"],
        "WavePhase01": result["WavePhase01"], "WavePhase2": result["WavePhase2"],
        "WaveWarpPhase01": result["WaveWarpPhase01"], "WaveWarpPhase2": result["WaveWarpPhase2"],
        "Extra": result["VariationExtra"], "SourceFidelity": result["SourceFidelity"]}, FLOAT2)
        uv.set_editor_property("desc", f"sea_008/sea_037 band {index} source UV warp")
        result[f"WaveUV{index}"] = uv
    return result


def add_displacement(mat, nodes, local_water=None, space_variation=None):
    inputs = {key: nodes[key] for key in ("P", "WaveP", "View", "Lengths", "Ship", "Disp0", "Disp1", "Disp2", "WaveUV0", "WaveUV1", "WaveUV2", "SourceFidelity", "VariationExtra")}
    if space_variation is None:
        space_variation = custom(mat, "return float2(1,0);", {}, FLOAT2)
    inputs["Amplitude"] = add_source_variation(mat, nodes, nodes["Variation"], nodes["VariationExtra"],
                                               space_variation, vertex=True)
    inputs["VertexFilter"] = scalar(mat, "OceanVertexFilter", 0)
    inputs["GridFade"] = expression(mat, unreal.MaterialExpressionTextureCoordinate, coordinate_index=1)
    inputs["NativeSeaGrid"] = scalar(mat, "NativeSeaGrid", 0)
    code = """
float3 L = max(Lengths.xyz, float3(1,1,1));
float DistanceBW=length(P.xyz-View.xyz)/1500.0;
float SourceMip=2.0*smoothstep(100.0,200.0,DistanceBW);
float ShortWeight=1.0-saturate(DistanceBW*.025-2.25);
// Harbor retains its earlier vertex-footprint filter. Source profiles use
// sea_008 uses a two-level mip ramp and a band-2 geometry gate.
float Radius=max(abs(P.x-Ship.x),abs(P.y-Ship.y));
float Outer=max(0.0,Radius-35000.0)/1965000.0;
float CellCm=280.0+87723.0*pow(Outer,.6666667);
float Fade=saturate(VertexFilter)*smoothstep(15000.0,35000.0,Radius);
float3 VertexMip=SourceFidelity>.5 ? float3(SourceMip,SourceMip,SourceMip)
    : Fade*clamp(log2(max(1.0,256.0*CellCm/L)),0.0,8.0);
float LongAmplitude=SourceFidelity>.5 ? Amplitude : 1.0;
float ShortAmplitude=SourceFidelity>.5 ? max(Amplitude,VariationExtra.x) : 1.0;
float3 D=Texture2DSampleLevel(Disp0,Disp0Sampler,WaveUV0,VertexMip.x).xyz*LongAmplitude;
D+=Texture2DSampleLevel(Disp1,Disp1Sampler,WaveUV1,VertexMip.y).xyz*LongAmplitude;
if (SourceFidelity<.5 || ShortWeight>.999)
    D+=Texture2DSampleLevel(Disp2,Disp2Sampler,WaveUV2,VertexMip.z).xyz
        *ShortAmplitude*(SourceFidelity>.5 ? ShortWeight : 1.0);
if (SourceFidelity>.5)
    D.xy*=1.0-smoothstep(200.0,300.0,DistanceBW);
float GridWeight=lerp(1.0,GridFade.x,NativeSeaGrid);
return D*100.0*GridWeight;
"""
    if local_water is not None:
        inputs.update(local_water)
        code = code.replace("return D*100.0*GridWeight;", """
float2 LocalUV = (WaveP.xy-LocalDomainRelative.xy)/LocalDomainRelative.z+.5;
float H = all(LocalUV>=0.0) && all(LocalUV<=1.0)
    ? Texture2DSampleLevel(LocalField, LocalFieldSampler, LocalUV, 0).r : 0.0;
return (D*100.0+float3(0,0,min(H,.3)*LocalDomainRelative.w))*GridWeight;
""")
    offset = custom(mat, code, inputs, FLOAT3)
    offset.set_editor_property("desc", "Runtime 3-cascade inverse FFT displacement, metres to centimetres")
    property_link(offset, unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)


def add_gradients(mat, nodes):
    inputs = {key: nodes[key] for key in ("P", "WaveFootprint", "View", "Lengths", "Grad0", "Grad1", "Grad2", "WaveUV0", "WaveUV1", "WaveUV2", "SourceFidelity")}
    result = custom(mat, """
float3 L=max(Lengths.xyz,1.0);
float2 X0=SourceFidelity>.5 ? WaveFootprint.xy/L.x : ddx(WaveUV0);
float2 Y0=SourceFidelity>.5 ? WaveFootprint.zw/L.x : ddy(WaveUV0);
float2 X1=SourceFidelity>.5 ? WaveFootprint.xy/L.y : ddx(WaveUV1);
float2 Y1=SourceFidelity>.5 ? WaveFootprint.zw/L.y : ddy(WaveUV1);
float2 X2=SourceFidelity>.5 ? WaveFootprint.xy/L.z : ddx(WaveUV2);
float2 Y2=SourceFidelity>.5 ? WaveFootprint.zw/L.z : ddy(WaveUV2);
float4 G0 = Texture2DSampleGrad(Grad0, Grad0Sampler, WaveUV0, X0, Y0);
float4 G1 = Texture2DSampleGrad(Grad1, Grad0Sampler, WaveUV1, X1, Y1);
float4 G2 = Texture2DSampleGrad(Grad2, Grad2Sampler, WaveUV2, X2, Y2);
// Preserve the slope of resolved short waves. SampleGrad already integrates
// high frequencies over each pixel before the distance fade takes effect.
float Distant = smoothstep(120000.0,600000.0,length(P.xyz-View.xyz));
float2 Weights = SourceFidelity>.5 ? float2(1.0,1.0)
    : lerp(float2(1.0,1.0),float2(.96,.82),Distant);
return float4(G0.xy+G1.xy*Weights.x+G2.xy*Weights.y,
              G0.z+G1.z+G2.z,min(G0.w,min(G1.w,G2.w)));
""", inputs, FLOAT4)
    result.set_editor_property("desc", "Explicit pixel derivatives select FFT mips and prevent distant shimmer")
    return result


def add_space_variation(mat, nodes, texture, vertex=False):
    # ChunkSpaceTransformConstant, native 0x1408dc5d0. Solomon's space.settings
    # spans chunks -7..6 at 100 BW each, and its V coordinate is inverted.
    body = """
if (Enabled<.5) return float2(1.0,0.0);
const float Span=1400.0*1500.0;
float2 UV=-P.yx/Span+.5;
if (any(UV<0.0) || any(UV>1.0)) return float2(1.0,0.0);
"""
    inputs = {"P": nodes["P"], "SpaceMap": texture,
              "Enabled": scalar(mat, "OceanSpaceVariationEnabled", 0)}
    if vertex:
        body += """
uint Width,Height;
SpaceMap.GetDimensions(Width,Height);
uint2 Size=uint2(Width,Height);
return SpaceMap.Load(int3(min(uint2(UV*Size),Size-1),0)).rg;
"""
    else:
        inputs["WaveFootprint"] = nodes["WaveFootprint"]
        body += """
return Texture2DSampleGrad(SpaceMap,SpaceMapSampler,UV,
    -WaveFootprint.yx/Span,-WaveFootprint.wz/Span).rg;
"""
    return custom(mat, body, inputs, FLOAT2)


def add_source_variation(mat, nodes, texture, variation_extra, space_variation, vertex=False):
    sample = ("Texture2DSampleLevel(Variation,VariationSampler,UV,0)" if vertex
              else "Texture2DSampleGrad(Variation,VariationSampler,UV,UVdx,UVdy)")
    derivatives = "" if vertex else """
float GradientScale=Scale*(1.0+2.0*saturate(1.818182*BinocularFactor-.727273));
float2 UVdx=float2(-WaveFootprint.y,WaveFootprint.x)*GradientScale;
float2 UVdy=float2(-WaveFootprint.w,WaveFootprint.z)*GradientScale;
"""
    inputs = {"P": nodes["P"], "View": nodes["View"], "Variation": texture,
              "Params": packed_parameter(mat, "SourceVariation", (.367,.75,.703,2.5)),
              "Extra": variation_extra, "Space": space_variation, "BinocularFactor": nodes["BinocularFactor"],
              "SamplePosition": nodes["WaveP" if vertex else "SurfaceWaveP"]}
    if not vertex:
        inputs["WaveFootprint"] = nodes["WaveFootprint"]
    return custom(mat, f"""
float Scale=Params.w*.001/1500.0;
float2 UV=float2(-P.y,P.x)*Scale;
{derivatives}
float Var=saturate({sample}.r+Params.x);
float H=saturate(abs(View.z)/450000.0-.1);
float Ramp=smoothstep(Params.z*Extra.y,Params.z,Var);
float Scope=saturate(2.0*BinocularFactor-1.0)*saturate(length(SamplePosition.xyz)/300000.0-2.0);
return pow(max(Var,1.e-6),lerp(Params.y,1.0,saturate(Ramp+H+Scope)))*Space.x;
""", inputs, FLOAT1)


def add_source_slope_moments(mat, nodes, amplitude, variation_extra, local_water):
    inputs = {key: nodes[key] for key in ("P", "WaveP", "WaveFootprint", "WarpP", "View", "T", "Lengths", "WavePhase01", "WavePhase2", "Grad0", "Grad1", "Grad2", "M0", "M1", "M2", "WaveUV0", "WaveUV1", "WaveUV2", "SourceFidelity")}
    inputs.update(local_water)
    inputs.update({"Amplitude": amplitude, "Extra": variation_extra,
        "DetailStrength": packed_parameter(mat, "WaterDetailStrength", (.32,.10,0,0)),
        "DetailMoments": texture_object(mat, "WaterDetailMoments", ASSETS.load_asset("/Game/Naval/WaterDetail/T_WaterDetailMoments"))})
    moments = custom(mat, (ROOT / "Tools/water_slope_detail.hlsl").read_text(encoding="utf-8"), inputs, FLOAT4)
    cross = unreal.CustomOutput()
    cross.set_editor_property("output_name", "CrossMoment")
    cross.set_editor_property("output_type", FLOAT1)
    moments.set_editor_property("additional_outputs", [cross])
    return moments


def add_source_reflection(mat, nodes, slopes, normal, foam_state, foam_style, probe, zero,
                          surface_position, view_depth, opaque_depth, amplitude, absorption, local_water):
    solar_illuminance = expression(mat, unreal.MaterialExpressionSkyAtmosphereLightIlluminanceOnGround, light_index=0)
    clouds = runpy.run_path(str(ROOT / "Tools/build_source_clouds.py"))
    masks = (*clouds["SHADOW_NAMES"], clouds["DOCK_SHADOW"])
    if any(not ASSETS.does_asset_exist(f"{clouds['DESTINATION']}/{name}") for name in masks):
        clouds["main"]()
    cloud_shadow = clouds["shadow_expression"](mat, surface_position, nodes["View"], water=True)
    transmission_code = (ROOT / "Tools" / "source_water_transmission.hlsl").read_text(encoding="utf-8")
    range_code = (ROOT / "Tools" / "source_water_range.hlsl").read_text(encoding="utf-8")
    radiance = custom(mat, """
bool NativeOptics=SourceFidelity>.5;
bool NativeTransmission=SourceOpaqueTransmission>.5;
bool UseRange=SourceWaterRange>.5;
float Foam=FoamState.x;
// sea_037 reconstructs the displaced point from t16, and uses the base
// wave coordinate reconstructed from t17 only for water texture lookups.
float3 ShadedP=NativeOptics ? SurfaceP.xyz : P.xyz;
// UE already reconstructs the ray at the displaced pixel in translated space.
float3 V=NativeOptics ? Parameters.CameraVector : normalize(View.xyz-ShadedP);
float Height=abs(View.z)/1500.0;
float Distance=length(View.xyz-ShadedP)/1500.0;
// The UE tactical camera can reach 6.5 km. Keep resolved FFT facets visible
// there in Harbor mode. The Dock comparison uses the source sea_037 ramp.
float H=NativeOptics ? saturate(Height/300.0-.1)
                     : saturate(Height/700.0-.05);
float D=saturate((Distance-1.0)/299.0);
float2 ViewSquared=V.xy*V.xy;
float2 Second=Slope.zw;
float3 Nf=lerp(N,float3(0,0,1),H);
float Sigma=sqrt(max(0.0,2.5*dot(Second,ViewSquared)));
float Fm=.0204+.9796*pow(saturate(1-dot(Nf,V)),5*exp2(-3.880850*Sigma))/(1+22.7*pow(Sigma,1.5));

float3 Ray=lerp(reflect(-V,N),float3(-V.xy,V.z),H);
float Fold=saturate(-Ray.z*40.0);
Ray.z*=1-Fold;
float Fs=.0204+.9796*pow(saturate(1-dot(N,V)),5)*(1-.5*Fold);
float FresnelRange=UseRange ? smoothstep(0.0,max(ReflectionRange.y,1.e-4),Distance) : D;
float F=lerp(Fs,Fm,saturate(H+FresnelRange*Optics.z));
// The source moment Fresnel attenuates unresolved slopes. At the UE camera's
// longer offshore views, blend toward it without changing near-field facets
// or geometric displacement.
float FarReflectionWeight=smoothstep(25.0,120.0,Distance);
F=lerp(F,Fm,FarReflectionWeight*saturate(OceanFarFresnelIntegration));
// Retain the source slope-moment Fresnel. The water body's visibility is
// handled below rather than forcing reflected sky to 78 percent at range.
// sea_037 selects the PMREM footprint using linear view Z, not Euclidean range.
// UE PixelDepth is ScreenPosition.w for a perspective view (linear view depth).
float ReflectionDepth=NativeOptics ? ViewDepth/1500.0 : Distance;
float VarianceScale=saturate(smoothstep(150.0,350.0,ReflectionDepth)+Optics.y);
float2 Variance=max(0.0,Second-Slope.xy*Slope.xy)*VarianceScale*VarianceScale;
float Spread=sqrt(max(Variance.x,Variance.y));
float PMREMWeight=saturate(smoothstep(.015,.030,VarianceScale*sqrt(max(0.0,dot(Second,ViewSquared))))+saturate(Height*.1-.8));
// SampleLevel bypasses the cube sampler's derivative LOD. Fold the reflected
// direction's screen footprint into the source PMREM selection so subpixel
// normal facets cannot expose unfiltered texels at oblique water views.
float3 ReflectionDir=normalize(Ray);
float AngularFootprint=max(length(ddx(ReflectionDir)),length(ddy(ReflectionDir)));
float FootprintMip=clamp(log2(max(1.0,256.0*AngularFootprint)),0.0,6.0);
// The shipped PMREM selects its authored mip from slope variance. Its bright
// Dock lobe is concentrated in low mips; a fixed floor removed that lobe.
// The extra UE angular-footprint floor remains only for Harbor comparison.
float Mip=clamp(PMREMWeight*log2(max(1.0,256.0*Spread)),0.0,6.0);
Mip=NativeOptics ? clamp(Mip+SourceReflectionMipBias,0.0,6.0) : max(Mip,FootprintMip);
// The legacy source-probe axis fit is kept in the comparison path.
float3 ProbeDirection=normalize((NativeOptics && !NativeTransmission ? float3(Ray.x,Ray.z,Ray.y)
                                                                     : float3(-Ray.y,Ray.z,Ray.x))
                                +float3(0,1.e-6,0));
float3 Environment=0;
float CaptureCoverage=0;
float CaptureMix=0;
if (UseRange)
{
""" + range_code + """
}
else
{
float4 ProbeValue=TextureCubeSampleLevel(EnvironmentProbe,ProbeSampler,ProbeDirection,Mip);
// Three samples in the plane of reflected elevation integrate the sky over
// the unresolved slope lobe. Keep all directions above the sea horizon, so
// the wider lobe does not average in the cube's dark lower hemisphere.
if (NativeOptics && OceanAngularLobe>.001)
{
    float3 ElevationTangent=float3(0,0,1)-ReflectionDir*ReflectionDir.z;
    ElevationTangent*=rsqrt(max(1.e-6,dot(ElevationTangent,ElevationTangent)));
    float LobeWidth=clamp(2.0*Spread,.10,.18);
    float3 UpRay=normalize(ReflectionDir+ElevationTangent*LobeWidth);
    float3 DownRay=normalize(ReflectionDir-ElevationTangent*LobeWidth);
    DownRay=normalize(float3(DownRay.xy,max(0.0,DownRay.z)));
    float3 UpProbe=TextureCubeSampleLevel(EnvironmentProbe,ProbeSampler,
        normalize(NativeTransmission ? float3(-UpRay.y,UpRay.z,UpRay.x) : float3(UpRay.x,UpRay.z,UpRay.y)),Mip).rgb;
    float3 DownProbe=TextureCubeSampleLevel(EnvironmentProbe,ProbeSampler,
        normalize(NativeTransmission ? float3(-DownRay.y,DownRay.z,DownRay.x) : float3(DownRay.x,DownRay.z,DownRay.y)),Mip).rgb;
    ProbeValue.rgb=lerp(ProbeValue.rgb,
        .5*ProbeValue.rgb+.25*(UpProbe+DownProbe),
        FarReflectionWeight*saturate(OceanAngularLobe));
}
if (NativeOptics && LiveSkyCubeEnabled>.5)
{
    // Keep the authored PMREM lobe, then replace its broad static sky with
    // the current captured sky. A 32x32 face retains cloud bands that the
    // former 4x4/8x8 lookup blurred away. Bound its positive excursion against
    // the 8x8 footprint so a sharp sun pixel cannot become a silver streak.
    float3 LiveBroad=TextureCubeSampleLevel(LiveSkyCube,ProbeSampler,ReflectionDir,max(5.0,FootprintMip)).rgb/RadianceUnits;
    float3 LiveCloud=TextureCubeSampleLevel(LiveSkyCube,ProbeSampler,ReflectionDir,max(3.0,FootprintMip)).rgb/RadianceUnits;
    float3 SourceBroad=TextureCubeSampleLevel(EnvironmentProbe,ProbeSampler,ProbeDirection,6.0).rgb;
    float3 CloudSky=min(LiveCloud,LiveBroad*1.35+.22);
    ProbeValue.rgb=max(0.0,ProbeValue.rgb+lerp(LiveBroad,CloudSky,SourceSkyDetail)-SourceBroad);
}
Environment=ProbeValue.rgb;
float4 Reflected=ProbeValue;
float4 Captured=0;
// Source sea_037 intersects the reflected ray with the reflection camera's far
// plane and projects that point. The UE capture stores scene-linear HDR.
float Denom=dot(Ray,CaptureForward.xyz);
float Along=dot(CaptureFar.xyz-ShadedP,CaptureForward.xyz)/max(Denom,1.e-5);
float3 Hit=ShadedP+Ray*Along;
Hit.z=max(Hit.z,CaptureParams.z);
float3 Offset=Hit-CaptureOrigin.xyz;
float Depth=max(1.0,dot(Offset,CaptureForward.xyz));
float2 UV=float2(dot(Offset,CaptureRight.xyz)*CaptureRight.w,
                 -dot(Offset,CaptureUp.xyz)*CaptureUp.w)/Depth*.5+.5;
float2 UVdx=ddx(UV)*CaptureSize.xy, UVdy=ddy(UV)*CaptureSize.xy;
float Footprint=clamp(.5*log2(max(1.e-8,max(dot(UVdx,UVdx),dot(UVdy,UVdy)))),0,4);
float3 Pdx=ddx_coarse(ShadedP)/1500.0, Pdy=ddy_coarse(ShadedP)/1500.0;
float WorldFootprint=saturate(10*sqrt(max(dot(Pdx,Pdx),dot(Pdy,Pdy))));
float BaseLOD=1+PMREMWeight*WorldFootprint*log2(max(1.e-8,min(CaptureSize.x,CaptureSize.y)*Spread));
if (CaptureParams.x>.5 && Denom>1.e-5 && Along>0 && all(UV>=0) && all(UV<=1))
{
    Captured=Texture2DSampleLevel(Planar,PlanarSampler,UV,max(0,max(BaseLOD,Footprint)));
    CaptureCoverage=saturate(1-Captured.a);
    CaptureMix=1-saturate(BaseLOD/max(1,CaptureParams.y));
    if (NativeOptics)
    {
        // UE capture RGB is premultiplied HDR; A is inverse foreground opacity.
        // Fill uncovered pixels from the source probe before RT/probe mixing.
        float Uncovered=saturate(Captured.a);
        float4 PlanarWithProbe=float4(Captured.rgb/RadianceUnits+Uncovered*ProbeValue.rgb,
                                     (1-Uncovered)+Uncovered*ProbeValue.a);
        Reflected=lerp(ProbeValue,PlanarWithProbe,CaptureMix);
        Environment=Reflected.rgb;
    }
    else
    {
        Environment=lerp(Environment,Environment*(1-CaptureCoverage)+Captured.rgb/RadianceUnits,CaptureMix);
    }
}
}
// Use the authored reflection intensity without an additional Dock colour grade.
Environment*=Optics.x*(NativeOptics ? SkyReflectionGrade.rgb : float3(1.0,1.0,1.0));
// Native settings upload: power=2^(18*gloss-2), norm=(power+1)*intensity/(2*pi).
// Multiplying by 2*pi/(power+1) in sea_037 cancels the normalization.
float Power=exp2(18.0*GlitterGlossiness-2.0);
float SpecularRoughness=saturate(1.0-GlitterGlossiness);
float2 U0=WaveUV0;
float2 U0DX=NativeOptics ? WaveFootprint.xy/Lengths.x : ddx(U0);
float2 U0DY=NativeOptics ? WaveFootprint.zw/Lengths.x : ddy(U0);
float4 G0=Texture2DSampleGrad(Grad0,Grad0Sampler,U0,U0DX,U0DY);
float U=G0.w;
float3 L=normalize(SunVector.xyz);
float NL=dot(N,L);
float Spec=0.0;
float3 HalfVector=normalize(V+L);
if (NL>0.0)
{
    float Q=max(1.e-8,dot(Second*max(.01,SpecularRoughness)+1.0/Power,ViewSquared));
    float Mult=lerp(5+20*U,1+(20-17*D)*U,min(5*D,1.0));
    Mult*=1+6*saturate(Height*.1-.5)*(1-D);
    Mult=lerp(Mult,1,smoothstep(.5,.7,SpecularRoughness));
    float Alpha2=2.0/(max((2.0/Q-2.0)*Mult,0.0)+2.0);
    float NH=max(1.e-4,dot(N,HalfVector));
    float NH2=NH*NH;
    float TanTheta2=max(0.0,1-NH2)/NH2;
    float Beckmann=exp(-TanTheta2/Alpha2)/(3.14159265*Alpha2*NH2*NH2);
    // Harbor's wider second lobe is a visual adapter, not in sea_037.
    if (!NativeOptics)
    {
        float WideAlpha2=4.0*Alpha2;
        float Wide=exp(-TanTheta2/WideAlpha2)/(3.14159265*WideAlpha2*NH2*NH2);
        Beckmann=.76*Beckmann+.24*Wide;
    }
    float2 CosTheta=clamp(float2(NL,dot(N,V)),1.e-4,1.0);
    float2 Cos2=CosTheta*CosTheta;
    float2 SmithA=min(1.6,sqrt(Cos2/max(1.e-8,Alpha2*(1-Cos2))));
    float2 A2=SmithA*SmithA;
    float2 Smith=(3.535*SmithA+2.181*A2)/(1+2.276*SmithA+2.577*A2);
    Smith=lerp(Smith,1.0,step(1.6,SmithA));
    // The source intensity stays authored; this bounds UE direct-light units.
    float Gain=GlitterGain;
    Spec=clamp(Beckmann*Smith.x*Smith.y*GlitterIntensity*Gain
        /(4*CosTheta.x*CosTheta.y),0.0,50-30*U)*(1-H);
}
// Ocean Sunny uses the authored sun RGB throughout the scene. The legacy
// presets retain their UE atmosphere illuminance adapter.
float3 Sun=SourceDirectDaylight>.5 ? SolarColor.rgb : NativeOptics ? max(0.0,SunIlluminance.rgb/SunReferenceLux)*SolarColor.rgb
                        : saturate(SunIlluminance.rgb/SunReferenceLux)*SolarColor.r;
// sea_078 consumes resolved water shadow visibility independently of clouds.
// UE's directional-light depth cascades provide that visibility at the displaced surface.
float WaterShadow=1.0;
if (SourceWaterGeometryShadows>.5) WaterShadow=NavalWaterSunVisibility(Parameters);
float DirectVisibility=CloudVisibility*WaterShadow;
float SurfaceVisibility=lerp(1.0,DirectVisibility,ShadowReflection);
float3 DirectSun=Sun*DirectVisibility;
// Native runtime PMREM alpha is not proven equivalent to the imported static
// cube alpha. Suppress glint only where UE's planar capture has foreground;
// the latter has an independently verified inverse-opacity convention.
float UnoccludedSpec=Spec;
Spec*=saturate(1.0-CaptureCoverage*CaptureMix);
// A low-angle water view reflects little sky. Its deep-water in-scattering
// still receives diffuse daylight, even where the seabed is beyond the depth
// buffer. Use the preset turbidity hue rather than a view-independent fill.
float3 Body=0.0;
float3 Refracted=0.0;
if (NativeTransmission)
{
""" + transmission_code + """
}
else
{
    Body=Turbid.rgb*(NativeOptics ? DeepBodyGrade.rgb : float3(.90,.72,.58))
        *Turbid.a*(NativeOptics ? SourceBodyGain : BodyGain)*(.70+.30*Sun.r);
    if (NativeOptics) Body+=DeepWaterFloor.rgb;
}
// The original shader transmits and scatters an opaque scene colour below the
// sea. The current UE test scene has no equivalent pre-water colour buffer;
// this muted deep-water floor replaces that missing contribution at depth.
if (NativeOptics && !NativeTransmission)
{
    // sea_037 has separate sun/environment subsurface light on raised crests.
    // Its exact crest mask also consumes source-only G-buffer data; the UE
    // adapter below gates the recovered illumination with displaced height,
    // slope and exposed water, keeping dark troughs and white foam distinct.
    float3 LongNormal=normalize(float3(-G0.xy*Amplitude,1.0));
    float3 SmoothNormal=lerp(N,LongNormal,max(.5,SubsurfaceEnv.w));
    float SurfaceHeight=SurfaceP.z/1500.0;
    float SunHeight=2.5*saturate((SurfaceHeight-SubsurfaceSun.x)/max(.01,SubsurfaceSun.y-SubsurfaceSun.x));
    float EnvHeight=5.0*saturate((SurfaceHeight-SubsurfaceEnv.x)/max(.01,SubsurfaceEnv.y-SubsurfaceEnv.x));
    float SunFacing=pow(saturate(dot(-L,V)),max(1.0,SubsurfaceSun.w));
    float BackFacing=pow(saturate(1.0-dot(L,SmoothNormal)),.4);
    float3 RefractedDir=refract(-V,normalize(SmoothNormal),.750188);
    float3 RefractedProbeDir=normalize(float3(RefractedDir.x,RefractedDir.z,RefractedDir.y));
    float3 EnvSubsurface=TextureCubeSampleLevel(Probe,ProbeSampler,RefractedProbeDir,5.0).rgb
        *EnvHeight*SubsurfaceEnv.z*(1.0-SunFacing);
    float3 SunSubsurface=DirectSun*SunHeight*SunFacing*BackFacing*SubsurfaceSun.z;
    float CrestMask=smoothstep(-.02,.12,SurfaceHeight)
        *saturate((1.0-N.z)*3.5+.12)*(1.0-saturate(Foam));
    Body+=(SunSubsurface+EnvSubsurface)*SubsurfaceColor.rgb*CrestMask;
}
// Diagnostic views retain the scene-radiance conversion so a fixed EV
// screenshot can compare the sun adapter, BRDF, Fresnel and environment.
// Zero leaves the shipping optics path below unchanged.
if (OpticsDebug>.5)
{
    if (OpticsDebug>14.5)
    {
        float Alignment=smoothstep(.9986,1.0,HalfVector.z);
        return float4(float3(Alignment,saturate(UnoccludedSpec),CaptureCoverage*CaptureMix)*RadianceUnits*.18,1);
    }
    if (OpticsDebug>13.5) return float4(WaterShadow.xxx*RadianceUnits*.18,1);
    if (OpticsDebug>12.5) return float4((Body+Refracted)*(1-F)*RadianceUnits,1);
    if (OpticsDebug>11.5) return float4(CloudVisibility.xxx*RadianceUnits*.18,1);
    if (OpticsDebug>10.5) return float4(Body*RadianceUnits,1);
    if (OpticsDebug>9.5) return float4(Refracted*RadianceUnits,1);
    if (OpticsDebug<1.5) return float4((SourceDirectDaylight>.5 ? Sun : max(0.0,SunIlluminance.rgb/SunReferenceLux))*RadianceUnits,1);
    if (OpticsDebug<2.5) return float4(F*DirectSun*Spec*RadianceUnits,1);
    if (OpticsDebug<3.5) return float4(DirectSun*Spec*RadianceUnits,1);
    if (OpticsDebug<4.5) return float4(F*Environment*lerp(SurfaceVisibility,1,F)*RadianceUnits,1);
    if (OpticsDebug<5.5) return float4(UnoccludedSpec.xxx*RadianceUnits,1);
    if (OpticsDebug<6.5) return float4(float3(Mip/6.0,PMREMWeight,FootprintMip/6.0)*RadianceUnits*.08,1);
    if (OpticsDebug>7.5 && OpticsDebug<8.5) return float4(float3(F,F,F)*RadianceUnits*.3,1);
    if (OpticsDebug>8.5) return float4(Environment*RadianceUnits*.05,1);
    float3 FixedProbe=TextureCubeSampleLevel(EnvironmentProbe,ProbeSampler,ProbeDirection,0.0).rgb;
    return float4(F*FixedProbe*Optics.x*SkyReflectionGrade.rgb*RadianceUnits,1);
}
// sea_012 RT2 records the linear-depth gradient. sea_037 reads it
// through t19 and applies the resulting sharpness mask to reflection only.
float DepthGradient=abs(ddx_coarse(ReflectionDepth))+abs(ddy_coarse(ReflectionDepth));
float Sharpness=smoothstep(0.0,1.0,DepthGradient/(.01+.29*saturate(.02*ReflectionDepth)));
float ReflectionMask=NativeOptics && Optics.w>.01
    ? max(1.0-Optics.w,saturate(Sharpness+smoothstep(-10.0,60.0,ReflectionDepth))) : 1.0;
float EnvVisibility=lerp(SurfaceVisibility,1,F);
float3 Reflection=(Environment*EnvVisibility+DirectSun*Spec)*(F*ReflectionMask);
if (NativeOptics)
{
    // sea_037 lights foam separately from water (not a dark base-color tint).
    // Its packed SH(N) coefficients are recovered from the native light probe. The source HDR probe
    // at its broadest populated mip is the explicit UE ambient adapter here.
    float3 FoamProbeDir=normalize(float3(N.x,N.z,N.y));
    float3 FoamAmbient=LiveSkyCubeEnabled>.5
        ? TextureCubeSampleLevel(LiveSkyCube,ProbeSampler,normalize(N),6.0).rgb/RadianceUnits
        : TextureCubeSampleLevel(Probe,ProbeSampler,FoamProbeDir,6.0).rgb;
    if (SourceFoamSHEnabled>.5)
    {
        // Native 0x14028bce0 packs the 27 source harmonic floats into these
        // seven vectors. sea_037 evaluates this polynomial for foam ambient.
        float3 S=float3(-N.y,N.z,N.x);
        float4 B0=float4(1.0,S.y,S.z,S.x);
        float4 B1=float4(S.y*S.x,S.z*S.y,S.z*S.z,S.x*S.z);
        FoamAmbient=float3(dot(SourceFoamSH0,B0)+dot(SourceFoamSH3,B1),
                           dot(SourceFoamSH1,B0)+dot(SourceFoamSH4,B1),
                           dot(SourceFoamSH2,B0)+dot(SourceFoamSH5,B1))
            +SourceFoamSH6.rgb*(S.x*S.x-S.y*S.y);
    }
    float FoamSunFacing=saturate(dot(N,L));
    float FoamRetro=pow(saturate(dot(reflect(V,N),-L)),1.624505);
    // The UE on-ground illuminance already contains the directional light's
    // RGB. The scene sets that light from SourceSolarColor, so applying the
    // full source RGB again double-tints foam. Preserve the old direct-light
    // luminance while using the once-coloured illuminance chromaticity.
    float3 FoamSunIlluminance=max(0.0,SunIlluminance.rgb/SunReferenceLux);
    const float3 FoamLumaWeights=float3(.2126,.7152,.0722);
    float FoamSunLuma=dot(Sun,FoamLumaWeights);
    float FoamIlluminanceLuma=dot(FoamSunIlluminance,FoamLumaWeights);
    float3 FoamSunBalanced=FoamSunIlluminance*(FoamSunLuma/max(1.e-6,FoamIlluminanceLuma));
    float3 FoamSun=(SourceDirectDaylight>.5 ? Sun : lerp(Sun,FoamSunBalanced,saturate(SourceFoamSingleSunTint)))*DirectVisibility;
    float3 BaseFoamLight=max(FoamAmbient,.001)*.427748+FoamSun*FoamSunFacing*.136157;
    if (SourceWaterLighting>.5)
    {
        // sea_079 adds a broad PMREM term to the direct foam lighting. It
        // illuminates the layer beneath the whitecaps before depth attenuation.
        float FoamSkyWeight=.45*(1-saturate(RawFoam))*(1-pow(saturate(1-dot(N,V)),5));
        float3 FoamSky=TextureCubeSampleLevel(Probe,ProbeSampler,float3(V.y,-V.z,-V.x),5.0).rgb;
        BaseFoamLight+=FoamSky*FoamSkyWeight*CloudVisibility*(.25+.75*WaterShadow);
    }
    float UnderAlpha=0.0;
    if (FoamStyle<.5)
    {
        // sea_037:1179–1202 lights this broad energy field before the
        // whitecap masks and attenuates the foam light over its water path.
        float Thickness=FoamState.z;
        float Deep=smoothstep(UnderRamps.x,UnderRamps.y,FoamState.w);
        float Shallow=smoothstep(UnderRamps.z,UnderRamps.w,FoamState.w);
        UnderAlpha=saturate(FoamState.y*UnderParams.w*Deep*UnderParams.y
            *(.33+.67*saturate(10.0*Thickness)));
        float PathBW=min(25.0*Thickness,UnderParams.x*max(.2,1.0-UnderAlpha));
        float3 Layer=BaseFoamLight*(exp(-Absorption.rgb*(1500.0*PathBW))+Shallow*UnderParams.z);
        if (NativeTransmission) Refracted=lerp(Refracted,Layer,UnderAlpha);
        else Body+=Layer*UnderAlpha;
    }
    float3 Water=Reflection+(Body+Refracted)*(1-F);
    float3 FoamLit=BaseFoamLight+FoamSun*FoamRetro*.250622;
    float3 Color=lerp(Water,FoamLit,saturate(Foam));
    if (UseRange)
    {
        // sea_037 final fog integral with the untapered fog target. Without
        // the original aerial volume, tapering the target too darkens the transition.
        float HeightFromSea=View.z/1500.0;
        float DensityMultiplier=lerp(lerp(FogSky.z,1.0,SourceWaterFogZoom),1.0,saturate((HeightFromSea-100.0)/230.0));
        float Density=FogColor.a*DensityMultiplier*exp2((FogShape.x-HeightFromSea)*FogShape.y);
        float HeightDifference=(ShadedP.z-View.z)/1500.0;
        float X=(abs(HeightDifference)>.001 ? HeightDifference : .001)*FogShape.y;
        float MeanDensity=Density*(1.0-exp2(-X))/X;
        float FogAmount=1.0-saturate(exp2(-max(0.0,Distance-FogShape.z)*MeanDensity));
        float3 ToWater=-V;
        float3 FogProbe=TextureCubeSampleLevel(Probe,ProbeSampler,
            float3(-ToWater.y,ToWater.z,ToWater.x),4.0-2.0*FogAmount).rgb;
        float3 FogTarget=lerp(FogColor.rgb,FogProbe,FogShape.w);
        Color=lerp(Color,FogTarget,FogAmount);
    }
    // The alpha is used by the older Single Layer Water volume adapter.
    return float4(Color*RadianceUnits,F+(1-F)*UnderAlpha);
}
float3 Water=Reflection+Body*(1-F);
return float4(Water*(1-Foam)*RadianceUnits,F);
""", {"P": nodes["P"], "WaveFootprint": nodes["WaveFootprint"],
        "WaveUV0": nodes["WaveUV0"],
        "View": nodes["View"], "ViewDepth": view_depth, "OpaqueViewDepth": opaque_depth, "Slope": slopes, "N": normal,
        "SurfaceP": surface_position, "Amplitude": amplitude,
        "Lengths": nodes["Lengths"], "Grad0": nodes["Grad0"],
        "FoamState": foam_state, "RawFoam": constant(mat, 0), "FoamStyle": foam_style, "Absorption": absorption,
        "UnderRamps": packed_parameter(mat, "SourceFoamSubsurfaceRamps", (.55,1.25,.5,2.0)),
        "UnderParams": packed_parameter(mat, "SourceFoamSubsurfaceParams", (1,2.15,.55,1)),
        "Probe": texture_object(mat, "SourceReflectionProbe", probe),
        "EnvironmentProbe": texture_object(mat, "SourceEnvironmentProbe", probe),
        "LiveSkyCube": texture_object(mat, "LiveSkyCube", probe),
        "LiveSkyCubeEnabled": scalar(mat, "LiveSkyCubeEnabled", 0),
        "SunVector": vector(mat, "SourceSunVector", (-.58,-.53,.62,0)),
        "SunIlluminance": solar_illuminance,
        "SolarColor": vector(mat, "SourceSolarColor", (3,3,3,1)),
        "SourceDirectDaylight": scalar(mat, "SourceDirectDaylight", 0),
        "SourceWaterLighting": scalar(mat, "SourceWaterLighting", 0),
        "CloudVisibility": cloud_shadow,
        "SourceWaterGeometryShadows": scalar(mat, "SourceWaterGeometryShadows", 0),
        "ShadowReflection": scalar(mat, "SourceCloudReflectionInfluence", 0),
        "SourceOpaqueTransmission": scalar(mat, "SourceOpaqueTransmission", 0),
        "SourceWaterRange": scalar(mat, "SourceWaterRange", 0),
        "SourceReflectionSkyReady": scalar(mat, "SourceReflectionSkyReady", 0),
        "ReflectionRange": vector(mat, "SourceReflectionRange", (.133,118,0,0)),
        "CrossMoment": constant(mat, 0),
        "FogColor": packed_parameter(mat, "SourceRangeFogColor", (0,.04,.10,.002)),
        "FogShape": packed_parameter(mat, "SourceRangeFogShape", (6.667,.05,0,.327)),
        "FogSky": packed_parameter(mat, "SourceRangeFogSky", (0,.2,2,0)),
        "SourceWaterFogZoom": scalar(mat, "SourceWaterFogZoom", 0),
        "RefractionDistortion": scalar(mat, "SourceRefractionDistortion", .25),
        "SecondaryTurbidity": packed_parameter(mat, "SourceTurbiditySecondary", (.0946,.1644,.3425,1)),
        "TurbidityDesaturationPower": scalar(mat, "SourceTurbidityDesaturationPower", 10.68),
        "VariationParams": packed_parameter(mat, "SourceVariation", (.367,.75,.703,2.5)),
        "VariationExtra": nodes["VariationExtra"], "VariationMap": nodes["Variation"],
        "BinocularFactor": nodes["BinocularFactor"], "WaveP": nodes["WaveP"],
        "Grad1": nodes["Grad1"], "Grad2": nodes["Grad2"],
        "WaveUV1": nodes["WaveUV1"], "WaveUV2": nodes["WaveUV2"], **local_water,
        "Optics": packed_parameter(mat, "SourceWaterOptics", (.71,.25,.707,0)),
        "SkyReflectionGrade": vector(mat, "SkyReflectionGrade", (1,1,1,1)),
        "DeepWaterFloor": vector(mat, "DeepWaterFloor", (.024,.040,.048,1)),
        "SourceSkyDetail": scalar(mat, "SourceSkyDetail", .8),
        "SourceReflectionMipBias": scalar(mat, "SourceReflectionMipBias", 0),
        "OceanFarFresnelIntegration": scalar(mat, "OceanFarFresnelIntegration", 0),
        "OceanAngularLobe": scalar(mat, "OceanAngularLobe", 0),
        "Turbid": packed_parameter(mat, "SourceTurbidity", (0,.272,.6538,.7)),
        "BodyGain": scalar(mat, "WaterBodyGain", .28),
        "SourceBodyGain": scalar(mat, "SourceBodyGain", .30),
        "SubsurfaceSun": packed_parameter(mat, "SourceSubsurfaceSun", (-.254,.997,.25,6.6)),
        "SubsurfaceEnv": packed_parameter(mat, "SourceSubsurfaceEnv", (-.3,1.8,1.05,0)),
        "SubsurfaceColor": vector(mat, "SourceSubsurfaceColor", (.3007,1,.7506,1)),
        "DeepBodyGrade": vector(mat, "DeepBodyGrade", (3.5,.48,.40,1)),
        "Planar": texture_object(mat, "PlanarReflectionRT", zero),
        "CaptureOrigin": vector(mat, "PlanarCaptureOrigin", (0,0,0,0)),
        "CaptureForward": vector(mat, "PlanarCaptureForward", (1,0,0,0)),
        "CaptureRight": packed_parameter(mat, "PlanarCaptureRight", (0,1,0,1)),
        "CaptureUp": packed_parameter(mat, "PlanarCaptureUp", (0,0,1,1)),
        "CaptureFar": vector(mat, "PlanarCaptureFarPlane", (0,0,0,0)),
        "CaptureSize": vector(mat, "PlanarCaptureSize", (1024,576,0,0)),
        "CaptureParams": vector(mat, "PlanarCaptureParams", (0,1,0,0)),
        "SunReferenceLux": scalar(mat, "UESunReferenceLux", 105000),
        "OpticsDebug": scalar(mat, "SourceOpticsDebug", 0),
        "SourceFoamSHEnabled": scalar(mat, "SourceFoamSHEnabled", 0),
        "SourceFoamSH0": vector(mat, "SourceFoamSH0", (0,0,0,0)),
        "SourceFoamSH1": vector(mat, "SourceFoamSH1", (0,0,0,0)),
        "SourceFoamSH2": vector(mat, "SourceFoamSH2", (0,0,0,0)),
        "SourceFoamSH3": vector(mat, "SourceFoamSH3", (0,0,0,0)),
        "SourceFoamSH4": vector(mat, "SourceFoamSH4", (0,0,0,0)),
        "SourceFoamSH5": vector(mat, "SourceFoamSH5", (0,0,0,0)),
        "SourceFoamSH6": vector(mat, "SourceFoamSH6", (0,0,0,0)),
        "SourceFoamSingleSunTint": scalar(mat, "SourceFoamSingleSunTint", 1),
        "SourceFidelity": scalar(mat, "SourceFidelity", 0),
        "GlitterIntensity": scalar(mat, "SourceGlitterIntensity", .15),
        "GlitterGain": scalar(mat, "SolarGlitterGain", 4.8),
        "GlitterGlossiness": scalar(mat, "SourceGlitterGlossiness", .65),
        "RadianceUnits": scalar(mat, "SourceRadianceToUEScene", 2.0**13.2)}, FLOAT4)
    connect(slopes, radiance, "CrossMoment", "CrossMoment")
    connect(foam_state, radiance, "RawFoam", "RawFoam")
    radiance.set_editor_property("include_file_paths", ["/NavalOceanFFT/SourceWaterShadow.ush"])
    radiance.set_editor_property("desc", "Source PMREM and diagonal-moment Fresnel, sea_037")
    rgb = custom(mat, "return Optics.rgb;", {"Optics": radiance}, FLOAT3)
    property_link(rgb, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    return radiance


def add_source_wake_foam(mat, position, textures):
    return custom(mat, """
int Count=clamp((int)StampCount,0,192);
float2 Pdx=ddx(P.xy), Pdy=ddy(P.xy);
if (Count==0 || any(P.xy<Bounds.xy) || any(P.xy>Bounds.zw))
    return 0.0;
float LogRetention=0.0;
[loop] for (int Index=0; Index<Count; ++Index)
{
    float4 Rect=Packets.Load(int3(0,Index,0));
    float2 Delta=P.xy-Rect.xy;
    float2 Extents=Packets.Load(int3(4,Index,0)).xy;
    if (any(abs(Delta)>Extents))
        continue;
    float4 RotFrame=Packets.Load(int3(1,Index,0));
    float2 X=RotFrame.xy;
    float2 Y=float2(-X.y,X.x);
    float2 Scale=float2(.5,-.5)/max(1.0,Rect.zw);
    float2 UV=float2(dot(Delta,X),dot(Delta,Y))*Scale+.5;
    if (any(UV<0) || any(UV>1))
        continue;
    float4 UVInfo=Packets.Load(int3(3,Index,0));
    float2 UVSign=1-2*UVInfo.zw;
    UV=UVSign*(UV-.5)+.5;
    float2 DerivX=float2(dot(Pdx,X),dot(Pdx,Y))*Scale*UVSign;
    float2 DerivY=float2(dot(Pdy,X),dot(Pdy,Y))*Scale*UVSign;
    float2 Frame=float2(fmod(RotFrame.z,8),floor(RotFrame.z/8));
    float2 UVTile=(UV+Frame)*.125;
    float3 AtlasValue;
    if (RotFrame.w<.5)
        AtlasValue=Texture2DSampleGrad(NoiseAtlas,FoamAtlasSampler,UVTile,DerivX*.125,DerivY*.125).rgb;
    else if (RotFrame.w<1.5)
        AtlasValue=Texture2DSampleGrad(FoamAtlas,FoamAtlasSampler,UVTile,DerivX*.125,DerivY*.125).rgb;
    else
        AtlasValue=Texture2DSampleGrad(DopAtlas,FoamAtlasSampler,UVTile,DerivX*.125,DerivY*.125).rgb;
    float4 Tint=Packets.Load(int3(2,Index,0));
    float Noise=Texture2DSampleGrad(Cells,FoamAtlasSampler,UV*UVInfo.xy,DerivX*UVInfo.xy,DerivY*UVInfo.xy).r;
    // particles_066: source G is foam; at neutral gamma the foam branch
    // preserves G. Tint blue and alpha scale it, green controls noise removal.
    float Coverage=saturate((AtlasValue.g-Noise*(1-Tint.g))*Tint.b*Tint.a);
    if (Coverage>=.0001)
        LogRetention+=log(max(1.e-7,1-Coverage));
}
return 1-exp(LogRetention);
""", {"P": position,
        "StampCount": scalar(mat, "SourceWakeCount", 0),
        "Bounds": packed_parameter(mat, "SourceWakeBounds", (0,0,0,0)),
        "Packets": texture_object(mat, "SourceWakePackets", textures["T_FFTZero"]),
        "NoiseAtlas": texture_object(mat, "WakeNoiseAtlas", textures["Foam_noise_8x8_foam"]),
        "FoamAtlas": texture_object(mat, "WakeFoamAtlas", textures["Foam_8x8_foam"]),
        "DopAtlas": texture_object(mat, "WakeDopAtlas", textures["Foam_dop_8x8_foam"]),
        "Cells": texture_object(mat, "WakeParticleGlow", textures["foamTile"])}, FLOAT1)


def build_ocean(textures, probe):
    mat = material("M_OceanFFT")
    mat.set_editor_property("shading_model", unreal.MaterialShadingModel.MSM_SINGLE_LAYER_WATER)
    mat.set_editor_property("tangent_space_normal", False)
    mat.set_editor_property("two_sided", False)
    mat.set_editor_property("max_world_position_offset_displacement", 2500.0)
    nodes = common_nodes(mat, textures)
    for index in range(3):
        nodes[f"M{index}"] = texture_object(mat, f"Moment{index}", textures["T_FFTZero"])
    local_water = {"LocalDomainRelative": packed_parameter(mat, "LocalWaterDomainRelative", (0,0,97500,1500)),
                   "LocalField": texture_object(mat, "LocalWaterField", textures["T_FFTZero"])}
    space_texture = texture_object(mat, "SourceSpaceVariation", textures["space_variation_map"])
    add_displacement(mat, nodes, local_water, add_space_variation(mat, nodes, space_texture, vertex=True))
    gradients = add_gradients(mat, nodes)
    foam_tile = texture_object(mat, "FoamDetail", textures["FoamMapHighFreq"])
    variation = nodes["Variation"]
    variation_extra = nodes["VariationExtra"]
    space_variation = add_space_variation(mat, nodes, space_texture)
    amplitude = add_source_variation(mat, nodes, variation, variation_extra, space_variation)
    slopes = add_source_slope_moments(mat, nodes, amplitude, variation_extra, local_water)
    surface_position = expression(mat, unreal.MaterialExpressionWorldPosition)
    view_depth = expression(mat, unreal.MaterialExpressionPixelDepth)
    opaque_depth = expression(mat, unreal.MaterialExpressionSceneDepthWithoutWater)
    wake_position = custom(mat, "return SourceFidelity>.5 ? P : SurfaceP;",
                           {"SourceFidelity": nodes["SourceFidelity"], "P": nodes["P"],
                            "SurfaceP": surface_position}, FLOAT3)
    surface_wake = add_source_wake_foam(mat, wake_position, textures)
    # sea_008 adds height in the vertex pass, sea_049 adds local gradients
    # to both lighting slopes. The state texture packs H,V,gradient X,Y.
    foam_inputs = {key: nodes[key] for key in ("P", "WaveP", "WaveFootprint", "WarpP", "View", "Lengths", "WavePhase01", "WavePhase2", "Grad0", "Grad1", "Grad2", "M0", "M1", "M2", "WaveUV0", "WaveUV1", "WaveUV2", "SourceFidelity", "VariationExtra")}
    foam_inputs.update({
        "Amplitude": amplitude,
        "SpaceVariation": space_variation,
        "BinocularFactor": nodes["BinocularFactor"],
        "Mask": variation,
        "ShoreFadeFactor": scalar(mat, "SourceShoreFadeFactor", json.loads(
            (ROOT / "Config" / "WaterPresets.json").read_text(encoding="utf-8"))
            ["01_solomon_islands"]["weather"]["Cloudy"]["values"]["Sea/Foam/shoreFadeFactor"]),
        "MeanSlope": slopes,
        "SurfacePosition": surface_position,
        "ViewDepth": view_depth,
        "SceneDepth": opaque_depth,
        "Profile": packed_parameter(mat, "SourceFoamSurface", (1,1,.5,.59)),
        "FoamHats": scalar(mat, "SourceFoamHats", .75),
        "Detail": packed_parameter(mat, "FoamDensityDetail", (5500.,1.,.10,0)),
        "Style": scalar(mat, "FoamStyle", 1.0),
        "Ramp": packed_parameter(mat, "FoamDensityRamp", (.28,.48,1,0)),
        "LowMap": texture_object(mat, "FoamLow", textures["FoamMapLowFreq"]),
        "HighMap": texture_object(mat, "FoamHigh", textures["FoamMapHighFreq"]),
        "Film": texture_object(mat, "FoamFilm", ASSETS.load_asset("/Game/Naval/FoamDensity/T_FoamFilm")),
        "FilmNormal": texture_object(mat, "FoamFilmNormal", ASSETS.load_asset("/Game/Naval/FoamDensity/T_FoamFilmNormal")),
        "Wake": surface_wake})
    foam_state = custom(mat, (ROOT / "Tools" / "foam_density.hlsl").read_text(encoding="utf-8"), foam_inputs, FLOAT4)
    raw_foam = unreal.CustomOutput()
    raw_foam.set_editor_property("output_name", "RawFoam")
    raw_foam.set_editor_property("output_type", FLOAT1)
    foam_state.set_editor_property("additional_outputs", [raw_foam])
    foam = custom(mat, "return State.x;", {"State": foam_state}, FLOAT1)
    debug = scalar(mat, "FoamDebug", 0.0)
    normal = custom(mat, """
float2 UV=(WaveP.xy-LocalDomainRelative.xy)/LocalDomainRelative.z+.5;
float2 Local=0;
if (SourceFidelity<.5 && all(UV>=0) && all(UV<=1))
    Local=Texture2DSampleLevel(LocalField, LocalFieldSampler, UV, 0).ba;
float2 MicroSlope=Style<.5 ? 0.0 : Foam.yz;
return normalize(float3(-G.xy+Local+MicroSlope,1));
""", {"G": slopes, "Foam": foam_state, "WaveP": nodes["WaveP"],
       "SourceFidelity": nodes["SourceFidelity"], "Style": foam_inputs["Style"], **local_water}, FLOAT3)
    property_link(normal, unreal.MaterialProperty.MP_NORMAL)
    tint = vector(mat, "WaterSurfaceTint", (.005, .027, .039, 1))
    foam_tint = vector(mat, "FoamTint", (.30, .39, .42, 1))
    color = custom(mat, "return Debug>.5 || SourceFidelity>.5 ? 0.0 : lerp(Tint.rgb,FoamTint.rgb,F);",
                   {"Tint": tint, "FoamTint": foam_tint, "F": foam, "Debug": debug,
                    "SourceFidelity": scalar(mat, "SourceFidelity", 0)}, FLOAT3)
    property_link(color, unreal.MaterialProperty.MP_BASE_COLOR)
    roughness = custom(mat, """
float Distant = smoothstep(80000.0,400000.0,length(P.xyz-View.xyz));
return lerp(clamp(Roughness+Distant*.015+min(.035,length(fwidth(N))*.13),.11,.32),.78,saturate(F*1.6));
""", {"Roughness": scalar(mat, "WaterRoughness", .14), "F": foam, "N": normal,
        "P": nodes["P"], "View": nodes["View"]}, FLOAT1)
    property_link(roughness, unreal.MaterialProperty.MP_ROUGHNESS)
    property_link(constant(mat, 0), unreal.MaterialProperty.MP_METALLIC)
    # The source Fresnel/Beckmann output owns the specular response.
    property_link(constant(mat, 0), unreal.MaterialProperty.MP_SPECULAR)
    # Native 0x14026d8c0 computes -ln(.01) * transparency / RGB distance.
    # UE takes the exponential coefficient per centimetre of its view path.
    absorption_per_cm = tuple(4.60517025 * 2.5 / distance / 1500.0
                              for distance in (1.575, 3.375, 3.850))
    absorption = vector(mat, "WaterAbsorptionPerCm", (*absorption_per_cm, 0))
    reflectance = add_source_reflection(mat, nodes, slopes, normal, foam_state, foam_inputs["Style"],
                                        probe, textures["T_FFTZero"], surface_position, view_depth, opaque_depth,
                                        amplitude, absorption, local_water)
    opacity = custom(mat, """
// sea_037 transmits and scatters a shadowed scene colour behind the water.
// UE SingleLayerWater already owns that scene capture. Limit its separate
// volume contribution to the near-ship view, where depth and hull shadow
// provide useful structure; SourceNearTransmission is a labelled UE adapter.
if (Debug>.5 || SourceOpaqueTransmission>.5) return 1.0;
if (SourceFidelity>.5)
{
    float CameraNear=1.0-smoothstep(6000.0,55000.0,length(P.xyz-View.xyz));
    float ShipNear=1.0-smoothstep(12000.0,70000.0,length(P.xy-Ship.xy));
    return 1.0-saturate(SourceNearTransmission*CameraNear*ShipNear)
        *(1.0-saturate(Optics.a));
}
return lerp(Optics.a,.93,F);
""", {"F": foam, "Optics": reflectance, "Debug": debug,
       "SourceFidelity": scalar(mat, "SourceFidelity", 0),
       "SourceOpaqueTransmission": scalar(mat, "SourceOpaqueTransmission", 0),
       "SourceNearTransmission": scalar(mat, "SourceNearTransmission", .08),
       "P": nodes["P"], "View": nodes["View"], "Ship": nodes["Ship"]}, FLOAT1)
    property_link(opacity, unreal.MaterialProperty.MP_OPACITY)
    diagnostic = custom(mat, """
if (Debug<.5)
{
    // At map-scale zoom the FFT mean slope has been filtered to zero. The
    // source foam-history field retains broader wave groups at that footprint.
    float Far=smoothstep(100000.0,350000.0,length(View.xyz-P.xyz));
    // The three-band history median is about .22 in Harbor. Preserve its
    // measured spread rather than saturating it to one at tactical distance.
    float Group=clamp((State.w-.22)/.08,-1.0,1.0);
    return Optics.rgb+Far*Group*float3(120.0,170.0,210.0)*FarGroupGain;
}
if (Debug<1.5) return saturate(State.www)*9409.0;
if (Debug<2.5) return .17*smoothstep(Ramp.x,Ramp.y,State.www*Ramp.z)*9409.0;
if (Debug<3.5) return State.xxx*9409.0;
if (Debug<4.5) return float3(abs(Gradient.xy)*12.0,0);
if (Debug>5.5 && Style<.5) return State.yyy*9409.0;
return float3(smoothstep(100000.0,350000.0,length(View.xyz-P.xyz)),
              saturate(State.w*9409.0),0);
""", {"Optics": reflectance, "State": foam_state, "Debug": debug,
        "P": nodes["P"], "View": nodes["View"],
        "FarGroupGain": scalar(mat, "FarGroupGain", .5),
        "Profile": foam_inputs["Profile"], "Ramp": foam_inputs["Ramp"], "Style": foam_inputs["Style"],
        "Gradient": slopes}, FLOAT3)
    property_link(diagnostic, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    water = expression(mat, unreal.MaterialExpressionSingleLayerWaterMaterialOutput)
    # UE's Single Layer Water is an optical adapter. In the Dock source mode,
    # preserve the recovered K as total extinction while splitting it between
    # absorption and scattering. Otherwise adding scattering on top of K
    # darkens the transmitted water beyond the native Beer coefficient.
    albedo = custom(mat, """
float BWHeight=P.z/1500.0;
float DepthTint=clamp(abs(BWHeight-.5),.3,1.0);
return min(.95,Turbid.rgb*Turbid.a*DepthTint);
""", {"P": surface_position,
        "Turbid": packed_parameter(mat, "SourceTurbidity", (0,.272,.6538,.7))}, FLOAT3)
    source_fidelity = scalar(mat, "SourceFidelity", 0)
    scattering = custom(mat, """
return SourceFidelity>.5 ? K.rgb*Albedo : K.rgb*Albedo/(1.0-Albedo);
""", {"K": absorption, "Albedo": albedo, "SourceFidelity": source_fidelity}, FLOAT3)
    effective_absorption = custom(mat, """
return SourceFidelity>.5 ? K.rgb*(1.0-Albedo) : K.rgb;
""", {"K": absorption, "Albedo": albedo, "SourceFidelity": source_fidelity}, FLOAT3)
    connect(scattering, water, "ScatteringCoefficients")
    connect(effective_absorption, water, "AbsorptionCoefficients")
    connect(scalar(mat, "WaterPhaseG", .32), water, "PhaseG")
    connect(constant(mat, 1), water, "ColorScaleBehindWater")
    save_material(mat)


def build_wake(textures, bow=False):
    mat = material("M_BowFoam" if bow else "M_WakeRibbon", translucent=True)
    mat.set_editor_property("tangent_space_normal", False)
    mat.set_editor_property("translucency_lighting_mode", unreal.TranslucencyLightingMode.TLM_SURFACE)
    mat.set_editor_property("enable_responsive_aa", True)
    mat.set_editor_property("max_world_position_offset_displacement", 2500.0)
    nodes = common_nodes(mat, textures)
    add_displacement(mat, nodes)
    gradients = add_gradients(mat, nodes)
    vertex_source = expression(mat, unreal.MaterialExpressionVertexColor)
    vertex = expression(mat, unreal.MaterialExpressionAppendVector)
    connect(vertex_source, vertex, "A")
    connect(vertex_source, vertex, "B", "A")
    uv = expression(mat, unreal.MaterialExpressionTextureCoordinate)
    tile = texture_object(mat, "WakeFoamTile", textures["foamTile"])
    atlas = texture_object(mat, "WakeFoamAtlas", textures["Foam_8x8_foam"])
    detail = texture_object(mat, "WakeFoamDetail", textures["FoamMapHighFreq"])
    variation = texture_object(mat, "WakeVariation", textures["waves_variation"])
    # Two overlapping world-continuous samples break the 30 m mesh UV repeat.
    # The atlas is interpolated in time and separated from the ribbon topology;
    # it is not pasted once per quad, avoiding the former checkerboard wake.
    foam = custom(mat, """
float2 BaseUV = float2(UV.x*2.7,UV.y*.83);
float2 WarpUV = P.xy/9300.0+float2(.136,.471);
float Warp = Texture2DSampleGrad(Tile, TileSampler,WarpUV,ddx(WarpUV),ddy(WarpUV)).r-.5;
BaseUV += float2(Warp*.28,T*.013);
float A = Texture2DSampleGrad(Tile,TileSampler,BaseUV,ddx(BaseUV),ddy(BaseUV)).r;
float2 UV2 = float2(UV.x*4.13+UV.y*.137,UV.y*.571-UV.x*.29)+float2(.37,-T*.009);
float B = Texture2DSampleGrad(Tile,TileSampler,UV2,ddx(UV2),ddy(UV2)).r;
// foamTile.r is mostly full-value cell interiors, not sparse foam coverage.
// Use its sparse membranes together with the separate source fine-foam data.
float2 DetailUV = P.xy/900.0 + float2(T*.003,-T*.002);
float2 Fine = Texture2DSampleGrad(Detail,DetailSampler,DetailUV,ddx(DetailUV),ddy(DetailUV)).rg;
float2 MacroUV = P.xy/17000.0 + float2(.38,-.19);
float Macro = Texture2DSampleGrad(Variation,VariationSampler,MacroUV,ddx(MacroUV),ddy(MacroUV)).r;
float Cells = 1.0-saturate(A*.65+B*.35);
float Micro = saturate(Cells*.40+saturate(Fine.r*2.8)*.35+Fine.g*.25);
float Coverage = smoothstep(.12,.62,Macro);
float Density = smoothstep(.14,.59,Micro)*lerp(.28,1.0,Coverage);
float Frame = frac(T*.11 + UV.y*.017)*62.0;
float Index = floor(Frame);
float2 Cell = float2(fmod(Index,8.0),floor(Index/8.0));
float2 Next = float2(fmod(Index+1.0,8.0),floor((Index+1.0)/8.0));
// Atlas overlay is restricted to the moving bow; the stern ribbon is tiled
// irregular foam without discontinuities at 8x8 cell boundaries.
float2 LocalUV = float2(saturate(UV.x),saturate(UV.y/max(BowLengthUV,.01)));
LocalUV = LocalUV*.94+.03;
float2 AtlasDX = ddx(LocalUV)/8.0, AtlasDY = ddy(LocalUV)/8.0;
float C0 = Texture2DSampleGrad(Atlas,AtlasSampler,(LocalUV+Cell)/8.0,AtlasDX,AtlasDY).g;
float C1 = Texture2DSampleGrad(Atlas,AtlasSampler,(LocalUV+Next)/8.0,AtlasDX,AtlasDY).g;
float Animated = lerp(C0,C1,frac(Frame));
Density = lerp(Density,saturate(Density*.65+Animated*.65),Bow);
// Warped, continuous edges prevent a constant-width white rail. Nothing wraps
// or clips at a mesh UV cell boundary; only the source texture sampler wraps.
float Across = UV.x*2-1+(Macro-.36)*.32;
float Edge = 1-smoothstep(.43,.99,abs(Across));
// Longitudinal bow edge is already represented by the mesh's lifetime channel.
float Life = pow(saturate(C.a),1.45);
float Strength = C.r*Life*lerp(.48,.95,saturate(C.g));
// Left/right Kelvin crests are predominantly waves, with intermittent foam.
// The central propeller wake retains the strongest foam coverage.
float Side = step(.25,abs(C.b-.5))*(1-Bow);
float SideCoverage = smoothstep(.18,.66,Macro);
float SideScale = lerp(1.0,.25*SideCoverage,Side);
return saturate(Density*Edge*Strength*OpacityScale*SideScale);
""", {"P": nodes["P"], "T": nodes["T"], "UV": uv, "C": vertex,
        "Tile": tile, "Atlas": atlas, "Detail": detail, "Variation": variation,
        "Bow": constant(mat, 1 if bow else 0),
        "BowLengthUV": scalar(mat, "BowLengthUV", 2.01),
        "OpacityScale": scalar(mat, "WakeOpacity", .68 if bow else .48)}, FLOAT1)
    normal = custom(mat, "return normalize(float3(-G.xy,1));", {"G": gradients}, FLOAT3)
    property_link(normal, unreal.MaterialProperty.MP_NORMAL)
    property_link(vector(mat, "FoamTint", (.37, .46, .47, 1)), unreal.MaterialProperty.MP_BASE_COLOR)
    property_link(foam, unreal.MaterialProperty.MP_OPACITY)
    property_link(constant(mat, .62), unreal.MaterialProperty.MP_ROUGHNESS)
    property_link(constant(mat, .15), unreal.MaterialProperty.MP_SPECULAR)
    save_material(mat)


def main():
    ocean_only = "--ocean-only" in sys.argv[1:]
    missing = any(not ASSETS.does_asset_exist(DESTINATION+"/"+name) for name in TEXTURE_NAMES)
    textures = import_textures() if missing or not ocean_only else load_textures()
    import_source_masks(textures)
    build_ocean(textures, load_source_probe())
    if not ocean_only:
        build_wake(textures)
        build_wake(textures, bow=True)
    unreal.log("WARSHIPS_FFT_MATERIALS_COMPLETE")


if __name__ == "__main__":
    main()
