"""Import the two water presets identified in the user's WoWS captures."""
from pathlib import Path
import base64
import json
import runpy
import struct

import unreal


ROOT = Path(__file__).resolve().parents[1]
CONTENT = "/Game/Naval/OceanV4"
ASSETS = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()


def import_probe(filename):
    path = ROOT / "Assets" / "OceanV4" / filename
    asset = CONTENT + "/" + path.stem
    probe = ASSETS.load_asset(asset) if ASSETS.does_asset_exist(asset) else None
    if probe is None:
        task = unreal.AssetImportTask()
        task.filename = str(path)
        task.destination_path = CONTENT
        task.automated = True
        task.save = False
        TOOLS.import_asset_tasks([task])
        probe = ASSETS.load_asset(asset)
    if not isinstance(probe, unreal.TextureCube):
        raise RuntimeError(f"Could not import source HDR cube: {filename}")
    probe.set_editor_property("srgb", False)
    probe.set_editor_property("compression_settings", unreal.TextureCompressionSettings.TC_HDR)
    probe.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_LEAVE_EXISTING_MIPS)
    ASSETS.save_loaded_asset(probe)
    return probe


def write_profile(asset_name, map_name, weather_name, source):
    weather = source[map_name]["weather"][weather_name]["values"]
    sim = lambda name: weather["Sea/Simulation/" + name]
    foam = lambda name: weather["Sea/Foam/" + name]
    optics = lambda name: weather["Sea/Optics/" + name]
    sun = lambda name, default=None: weather.get("Sky/Sun/" + name, default)
    path = CONTENT + "/" + asset_name
    profile = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else None
    if profile is None:
        factory = unreal.DataAssetFactory()
        factory.set_editor_property("data_asset_class", unreal.OceanSpectrumProfile)
        profile = TOOLS.create_asset(asset_name, CONTENT, unreal.OceanSpectrumProfile, factory)
    if profile is None:
        raise RuntimeError(f"Could not create {asset_name}")
    bands = []
    for index in range(3):
        band = unreal.NavalSpectrumBand()
        for name, key in {
            "patch_length": "fftPatchSize", "wind_multiplier": "fftWindSpeed",
            "fetch": "fftFetchWave", "amplitude": "fftAmplitudeWave",
            "peak_enhancement": "fftPeakEnhanceWave", "spread_blend": "fftSpreadBlendWave",
            "swell": "fftSwellWave", "choppiness": "fftChoppyScale",
        }.items():
            band.set_editor_property(name, sim(f"{key}{index}"))
        band.set_editor_property("wind_angle_offset", sim("wavesWindAngles")[index])
        bands.append(band)
    large = unreal.NavalSpectrumBand()
    for name, key in {
        "wind_multiplier": "windSpeed", "fetch": "fetch", "amplitude": "amplitude",
        "peak_enhancement": "peakEnhance", "spread_blend": "spreadBlend", "swell": "swell",
    }.items():
        large.set_editor_property(name, sim(key + "LargeWave"))
    color = unreal.LinearColor
    source_sh = json.loads((ROOT / "Config" / "SourceFoamSH.json").read_text(encoding="utf-8"))
    sh_key = f"{map_name}/{weather_name}"
    foam_sh = [color(*row) for row in source_sh["presets"][sh_key]["packed_sh"]]
    if len(foam_sh) != 7:
        raise RuntimeError("Expected seven packed source foam SH vectors for " + sh_key)
    absorption = [4.60517025 * optics("waterTransparency") / max(.01, v) / 1500
                  for v in optics("rgbAbsorption")[:3]]
    properties = {
        "source_preset": f"{map_name}_{weather_name}", "bands": bands, "large_wave": large,
        "use_source_band_windows": True, "base_wind_speed": 1., "fetch_scale": 1000.,
        "height_scale": 1., "spectrum_unit_centimeters": 100.,
        "wind_angle_degrees": sim("simpleWavesWindAngle"), "depth": sim("depth"),
        # The native uploader uses 12*pi/L, i.e. the default intersection of six.
        "spectrum_intersection": weather.get("Sea/Simulation/spectrumIsect", 6.),
        "wave_time_scale": sim("simpleWavesTimeScale"),
        "foam_fade_rate": foam("waveFoamFadeRate"), "foam_coverage": foam("waveFoamCoverage"),
        "foam_hats": foam("waveFoamHats"),
        "reflection_probe": import_probe(f"{map_name}_{weather_name}_main_probe_rgba16f.dds"),
        "variation": color(sim("variationMapOffset"), sim("variationMapPower"),
                           sim("variationMapThreshold"), sim("variationMapScale")),
        "variation_extra": color(sim("variationMapMinWave2Val"), sim("variationMapThresholdSmooth"),
                                 sim("UVWarpingAmplitude"), sim("UVWarpingFrequency")),
        "foam_surface": color(foam("deformFoamMult"), foam("foamTextureScale"),
                              foam("foamSurfaceRampMin"), foam("foamFadeFactor")),
        "foam_subsurface_ramps": color(*foam("foamDeepSubSurfRamp"), *foam("foamSubSurfRamp")),
        "foam_subsurface_params": color(foam("foamSubSurfDepth"), foam("foamDeepSubSurfMult"),
                                         foam("foamSubSurfMult"), optics("refrTotalFactor")),
        "foam_sh": foam_sh,
        "water_optics": color(optics("reflectionMapSpecIntensity"), optics("reflectionMapSpecRoughness"),
                              optics("momentsFresnelInfluence"), optics("waveSharpFactor")),
        "absorption_per_cm": color(*absorption, 0),
        "turbidity": color(*optics("turbidColor")[:3], optics("turbidGlobalBrightness")),
        "solar_color": color(*sun("color")),
        "solar_angles": color(sun("yaw"), sun("pitch"), sun("angularSize", .53), 0),
        "source_subsurface_sun": color(optics("subSurfaceThicknessMinSun"), optics("subSurfaceThicknessMaxSun"),
                                       optics("subSurfaceBrightnessSun"), optics("subSurfaceSunFalloff")),
        "source_subsurface_env": color(optics("subSurfaceThicknessMinEnv"), optics("subSurfaceThicknessMaxEnv"),
                                       optics("subSurfaceBrightnessEnv"), optics("subSurfaceNormalSmoothness")),
        "source_subsurface_color": color(*optics("subSurfaceColor")),
        "glitter_intensity": optics("sunGlitterIntensity"), "glitter_glossiness": optics("sunGlitterGlossiness"),
        "ambient_multiplier": weather["HDR/Environment/ambientLumMultiplier"],
    }
    for name, value in properties.items():
        profile.set_editor_property(name, value)
    if not ASSETS.save_loaded_asset(profile):
        raise RuntimeError(f"Could not save {asset_name}")
    return profile


