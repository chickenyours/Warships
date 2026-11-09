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
FLOAT3 = unreal.CustomMaterialOutputType.CMOT_FLOAT3
FLOAT4 = unreal.CustomMaterialOutputType.CMOT_FLOAT4
TEXTURE_NAMES = ("T_FFTZero", "foamTile", "Foam_8x8_foam", "Foam_noise_8x8_foam",
                 "Foam_dop_8x8_foam", "FoamMapLowFreq", "FoamMapHighFreq", "waves_variation")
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
    for texture in result.values():
        # These are data masks, not RGB artwork. A color-space conversion would
        # change wave/foam amplitudes and corrupt the atlas' packed channels.
        texture.set_editor_property("srgb", False)
        texture.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
        texture.set_editor_property("address_x", unreal.TextureAddress.TA_WRAP)
        texture.set_editor_property("address_y", unreal.TextureAddress.TA_WRAP)
        texture.set_editor_property("filter", unreal.TextureFilter.TF_TRILINEAR)
        texture.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_SIMPLE_AVERAGE)
        ASSETS.save_loaded_asset(texture)
    return result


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
    result = {"P": position,
              "WaveP": wave_position,
              "View": expression(mat, unreal.MaterialExpressionCameraPositionWS),
              "Lengths": vector(mat, "PatchLengths", (30000, 6000, 700, 0)),
              "WavePhase01": packed_parameter(mat, "WavePhase01", (0, 0, 0, 0)),
              "WavePhase2": packed_parameter(mat, "WavePhase2", (0, 0, 0, 0)),
              "T": scalar(mat, "WaveTime", 0.0),
              "Ship": vector(mat, "ShipPosition", (0, 0, 0, 0)),
              "Forward": vector(mat, "ShipForward", (1, 0, 0, 0)),
              "Speed": scalar(mat, "ShipSpeedKnots", 0.0)}
    for prefix in ("Disp", "Grad"):
        for index in range(3):
            result[prefix + str(index)] = texture_object(mat, prefix + str(index), textures["T_FFTZero"])
    return result


def add_displacement(mat, nodes, local_water=None):
    inputs = {key: nodes[key] for key in ("WaveP", "Lengths", "WavePhase01", "WavePhase2", "Disp0", "Disp1", "Disp2")}
    code = """
float3 L = max(Lengths.xyz, float3(1,1,1));
// Runtime cell i represents x=i*L/256. Texture filtering samples its centre
// at (i+.5)/256; omitting this offset shifts the sea relative to CPU queries.
float2 TexelCenter = float2(.5/256.0,.5/256.0);
float3 D = Texture2DSampleLevel(Disp0, Disp0Sampler, WaveP.xy/L.x+WavePhase01.xy+TexelCenter, 0).xyz;
D += Texture2DSampleLevel(Disp1, Disp1Sampler, WaveP.xy/L.y+WavePhase01.zw+TexelCenter, 0).xyz;
D += Texture2DSampleLevel(Disp2, Disp2Sampler, WaveP.xy/L.z+WavePhase2.xy+TexelCenter, 0).xyz;
return D*100.0;
"""
    if local_water is not None:
        inputs.update(local_water)
        code = code.replace("return D*100.0;", """
float2 LocalUV = (WaveP.xy-LocalDomainRelative.xy)/LocalDomainRelative.z+.5;
float H = all(LocalUV>=0.0) && all(LocalUV<=1.0)
    ? Texture2DSampleLevel(LocalField, LocalFieldSampler, LocalUV, 0).r : 0.0;
return D*100.0+float3(0,0,min(H,.3)*LocalDomainRelative.w);
""")
    offset = custom(mat, code, inputs, FLOAT3)
    offset.set_editor_property("desc", "Runtime 3-cascade inverse FFT displacement, metres to centimetres")
    property_link(offset, unreal.MaterialProperty.MP_WORLD_POSITION_OFFSET)


