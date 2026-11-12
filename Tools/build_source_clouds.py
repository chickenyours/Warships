"""Import authored cloud textures and share their visibility between receivers."""
import json
import math
from pathlib import Path
import runpy

import unreal


TOOLS = Path(__file__).resolve().parent
SOURCE = TOOLS.parent / "Assets/OceanV4/SourceClouds"
DESTINATION = "/Game/Naval/SourceClouds"
ASSETS = unreal.EditorAssetLibrary
HELPERS = runpy.run_path(str(TOOLS / "bootstrap_scene.py"))
custom, expression, constant, scalar, vector, material, property_link, save_material = (
    HELPERS[name] for name in ("custom", "expression", "constant", "scalar", "vector", "material",
                               "property_link", "save_material")
)
SHADOW_NAMES = ("T_SourceCloudShadowBlurred", "T_SourceCloudShadowCumulus")
DOCK_SHADOW = "T_SourceCloudShadowCumulusHigh"
FLOAT1 = unreal.CustomMaterialOutputType.CMOT_FLOAT1
VOLUME_NAMES = ("T_SourceCloudLayout", "T_SourceCloudProfile", "T_SourceCloudNoise")
RAY_JITTER = "T_SourceCloudRayJitter"


def import_texture(name, asset_type, compression, wrap=True):
    task = unreal.AssetImportTask()
    task.filename = str(SOURCE / (name + ".dds"))
    task.destination_path = DESTINATION
    task.destination_name = name
    task.automated = True
    task.replace_existing = True
    task.save = False
    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks([task])
    result = task.get_objects()
    if len(result) != 1 or not isinstance(result[0], asset_type):
        raise RuntimeError(f"Failed to import source cloud texture {name}: {result}")
    texture = result[0]
    texture.set_editor_property("srgb", False)
    texture.set_editor_property("compression_settings", compression)
    mips = (unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS if isinstance(texture, unreal.VolumeTexture)
            else unreal.TextureMipGenSettings.TMGS_LEAVE_EXISTING_MIPS)
    texture.set_editor_property("mip_gen_settings", mips)
    texture.set_editor_property("filter", unreal.TextureFilter.TF_TRILINEAR)
    texture.set_editor_property("never_stream", True)
    if isinstance(texture, unreal.Texture2D):
        address = unreal.TextureAddress.TA_WRAP if wrap else unreal.TextureAddress.TA_CLAMP
        texture.set_editor_property("address_x", address)
        texture.set_editor_property("address_y", address)
    if not ASSETS.save_loaded_asset(texture):
        raise RuntimeError(f"Failed to save source cloud texture {name}")
    return texture


def texture_node(mat, name):
    texture = ASSETS.load_asset(f"{DESTINATION}/{name}")
    if texture is None:
        raise RuntimeError(f"Missing imported cloud texture {name}")
    return expression(mat, unreal.MaterialExpressionTextureObject, texture=texture,
                      sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR)


def rgba(mat, name, values):
    packed = expression(mat, unreal.MaterialExpressionAppendVector)
    source = vector(mat, "SourceCloud" + name, values)
    HELPERS["connect"](source, packed, "A")
    HELPERS["connect"](source, packed, "B", "A")
    return packed


def settings():
    return json.loads((SOURCE / "SunnyCloudSettings.json").read_text(encoding="utf-8"))


def shadow_parameters(source, sky):
    wind_yaw = sky["windYaw"] - 2 * sky["skyDomeYaw"]
    speed = sky["windScrollDist"] * sky["cycleFrequency"]
    drift = []
    for scale, yaw, gain in ((source["scaleLayer0"], wind_yaw, 1.0),
                             (source["scaleLayer1"], wind_yaw - source["yawShiftLayer1"],
                              source["speedCoefficientLayer1"])):
        phase_speed = speed * scale * gain
        angle = math.radians(yaw)
        drift.extend((phase_speed * math.cos(angle), phase_speed * math.sin(angle)))
    offset = (source.get("shiftX", 0.0) * .005, source.get("shiftZ", 0.0) * .005)
    return {
        "Drift": drift,
        **{f"Layer{i}": (source[f"intensityLayer{i}"], .005 * source[f"scaleLayer{i}"], *offset)
           for i in range(2)},
    }