def write_harbor_profile(source):
    """Explicit visual adaptation; leave the recovered Dock values reproducible."""
    profile = write_profile("DA_HarborWater", "Dock", "Default", source)
    bands = list(profile.get_editor_property("bands"))
    # Favor slower rolling swell over the small, rapidly changing bands. Keep
    # the FFT displacement and CPU buoyancy on the same adjusted spectrum.
    for band, gain, patch in zip(bands, (2.4, .80, .70), (431.,47.,7.)):
        band.set_editor_property("patch_length", patch)
        band.set_editor_property("amplitude", band.get_editor_property("amplitude") * gain)
    bands[0].set_editor_property("choppiness", 1.10)
    profile.set_editor_property("bands", bands)
    large = profile.get_editor_property("large_wave")
    large.set_editor_property("amplitude", large.get_editor_property("amplitude") * 1.0)
    profile.set_editor_property("large_wave", large)
    profile.set_editor_property("wave_time_scale", .72)
    profile.set_editor_property("foam_coverage", profile.get_editor_property("foam_coverage") * .85)
    foam_surface = profile.get_editor_property("foam_surface")
    profile.set_editor_property("foam_surface", unreal.LinearColor(
        foam_surface.r, foam_surface.g, foam_surface.b, foam_surface.a * .90))
    profile.set_editor_property("foam_filaments", unreal.LinearColor(14., .64, .20, .90))
    profile.set_editor_property("wind_ripple_strength", .30)
    if not ASSETS.save_loaded_asset(profile):
        raise RuntimeError("Could not save DA_HarborWater")
    unreal.log("WARSHIPS_FINE_HARBOR_READY patches=431/47/7 time_scale=.72 swell_gain=2.4 foam_coverage=.85x")