def add_gradients(mat, nodes):
    inputs = {key: nodes[key] for key in ("P", "WaveP", "View", "Lengths", "WavePhase01", "WavePhase2", "Grad0", "Grad1", "Grad2")}
    result = custom(mat, """
float3 L = max(Lengths.xyz, float3(1,1,1));
float2 DX = ddx(WaveP.xy), DY = ddy(WaveP.xy);
float2 TexelCenter = float2(.5/256.0,.5/256.0);
float4 G0 = Texture2DSampleGrad(Grad0, Grad0Sampler, WaveP.xy/L.x+WavePhase01.xy+TexelCenter, DX/L.x, DY/L.x);
float4 G1 = Texture2DSampleGrad(Grad1, Grad1Sampler, WaveP.xy/L.y+WavePhase01.zw+TexelCenter, DX/L.y, DY/L.y);
float4 G2 = Texture2DSampleGrad(Grad2, Grad2Sampler, WaveP.xy/L.z+WavePhase2.xy+TexelCenter, DX/L.z, DY/L.z);
// Preserve the slope of resolved short waves. SampleGrad already integrates
// high frequencies over each pixel before the distance fade takes effect.
float Distant = smoothstep(120000.0,600000.0,length(P.xyz-View.xyz));
float2 Weights = lerp(float2(1.0,1.0),float2(.96,.82),Distant);
return float4(G0.xy+G1.xy*Weights.x+G2.xy*Weights.y,
              G0.z+G1.z+G2.z,min(G0.w,min(G1.w,G2.w)));
""", inputs, FLOAT4)
    result.set_editor_property("desc", "Explicit pixel derivatives select FFT mips and prevent distant shimmer")
    return result


def add_source_variation(mat, nodes, texture, variation_extra):
    return custom(mat, """
float2 UV=float2(-P.y,P.x)*(Params.w*.001/1500.0);
float Var=saturate(Texture2DSampleGrad(Variation,VariationSampler,UV,ddx(UV),ddy(UV)).r+Params.x);
float H=saturate(abs(View.z)/450000.0-.1);
float Ramp=smoothstep(Params.z*Extra.y,Params.z,Var);
return pow(max(Var,1.e-6),lerp(Params.y,1.0,saturate(Ramp+H)));
""", {"P": nodes["P"], "View": nodes["View"], "Variation": texture,
        "Params": packed_parameter(mat, "SourceVariation", (.367,.75,.703,2.5)),
        "Extra": variation_extra}, FLOAT1)


def add_source_slope_moments(mat, nodes, amplitude, variation_extra):
    inputs = {key: nodes[key] for key in ("P", "WaveP", "View", "T", "Lengths", "WavePhase01", "WavePhase2", "Grad0", "Grad1", "Grad2", "M0", "M1", "M2")}
    inputs.update({"Amplitude": amplitude, "Extra": variation_extra,
        "DetailStrength": packed_parameter(mat, "WaterDetailStrength", (.32,.10,0,0)),
        "DetailMoments": texture_object(mat, "WaterDetailMoments", ASSETS.load_asset("/Game/Naval/WaterDetail/T_WaterDetailMoments"))})
    return custom(mat, (ROOT / "Tools/water_slope_detail.hlsl").read_text(encoding="utf-8"), inputs, FLOAT4)


