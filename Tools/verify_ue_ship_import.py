"""Read-only UE checks after Tools/import_ship.py has completed."""
from pathlib import Path
import json
import unreal
root=Path(__file__).resolve().parent.parent
manifest=json.loads((root/'Assets/Ship/ship_manifest.json').read_text())
assets=unreal.EditorAssetLibrary
asset_library=unreal.NavalAssetLibrary
results=[]
for name, names in manifest['mesh_materials'].items():
    mesh=assets.load_asset('/Game/Naval/Gneisenau/'+name)
    assert mesh is not None, name
    slots=mesh.get_editor_property('static_materials')
    assert len(slots)==len(names),(name,len(slots),len(names))
    for slot,expected in zip(slots,names):
        material=slot.get_editor_property('material_interface')
        assert material.get_name()==expected,(name,material.get_name(),expected)
        assert str(slot.get_editor_property('material_slot_name'))==expected,(name,expected)
        mode=manifest['materials'][expected]['mode']
        assert material.get_editor_property('two_sided') == (mode in ('masked','glass'))
    assert asset_library.configure_ship_mesh_normals(mesh,False),(name,'normal/tangent build settings')
    results.append({'mesh':name,'material_slots':len(slots),'validated':True})
report = root / 'Saved/Validation/ue_ship_import_validation.json'
report.parent.mkdir(parents=True, exist_ok=True)
report.write_text(json.dumps(results, indent=2), encoding='utf-8')
unreal.log('WARSHIPS_SHIP_RENDER_ASSETS_VERIFIED')