def apply_ocean_sunny_lighting(profile):
    settings = json.loads((ROOT / "Research/ocean_v2/ocean_settings.json").read_text(encoding="utf-8"))
    prefix = "/space.ubersettings/Root/Weather[Sunny]/"

    def field(group, name):
        return settings[f"{prefix}{group}/settings/{name}"]

    def number(group, name):
        return float(field(group, name))

    def vector(group, *names):
        return unreal.LinearColor(*(number(group, name) for name in names))

    def components(group, name):
        return [float(value) for value in field(group, name).split()]

    sky_path = CONTENT + "/M_OceanSunnySourceSky"
    probe_path = CONTENT + "/T_OceanSunnyProbe"
    scene_probe_path = CONTENT + "/T_OceanSunnySceneProbe"
    if not all(ASSETS.does_asset_exist(path) for path in (sky_path, probe_path, scene_probe_path)):
        runpy.run_path(str(ROOT / "Tools/build_source_sky.py"), run_name="__main__")
    sky = ASSETS.load_asset(sky_path)
    probe = ASSETS.load_asset(probe_path)
    scene_probe = ASSETS.load_asset(scene_probe_path)
    cloud_materials = {key: "/Game/Naval/M_SourceCloud" + suffix for key, suffix in (
        ("cloud_shadow_material", "Shadow"), ("cloud_projection_material", "SunProjection"))}
    if not all(ASSETS.does_asset_exist(path) for path in cloud_materials.values()):
        runpy.run_path(str(ROOT / "Tools/build_source_clouds.py"), run_name="__main__")
    if not isinstance(sky, unreal.MaterialInterface) or not all(isinstance(cube, unreal.TextureCube) for cube in (probe, scene_probe)):
        raise RuntimeError("Invalid Ocean Sunny sky or reflection probe")

    source_sh = struct.unpack("<27f", base64.b64decode(field("PBS/SphericalHarmonics", "harmonics")))
    first = [unreal.LinearColor(source_sh[k] - source_sh[18 + k], *source_sh[k + 3:k + 12:3]) for k in range(3)]
    second = [unreal.LinearColor(source_sh[12 + k], source_sh[15 + k], 3 * source_sh[18 + k], source_sh[21 + k])
              for k in range(3)]
    sh = first + second + [unreal.LinearColor(*source_sh[24:27], 0)]
    optics, foam, fog = "Sea/Optics", "Sea/Foam", "Fog"
    absorption = [4.60517025 * number(optics, "waterTransparency") / distance / 1500
                  for distance in components(optics, "rgbAbsorption")[:3]]
    fog_color = components(fog, "fogColor")
    daylight = unreal.NavalDaylightSettings()
    for name, value in {
        "sky_material": sky, "reflection_probe": probe, "scene_reflection_probe": scene_probe, "ambient_sh": sh,
        **{key: ASSETS.load_asset(path) for key, path in cloud_materials.items()},
        "cloud_volume_kilometers": unreal.Vector(*(number("Sky/Volumetrics/LowLayer", name) * .001 for name in
                                                      ("volumeStart", "volumeHeight", "shadowTracingMaxDistance"))),
        "cloud_reflection_influence": number(optics + "/SeaShadows", "seaShadowsSurfIntensity"),
        "solar_color": unreal.LinearColor(*(float(v) for v in field("Sky/Sun", "color").split())),
        "solar_angles": vector("Sky/Sun", "yaw", "pitch", "angularSize"),
        "exposure": vector("HDR/Tonemapping", "eyeDarkLimit", "eyeLightLimit", "middleGray"),
        "tone_curve": vector("HDR/Tonemapping", "gtContrast", "gtLinearSectionStart", "gtLinearSectionLength", "gtBlack"),
        "bloom_amount": number("HDR/Bloom", "bloomAmount"),
        "water_optics": vector(optics, "reflectionMapSpecIntensity", "reflectionMapSpecRoughness",
                               "momentsFresnelInfluence", "waveSharpFactor"),
        "reflection_range": vector(optics, "reflectionMapSpecSharpness", "momentsFresnelInfluenceStartDist"),
        "fog_color_density": unreal.LinearColor(*(value * fog_color[3] for value in fog_color[:3]),
                                                number(fog, "fogDensity")),
        "fog_shape": vector(fog, "fogHeight", "fogHeightFalloff", "fogNearDistance", "fogREMFactor"),
        "fog_sky": unreal.LinearColor(number(fog, "skyLow"), number(fog, "skyHigh"),
                                      number(fog, "fogDensityNoBinocularMult"), 0),
        "absorption_per_cm": unreal.LinearColor(*absorption, 0),
        # Native 0x14026da12 multiplies the authored scalar by 0.15 on upload.
        "turbidity": unreal.LinearColor(*components(optics, "turbidColor")[:3],
                                       .15 * number(optics, "turbidGlobalBrightness")),
        "turbidity_secondary": unreal.LinearColor(*components(optics, "turbidColor2")[:3],
                                                 number(optics, "turbidColor2Amount")),
        "turbidity_desaturation_power": number(optics, "turbidSecondComponentPow"),
        "glitter_refraction": vector(optics, "sunGlitterIntensity", "sunGlitterGlossiness", "refrDistortion", "refrTotalFactor"),
        "subsurface_sun": vector(optics, "subSurfaceThicknessMinSun", "subSurfaceThicknessMaxSun",
                                  "subSurfaceBrightnessSun", "subSurfaceSunFalloff"),
        "subsurface_environment": vector(optics, "subSurfaceThicknessMinEnv", "subSurfaceThicknessMaxEnv",
                                          "subSurfaceBrightnessEnv", "subSurfaceNormalSmoothness"),
        "subsurface_color": unreal.LinearColor(*components(optics, "subSurfaceColor")),
        "foam_subsurface_ramps": unreal.LinearColor(*components(foam, "foamDeepSubSurfRamp"),
                                                   *components(foam, "foamSubSurfRamp")),
        "foam_subsurface_params": unreal.LinearColor(number(foam, "foamSubSurfDepth"),
                                                    number(foam, "foamDeepSubSurfMult"),
                                                    number(foam, "foamSubSurfMult"),
                                                    number(optics, "refrTotalFactor")),
    }.items():
        daylight.set_editor_property(name, value)
    authored_dock = json.loads((ROOT / "Assets/OceanV4/SourceClouds/DockCloudSettings.json").read_text(encoding="utf-8"))
    dock_optics = authored_dock["WaterOptics"]
    dock_sun = authored_dock["Sun"]
    dock_sh = json.loads((ROOT / "Config/SourceFoamSH.json").read_text(encoding="utf-8"))
    dock = unreal.NavalDockContrastSettings()
    for name, value in {
        "solar_color": unreal.LinearColor(*dock_sun["color"]),
        "solar_angles": unreal.LinearColor(dock_sun["yaw"], dock_sun["pitch"], number("Sky/Sun", "angularSize"), 0),
        "ambient_sh": [unreal.LinearColor(*row) for row in dock_sh["presets"]["Dock/Default"]["packed_sh"]],
        "subsurface_sun": unreal.LinearColor(*(dock_optics[key] for key in (
            "subSurfaceThicknessMinSun", "subSurfaceThicknessMaxSun", "subSurfaceBrightnessSun", "subSurfaceSunFalloff"))),
        "subsurface_environment": unreal.LinearColor(*(dock_optics[key] for key in (
            "subSurfaceThicknessMinEnv", "subSurfaceThicknessMaxEnv", "subSurfaceBrightnessEnv", "subSurfaceNormalSmoothness"))),
        "subsurface_color": unreal.LinearColor(*dock_optics["subSurfaceColor"]),
        "turbidity": unreal.LinearColor(*dock_optics["turbidColor"][:3], .15 * dock_optics["turbidGlobalBrightness"]),
        "turbidity_secondary": unreal.LinearColor(*dock_optics["turbidColor2"][:3], dock_optics["turbidColor2Amount"]),
        "turbidity_desaturation_power": dock_optics["turbidSecondComponentPow"],
        "glitter": unreal.Vector2D(dock_optics["sunGlitterIntensity"], dock_optics["sunGlitterGlossiness"]),
        "cloud_reflection_influence": authored_dock["SeaShadows"]["seaShadowsSurfIntensity"],
    }.items():
        dock.set_editor_property(name, value)
    daylight.set_editor_property("dock_contrast", dock)
    profile.set_editor_property("daylight", daylight)
    if not ASSETS.save_loaded_asset(profile):
        raise RuntimeError("Could not save the Ocean Sunny lighting profile")


def main():
    source = json.loads((ROOT / "Config" / "WaterPresets.json").read_text(encoding="utf-8"))
    ASSETS.make_directory(CONTENT)
    write_profile("DA_SolomonWater", "01_solomon_islands", "Cloudy", source)
    dock = write_profile("DA_DockWater", "Dock", "Default", source)
    apply_ocean_sunny_lighting(dock)
    write_harbor_profile(source)
    unreal.log("WARSHIPS_REFERENCE_WATER_PROFILES_READY")


if __name__ == "__main__":
    main()