def add_source_reflection(mat, nodes, slopes, normal, foam, probe, zero):
    solar_illuminance = expression(mat, unreal.MaterialExpressionSkyAtmosphereLightIlluminanceOnGround, light_index=0)
    view_depth = expression(mat, unreal.MaterialExpressionPixelDepth)
    radiance = custom(mat, """
float3 V=normalize(View.xyz-P.xyz);
float Height=abs(View.z)/1500.0;
float Distance=length(View.xyz-P.xyz)/1500.0;
bool NativeOptics=SourceFidelity>.5;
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
float F=lerp(Fs,Fm,saturate(H+D*Optics.z));
// sea_037 selects the PMREM footprint using linear view Z, not Euclidean range.
// UE PixelDepth is ScreenPosition.w for a perspective view (linear view depth).
float ReflectionDepth=NativeOptics ? ViewDepth/1500.0 : Distance;
float VarianceScale=saturate(smoothstep(150.0,350.0,ReflectionDepth)+Optics.y);
float2 Variance=max(0.0,Second-Slope.xy*Slope.xy)*VarianceScale*VarianceScale;
float Spread=sqrt(max(Variance.x,Variance.y));
float PMREMWeight=saturate(smoothstep(.015,.030,VarianceScale*sqrt(max(0.0,dot(Second,ViewSquared))))+saturate(Height*.1-.8));
float Mip=clamp(PMREMWeight*log2(max(1.0,256.0*Spread)),0.0,6.0);
// Source world is Y-up with horizontal XZ. The unrotated source probe's HDR
// hotspot agrees with Dock's sun yaw only when UE XY maps to source XZ.
// Harbor retains its established visual orientation.
float3 ProbeDirection=normalize((NativeOptics ? float3(Ray.x,Ray.z,Ray.y)
                                              : float3(-Ray.y,Ray.z,Ray.x))
                                +float3(0,1.e-6,0));
float4 ProbeValue=TextureCubeSampleLevel(Probe,ProbeSampler,ProbeDirection,Mip);
if (NativeOptics && LiveSkyCubeEnabled>.5)
{
    // UE cube auto-mips are box filtered, whereas the shipped source PMREM
    // strongly suppresses the sun lobe at higher mip levels. Preserve the
    // source PMREM at its recovered LOD; update only broad sky colour and
    // radiance using the 4x4 mip from the current sky dome. Both low-frequency
    // samples represent the same reflected world direction.
    float3 LiveLow=TextureCubeSampleLevel(LiveSkyCube,ProbeSampler,normalize(Ray),6.0).rgb/RadianceUnits;
    float3 SourceLow=TextureCubeSampleLevel(Probe,ProbeSampler,ProbeDirection,6.0).rgb;
    ProbeValue.rgb=max(0.0,ProbeValue.rgb+LiveLow-SourceLow);
}
float3 Environment=ProbeValue.rgb;
float4 Reflected=ProbeValue;
float4 Captured=0;
float CaptureCoverage=0;
float CaptureMix=0;
// Source sea_037 intersects the reflected ray with the reflection camera's far
// plane and projects that point. The UE capture stores scene-linear HDR.
float Denom=dot(Ray,CaptureForward.xyz);
float Along=dot(CaptureFar.xyz-P.xyz,CaptureForward.xyz)/max(Denom,1.e-5);
float3 Hit=P.xyz+Ray*Along;
Hit.z=max(Hit.z,CaptureParams.z);
float3 Offset=Hit-CaptureOrigin.xyz;
float Depth=max(1.0,dot(Offset,CaptureForward.xyz));
float2 UV=float2(dot(Offset,CaptureRight.xyz)*CaptureRight.w,
                 -dot(Offset,CaptureUp.xyz)*CaptureUp.w)/Depth*.5+.5;
float2 UVdx=ddx(UV)*CaptureSize.xy, UVdy=ddy(UV)*CaptureSize.xy;
float Footprint=clamp(.5*log2(max(1.e-8,max(dot(UVdx,UVdx),dot(UVdy,UVdy)))),0,4);
float3 Pdx=ddx(P.xyz)/1500.0, Pdy=ddy(P.xyz)/1500.0;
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
Environment*=Optics.x;
// Native settings upload: power=2^(18*gloss-2), norm=(power+1)*intensity/(2*pi).
// Multiplying by 2*pi/(power+1) in sea_037 cancels the normalization.
float Power=exp2(18.0*GlitterGlossiness-2.0);
float SpecularRoughness=saturate(1.0-GlitterGlossiness);
float2 U0=WaveP.xy/Lengths.x+WavePhase01.xy+.5/256.0;
float U=Texture2DSampleGrad(Grad0,Grad0Sampler,U0,ddx(U0),ddy(U0)).w;
float3 L=normalize(SunVector.xyz);
float NL=dot(N,L);
float Spec=0.0;
if (NL>0.0)
{
    float Q=max(1.e-8,dot(Second*max(.01,SpecularRoughness)+1.0/Power,ViewSquared));
    float Mult=lerp(5+20*U,1+(20-17*D)*U,min(5*D,1.0));
    Mult*=1+6*saturate(Height*.1-.5)*(1-D);
    Mult=lerp(Mult,1,smoothstep(.5,.7,SpecularRoughness));
    float Alpha2=2.0/(max((2.0/Q-2.0)*Mult,0.0)+2.0);
    float NH=max(1.e-4,dot(N,normalize(V+L)));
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
    float Gain=NativeOptics ? 1.0 : GlitterGain;
    Spec=clamp(Beckmann*Smith.x*Smith.y*GlitterIntensity*Gain
        /(4*CosTheta.x*CosTheta.y),0.0,50-30*U)*(1-H);
}
// The original direct-light path keeps RGB transmittance and RGB sun colour.
// UE's ground illuminance is an adapter for the unavailable source buffer.
float3 Sun=NativeOptics ? max(0.0,SunIlluminance.rgb/SunReferenceLux)*SolarColor.rgb
                        : saturate(SunIlluminance.rgb/SunReferenceLux)*SolarColor.r;
// Native runtime PMREM alpha is not proven equivalent to the imported static
// cube alpha. Suppress glint only where UE's planar capture has foreground;
// the latter has an independently verified inverse-opacity convention.
Spec*=saturate(1.0-CaptureCoverage*CaptureMix);
// A low-angle water view reflects little sky. Its deep-water in-scattering
// still receives diffuse daylight, even where the seabed is beyond the depth
// buffer. Use the preset turbidity hue rather than a view-independent fill.
float3 Body=Turbid.rgb*float3(.90,.72,.58)*Turbid.a*BodyGain*(.70+.30*Sun.r);
// Diagnostic views retain the scene-radiance conversion so a fixed EV
// screenshot can compare the sun adapter, BRDF, Fresnel and environment.
// Zero leaves the shipping optics path below unchanged.
if (OpticsDebug>.5)
{
    if (OpticsDebug<1.5) return float4(max(0.0,SunIlluminance.rgb/SunReferenceLux)*RadianceUnits,1);
    if (OpticsDebug<2.5) return float4(F*Sun*Spec*RadianceUnits,1);
    if (OpticsDebug<3.5) return float4(Sun*Spec*RadianceUnits,1);
    if (OpticsDebug<4.5) return float4(F*Environment*RadianceUnits,1);
    return float4(float3(Spec,Spec,Spec)*RadianceUnits,1);
}
float3 Water=(Environment+Sun*Spec)*F+Body*(1-F);
if (NativeOptics)
{
    // sea_037 lights foam separately from water (not a dark base-color tint).
    // Its packed SH(N) coefficients are not yet recovered. The source HDR probe
    // at its broadest populated mip is the explicit UE ambient adapter here.
    float3 FoamProbeDir=normalize(float3(N.x,N.z,N.y));
    float3 FoamAmbient=LiveSkyCubeEnabled>.5
        ? TextureCubeSampleLevel(LiveSkyCube,ProbeSampler,normalize(N),6.0).rgb/RadianceUnits
        : TextureCubeSampleLevel(Probe,ProbeSampler,FoamProbeDir,6.0).rgb;
    float FoamSunFacing=saturate(dot(N,L));
    float FoamRetro=pow(saturate(dot(reflect(V,N),-L)),1.624505);
    float3 FoamLit=max(FoamAmbient,.001)*.427748
        +Sun*(FoamSunFacing*.136157+FoamRetro*.250622);
    return float4(lerp(Water,FoamLit,saturate(Foam))*RadianceUnits,F);
}
return float4(Water*(1-Foam)*RadianceUnits,F);
""", {"P": nodes["P"], "WaveP": nodes["WaveP"], "WavePhase01": nodes["WavePhase01"],
        "View": nodes["View"], "ViewDepth": view_depth, "Slope": slopes, "N": normal,
        "Lengths": nodes["Lengths"], "Grad0": nodes["Grad0"],
        "Foam": foam,
        "Probe": texture_object(mat, "SourceReflectionProbe", probe),
        "LiveSkyCube": texture_object(mat, "LiveSkyCube", probe),
        "LiveSkyCubeEnabled": scalar(mat, "LiveSkyCubeEnabled", 0),
        "SunVector": vector(mat, "SourceSunVector", (-.58,-.53,.62,0)),
        "SunIlluminance": solar_illuminance,
        "SolarColor": vector(mat, "SourceSolarColor", (3,3,3,1)),
        "Optics": packed_parameter(mat, "SourceWaterOptics", (.71,.25,.707,0)),
        "Turbid": packed_parameter(mat, "SourceTurbidity", (0,.272,.6538,.7)),
        "BodyGain": scalar(mat, "WaterBodyGain", .28),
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
        "SourceFidelity": scalar(mat, "SourceFidelity", 0),
        "GlitterIntensity": scalar(mat, "SourceGlitterIntensity", .15),
        "GlitterGain": scalar(mat, "SolarGlitterGain", 4.8),
        "GlitterGlossiness": scalar(mat, "SourceGlitterGlossiness", .65),
        "RadianceUnits": scalar(mat, "SourceRadianceToUEScene", 2.0**13.2)}, FLOAT4)
    radiance.set_editor_property("desc", "Source PMREM and diagonal-moment Fresnel, sea_037")
    rgb = custom(mat, "return Optics.rgb;", {"Optics": radiance}, FLOAT3)
    property_link(rgb, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    return radiance


def add_source_wake_foam(mat, position, textures):
    return custom(mat, """
int Count=clamp((int)StampCount,0,160);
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
    add_displacement(mat, nodes, local_water)
    gradients = add_gradients(mat, nodes)
    foam_tile = texture_object(mat, "FoamDetail", textures["FoamMapHighFreq"])
    variation = texture_object(mat, "WaterVariation", textures["waves_variation"])
    variation_extra = packed_parameter(mat, "SourceVariationExtra", (0,.5,0,2))
    amplitude = add_source_variation(mat, nodes, variation, variation_extra)
    slopes = add_source_slope_moments(mat, nodes, amplitude, variation_extra)
    surface_position = expression(mat, unreal.MaterialExpressionWorldPosition)
    surface_wake = add_source_wake_foam(mat, surface_position, textures)
    # sea_008 adds height in the vertex pass, sea_049 adds local gradients
    # to both lighting slopes. The state texture packs H,V,gradient X,Y.
    foam_inputs = {key: nodes[key] for key in ("P", "WaveP", "View", "Lengths", "WavePhase01", "WavePhase2", "Grad0", "Grad1", "Grad2", "M0", "M1", "M2")}
    foam_inputs.update({
        "Amplitude": amplitude,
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
    foam = custom(mat, "return State.x;", {"State": foam_state}, FLOAT1)
    debug = scalar(mat, "FoamDebug", 0.0)
    normal = custom(mat, """
float2 UV=(WaveP.xy-LocalDomainRelative.xy)/LocalDomainRelative.z+.5;
float2 Local=0;
if (all(UV>=0) && all(UV<=1))
    Local=Texture2DSampleLevel(LocalField, LocalFieldSampler, UV, 0).ba;
return normalize(float3(-G.xy+Local+Foam.yz,1));
""", {"G": slopes, "Foam": foam_state, "WaveP": nodes["WaveP"], **local_water}, FLOAT3)
    property_link(normal, unreal.MaterialProperty.MP_NORMAL)
    tint = vector(mat, "WaterSurfaceTint", (.005, .027, .039, 1))
    foam_tint = vector(mat, "FoamTint", (.30, .39, .42, 1))
    color = custom(mat, "return Debug>.5 ? 0.0 : lerp(Tint.rgb,FoamTint.rgb,F);",
                   {"Tint": tint, "FoamTint": foam_tint, "F": foam, "Debug": debug}, FLOAT3)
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
    reflectance = add_source_reflection(mat, nodes, slopes, normal, foam, probe, textures["T_FFTZero"])
    opacity = custom(mat, "return Debug>.5 ? 1.0 : lerp(Optics.a,.93,F);", {"F": foam, "Optics": reflectance, "Debug": debug}, FLOAT1)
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
return float3(smoothstep(100000.0,350000.0,length(View.xyz-P.xyz)),
              saturate(State.w*9409.0),0);
""", {"Optics": reflectance, "State": foam_state, "Debug": debug,
        "P": nodes["P"], "View": nodes["View"],
        "FarGroupGain": scalar(mat, "FarGroupGain", .5),
        "Profile": foam_inputs["Profile"], "Ramp": foam_inputs["Ramp"],
        "Gradient": slopes}, FLOAT3)
    property_link(diagnostic, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    water = expression(mat, unreal.MaterialExpressionSingleLayerWaterMaterialOutput)
    # Native 0x14026d8c0 computes -ln(.01) * transparency / RGB distance.
    # UE takes the exponential coefficient per centimetre of its view path.
    absorption_per_cm = tuple(4.60517025 * 2.5 / distance / 1500.0
                              for distance in (1.575, 3.375, 3.850))
    absorption = vector(mat, "WaterAbsorptionPerCm", (*absorption_per_cm, 0))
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
    build_ocean(textures, load_source_probe())
    if not ocean_only:
        build_wake(textures)
        build_wake(textures, bow=True)
    unreal.log("WARSHIPS_FFT_MATERIALS_COMPLETE")


if __name__ == "__main__":
    main()
