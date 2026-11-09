"""Import the two water presets identified in the user's WoWS captures."""
from pathlib import Path
import json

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
        "water_optics": color(optics("reflectionMapSpecIntensity"), optics("reflectionMapSpecRoughness"),
                              optics("momentsFresnelInfluence"), optics("waveSharpFactor")),
        "absorption_per_cm": color(*absorption, 0),
        "turbidity": color(*optics("turbidColor")[:3], optics("turbidGlobalBrightness")),
        "solar_color": color(*sun("color")),
        "solar_angles": color(sun("yaw"), sun("pitch"), sun("angularSize", .53), 0),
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


def main():
    source = json.loads((ROOT / "Config" / "WaterPresets.json").read_text(encoding="utf-8"))
    ASSETS.make_directory(CONTENT)
    write_profile("DA_SolomonWater", "01_solomon_islands", "Cloudy", source)
    write_profile("DA_DockWater", "Dock", "Default", source)
    write_harbor_profile(source)
    unreal.log("WARSHIPS_REFERENCE_WATER_PROFILES_READY")


if __name__ == "__main__":
    main()
