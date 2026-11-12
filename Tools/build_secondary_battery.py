"""Import the extracted A-hull and its independently traversable secondary mounts."""
import json
import runpy
from pathlib import Path

import unreal

ROOT = Path(__file__).resolve().parents[1]
SOURCE = ROOT / "Assets/Secondary"
DEST = "/Game/Naval/Secondary"
ASSETS = unreal.EditorAssetLibrary
TOOLS = unreal.AssetToolsHelpers.get_asset_tools()
EDIT = unreal.MaterialEditingLibrary
HELPERS = runpy.run_path(str(ROOT / "Tools/bootstrap_scene.py"))
expression = HELPERS["expression"]
connect = HELPERS["connect"]
link = HELPERS["property_link"]
custom = HELPERS["custom"]


def texture(relative, role):
    filename = SOURCE / relative
    destination = DEST + "/Textures"
    path = destination + "/" + filename.stem
    asset = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else None
    if asset is None:
        task = unreal.AssetImportTask()
        task.filename = str(filename.resolve())
        task.destination_path = destination
        task.automated = True
        TOOLS.import_asset_tasks([task])
        asset = ASSETS.load_asset(path)
        if not isinstance(asset, unreal.Texture2D):
            raise RuntimeError(f"Failed to import {filename}")
        compression = {"color": unreal.TextureCompressionSettings.TC_DEFAULT,
                       "normal": unreal.TextureCompressionSettings.TC_NORMALMAP,
                       "mask": unreal.TextureCompressionSettings.TC_MASKS}[role]
        asset.set_editor_property("compression_settings", compression)
        asset.set_editor_property("srgb", role == "color")
        ASSETS.save_loaded_asset(asset)
    return asset


def build_material(name, record):
    path = f"{DEST}/{name}"
    mat = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else None
    if mat is None:
        mat = TOOLS.create_asset(name, DEST, unreal.Material, unreal.MaterialFactoryNew())
    EDIT.delete_all_material_expressions(mat)
    blend = {"opaque": unreal.BlendMode.BLEND_OPAQUE, "masked": unreal.BlendMode.BLEND_MASKED,
             "glass": unreal.BlendMode.BLEND_TRANSLUCENT}
    mode = record["mode"]
    mat.set_editor_property("blend_mode", blend[mode])
    mat.set_editor_property("two_sided", mode != "opaque")
    mat.set_editor_property("opacity_mask_clip_value", .35)
    sampler = unreal.MaterialSamplerType
    prop = unreal.MaterialProperty
    diffuse = expression(mat, unreal.MaterialExpressionTextureSample, texture=texture(record["texture"], "color"),
                         sampler_type=sampler.SAMPLERTYPE_COLOR)
    link(diffuse, prop.MP_BASE_COLOR, "RGB")
    if mode == "masked":
        link(diffuse, prop.MP_OPACITY_MASK, "A")
    if mode == "glass":
        link(HELPERS["constant"](mat, .22), prop.MP_OPACITY)
    if record.get("normal"):
        normal = expression(mat, unreal.MaterialExpressionTextureSample, texture=texture(record["normal"], "normal"),
                            sampler_type=sampler.SAMPLERTYPE_NORMAL)
        link(normal, prop.MP_NORMAL, "RGB")
    if record.get("packed"):
        packed = expression(mat, unreal.MaterialExpressionTextureSample, texture=texture(record["packed"], "mask"),
                            sampler_type=sampler.SAMPLERTYPE_MASKS)
        roughness = custom(mat, "return max(.14,1-Gloss);", {"Gloss": packed},
                           unreal.CustomMaterialOutputType.CMOT_FLOAT1)
        connect(packed, roughness, "Gloss", "R")
        link(roughness, prop.MP_ROUGHNESS)
        link(packed, prop.MP_METALLIC, "G")
    else:
        link(HELPERS["constant"](mat, .65), prop.MP_ROUGHNESS)
    if record.get("occlusion"):
        occlusion = expression(mat, unreal.MaterialExpressionTextureSample,
                               texture=texture(record["occlusion"], "mask"), sampler_type=sampler.SAMPLERTYPE_MASKS)
        link(occlusion, prop.MP_AMBIENT_OCCLUSION, "R")
    EDIT.recompile_material(mat)
    ASSETS.save_loaded_asset(mat)
    return mat


def import_mesh(filename, expected, materials):
    name = Path(filename).stem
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
        for setting, value in (("combine_meshes", True), ("auto_generate_collision", False),
                               ("generate_lightmap_u_vs", False), ("convert_scene", True),
                               ("convert_scene_unit", True), ("force_front_x_axis", False),
                               ("reorder_material_to_fbx_order", True)):
            data.set_editor_property(setting, value)
        data.set_editor_property("normal_import_method", unreal.FBXNormalImportMethod.FBXNIM_IMPORT_NORMALS)
        task = unreal.AssetImportTask()
        task.filename = str(SOURCE / filename)
        task.destination_path = DEST
        task.destination_name = name
        task.automated = True
        task.options = options
        TOOLS.import_asset_tasks([task])
        mesh = ASSETS.load_asset(path)
    if not isinstance(mesh, unreal.StaticMesh):
        raise RuntimeError(f"Missing mesh {name}")
    # Wait for Interchange's mesh build before replacing its fallback materials.
    mesh.get_num_sections(0)
    slots = mesh.get_editor_property("static_materials")
    imported = [str(slot.get_editor_property("imported_material_slot_name")) for slot in slots]
    if sorted(imported) == sorted(expected):
        slot_names = imported
    elif len(slots) == len(expected) == 1:
        slot_names = expected
    else:
        raise RuntimeError(f"Unexpected slot names for {name}: {imported}")
    for index, material_name in enumerate(slot_names):
        material = materials[material_name]
        if mesh.get_material(index) != material:
            mesh.set_material(index, material)
        if mesh.get_material(index) != material:
            raise RuntimeError(f"Could not bind {material.get_path_name()} to {name} slot {index}")
    if not ASSETS.save_loaded_asset(mesh):
        raise RuntimeError(f"Could not save material slots on {name}")
    return mesh