def shadow_expression(mat, position, view, *, water):
    weather = json.loads((TOOLS.parent / "Research/ocean_v2/ocean_settings.json").read_text(encoding="utf-8"))
    sky = "/space.ubersettings/Root/Weather[Sunny]/Sky/SkyDome/settings/"
    sunny_sky = {name: float(weather[sky + name]) for name in ("windYaw", "skyDomeYaw", "windScrollDist", "cycleFrequency")}
    dock = json.loads((SOURCE / "DockCloudSettings.json").read_text(encoding="utf-8"))
    inputs = {
        "P": position,
        "View": view,
        "Enabled": scalar(mat, "SourceCloudShadows", 0) if water else constant(mat, 1),
        "Time": expression(mat, unreal.MaterialExpressionTime),
        "TimeOffset": scalar(mat, "SourceCloudTimeOffset", 0),
        "DockContrast": scalar(mat, "SourceDockCloudContrast", 0),
        "Fade": rgba(mat, "Fade", (100**2, 400**2 - 100**2, 150, 150)),
        "UseProjection": scalar(mat, "SourceCloudProjectionEnabled", 0),
        "ProjectionWidth": scalar(mat, "SourceCloudProjectionWidth", 4_000_000),
        "ToSun": vector(mat, "SourceCloudToSun", (1, 0, 1, 0)),
        "Projection": expression(mat, unreal.MaterialExpressionTextureObjectParameter,
                                 parameter_name="SourceCloudProjection",
                                 texture=ASSETS.load_asset(f"{DESTINATION}/{SHADOW_NAMES[1]}"),
                                 sampler_type=unreal.MaterialSamplerType.SAMPLERTYPE_LINEAR_COLOR),
    }
    for prefix, values in (("Sunny", shadow_parameters(settings()["CloudsShadows"], sunny_sky)),
                           ("Dock", shadow_parameters(dock["CloudsShadows"], dock["SkyDome"]))):
        for name, value in values.items():
            inputs[prefix + name] = rgba(mat, prefix + name, value)
    for index, texture_name in enumerate(SHADOW_NAMES):
        inputs[f"Map{index}"] = texture_node(mat, texture_name)
    inputs["DockMap1"] = texture_node(mat, DOCK_SHADOW)
    return custom(mat, (TOOLS / "source_cloud_shadow.hlsl").read_text(encoding="utf-8"), inputs, FLOAT1)


def build_shadow_light_function():
    mat = material("M_SourceCloudShadow", unlit=True)
    mat.set_editor_property("material_domain", unreal.MaterialDomain.MD_LIGHT_FUNCTION)
    position = expression(mat, unreal.MaterialExpressionWorldPosition)
    view = expression(mat, unreal.MaterialExpressionCameraPositionWS)
    shadow = shadow_expression(mat, position, view, water=False)
    property_link(shadow, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    save_material(mat)


def volume_density_inputs(mat):
    authored = settings()
    profile = authored["Volumetrics"]
    layer = profile["LowLayer"]
    base = profile["BaseNoise"]
    detail = profile["DetailNoise"]
    rotation = layer["skyTextureRotation"]
    noise_average = authored["cloudNoiseMetadata"]["authoredMeans"][0]
    return {
        "Layer": rgba(mat, "VolumeLayer", (layer["volumeStart"], layer["volumeHeight"],
                                           layer["globalScaleKm"] * 1000, layer["globalCoverage"])),
        "Transform": rgba(mat, "VolumeTransform", (math.cos(rotation), math.sin(rotation),
                                                    layer["skyTexturePlacementX"], layer["skyTexturePlacementY"])),
        "Influence": rgba(mat, "VolumeInfluence", (layer["influenceRed"], layer["influenceGreen"],
                                                    layer["influenceBlue"], 1 + detail["noise2Erosion"])),
        "NoiseScaleStrength": rgba(mat, "VolumeNoise", (*base["noise1Scales"], base["noise1Strength"])),
        "DensityParams": rgba(mat, "VolumeDensity", (base["noise1Bias"], layer["globalDensity"],
                       (noise_average - detail["noise2Bias"]) * detail["noise2Strength"], layer["densityPower"])),
        "LayoutMap": texture_node(mat, VOLUME_NAMES[0]),
        "ProfileMap": texture_node(mat, VOLUME_NAMES[1]),
        "NoiseMap": texture_node(mat, VOLUME_NAMES[2]),
    }


def sky_cloud_expression(mat, to_eye, probe):
    inputs = volume_density_inputs(mat)
    profile = settings()["Volumetrics"]
    lighting = profile["Lighting"]
    inputs.update({
        "Enabled": scalar(mat, "SourceCloudVolume", 0),
        "ToEye": to_eye,
        "EyePosition": expression(mat, unreal.MaterialExpressionCameraPositionWS),
        "ToSun": vector(mat, "SourceCloudToSun", (1, 0, 1, 0)),
        "SunColor": vector(mat, "SourceCloudSunColor", (1.95, 1.7897, 1.599, 1)),
        "Albedo": vector(mat, "SourceCloudAlbedo", (*lighting["albedoCloudColor"], 1)),
        "PhaseParams": rgba(mat, "VolumePhase", (lighting["lightPhaseEccentricityForward"],
                         lighting["lightPhaseEccentricityBackward"], lighting["lightPhaseBlendWeight"],
                         lighting["ambientOcclusion"])),
        "MultipleScattering": vector(mat, "SourceCloudMultipleScattering", (lighting["multiscatterIntensity"],
                                      lighting["multiscatterOcclusion"], lighting["multiscatterEccentricity"], 0)),
        "MaxLightTrace": constant(mat, profile["LowLayer"]["shadowTracingMaxDistance"]),
        "MarchingSteps": constant(mat, profile["PerformanceToggles"]["marchingSteps"]),
        "RayJitter": texture_node(mat, RAY_JITTER),
        "CloudProbe": probe,
    })
    code = "\n".join((TOOLS / name).read_text(encoding="utf-8") for name in
                     ("source_cloud_density.hlsl", "source_cloud_sky.hlsl"))
    return custom(mat, code, inputs, unreal.CustomMaterialOutputType.CMOT_FLOAT4)


def build_sun_projection():
    mat = material("M_SourceCloudSunProjection", unlit=True)
    inputs = volume_density_inputs(mat)
    inputs.update({
        "UV": expression(mat, unreal.MaterialExpressionTextureCoordinate),
        "Width": scalar(mat, "SourceCloudProjectionWidth", 4_000_000),
        "ToSun": vector(mat, "SourceCloudToSun", (1, 0, 1, 0)),
        "MaxTrace": constant(mat, settings()["Volumetrics"]["LowLayer"]["shadowTracingMaxDistance"]),
    })
    projection = custom(mat, (TOOLS / "source_cloud_density.hlsl").read_text(encoding="utf-8") + """
FSourceCloudDensity Cloud;
float3 Direction=normalize(ToSun);
float3 Origin=float3((UV-.5)*Width*.01,0);
float Start=(Layer.x-200.0)/max(.05,Direction.z);
float Step=min((Layer.y+400.0)/max(.05,Direction.z),MaxTrace)/24.0;
float OpticalDepth=0.0;
[loop] for (int Index=0; Index<24; ++Index)
{
    float3 Point=Origin+Direction*(Start+(Index+.5)*Step);
    OpticalDepth+=Step*Cloud.Evaluate(Point,0.0,Layer,Transform,Influence,NoiseScaleStrength,DensityParams,
        LayoutMap,LayoutMapSampler,ProfileMap,ProfileMapSampler,NoiseMap,NoiseMapSampler);
    if (OpticalDepth>=4.605170)
        break;
}
return exp(-OpticalDepth);
""", inputs, FLOAT1)
    property_link(projection, unreal.MaterialProperty.MP_EMISSIVE_COLOR)
    save_material(mat)


def main():
    ASSETS.make_directory(DESTINATION)
    for name in (*SHADOW_NAMES, DOCK_SHADOW):
        import_texture(name, unreal.Texture2D, unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
    import_texture(VOLUME_NAMES[0], unreal.Texture2D, unreal.TextureCompressionSettings.TC_HDR)
    import_texture(VOLUME_NAMES[1], unreal.Texture2D, unreal.TextureCompressionSettings.TC_HDR, wrap=False)
    import_texture(VOLUME_NAMES[2], unreal.VolumeTexture, unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
    import_texture(RAY_JITTER, unreal.VolumeTexture, unreal.TextureCompressionSettings.TC_VECTOR_DISPLACEMENTMAP)
    build_shadow_light_function()
    build_sun_projection()
    unreal.log("WARSHIPS_SOURCE_CLOUD_SHADOWS_READY")


if __name__ == "__main__":
    main()