def main():
    manifest = json.loads((SOURCE / "secondary_manifest.json").read_text(encoding="utf-8"))
    if manifest["build"] != 13533378 or manifest["hull_upgrade"] != "A":
        raise RuntimeError("Expected original Gneisenau A-hull from 13533378")
    ASSETS.make_directory(DEST)
    font_path = f"{DEST}/F_Chinese"
    if not ASSETS.does_asset_exist(font_path):
        face = ASSETS.duplicate_asset("/Engine/EngineFonts/Faces/DroidSansFallback", font_path)
        if not isinstance(face, unreal.FontFace):
            raise RuntimeError("Missing Unreal's bundled Droid Sans Fallback font face")
        ASSETS.save_loaded_asset(face)

    def signature(record):
        return record["source_material"], Path(record["texture"]).name, record["mode"]

    legacy = json.loads((ROOT / "Assets/Ship/ship_manifest.json").read_text(encoding="utf-8"))
    existing = {signature(record): name for name, record in legacy["materials"].items()}
    materials = {}
    for name, record in manifest["materials"].items():
        reusable = existing.get(signature(record))
        old_path = f"/Game/Naval/Gneisenau/{reusable}"
        material = ASSETS.load_asset(old_path) if reusable and ASSETS.does_asset_exist(old_path) else None
        materials[name] = material or build_material(name, record)

    def mesh_for(filename):
        return import_mesh(filename, manifest["mesh_materials"][Path(filename).stem], materials)

    hull = mesh_for(manifest["hull"]["mesh"])
    hull_size = hull.get_bounding_box().max - hull.get_bounding_box().min
    if not 24500 < hull_size.x < 25100 or not 3000 < hull_size.y < 3300:
        raise RuntimeError(f"A-hull forward axis or scale is wrong: {hull_size}")
    legacy_mounts = [entry["mount_cm"] for entry in legacy["turrets"]]
    if [entry["mount_cm"] for entry in manifest["hull"]["main_battery_mounts"]] != legacy_mounts:
        raise RuntimeError("A-hull main battery pivots disagree with the existing articulated meshes")
    meshes = {key: (mesh_for(model["body"]), mesh_for(model["barrels"]))
              for key, model in manifest["models"].items()}
    mounts = []
    for index, entry in enumerate(manifest["mounts"], 1):
        if entry["hardpoint"] != f"HP_GGS_{index}":
            raise RuntimeError("The hardpoint order must match the native traverse table")
        model = manifest["models"][entry["model"]]
        muzzles = model["muzzles_relative_to_barrel_cm"]
        mount = unreal.NavalMount()
        for key, value in {
            "position": unreal.Vector(*entry["mount_cm"]),
            "rest_yaw": entry["default_yaw_degrees"],
            "traverse_limit": max(map(abs, entry["horiz_sector_degrees"])),
            "turret_mesh": meshes[entry["model"]][0], "barrel_mesh": meshes[entry["model"]][1],
            "barrel_pivot": unreal.Vector(*model["barrel_pivot_cm"]),
            "barrel_count": len(muzzles), "muzzle_offsets": [unreal.Vector(*point) for point in muzzles],
            "barrel_length": muzzles[0][0],
        }.items():
            mount.set_editor_property(key, value)
        mounts.append(mount)
    if len(mounts) != 15 or sum(mount.get_editor_property("barrel_count") for mount in mounts) != 26:
        raise RuntimeError("Incomplete secondary battery")
    name = "DA_SourceSecondary"
    path = f"{DEST}/{name}"
    if ASSETS.does_asset_exist(path):
        definition = ASSETS.load_asset(path)
    else:
        factory = unreal.DataAssetFactory()
        factory.set_editor_property("data_asset_class", unreal.ShipDefinition)
        definition = TOOLS.create_asset(name, DEST, unreal.ShipDefinition, factory)
    for key, value in {"hull_mesh": hull, "mounts": mounts, "muzzle_speed_meters": 875.,
                       "shell_drag": .00008, "reload_seconds": 9., "turret_degrees_per_second": 60.,
                       "max_range_meters": 6300., "minimum_dispersion_meters": 40.,
                       "lateral_dispersion_at_max_range_meters": 160.,
                       "longitudinal_dispersion_at_max_range_meters": 220., "shell_damage": 550.}.items():
        definition.set_editor_property(key, value)
    if not ASSETS.save_loaded_asset(definition):
        raise RuntimeError("Could not save secondary battery")
    unreal.log("NAVAL_SECONDARY_ASSETS_READY mounts=15 barrels=26")


if __name__ == "__main__":
    main()
