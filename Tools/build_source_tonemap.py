"""Build the Ocean Sunny resolve from the original GT LUT and HDR resolve shaders."""

from pathlib import Path
import runpy
import unreal

sky_builder = runpy.run_path(str(Path(__file__).with_name('build_source_sky.py')))
ASSETS, DEST, EDIT, TOOLS, link, node = (sky_builder[key] for key in ('ASSETS', 'DEST', 'EDIT', 'TOOLS', 'link', 'node'))


def main():
    name = 'M_OceanSunnyTonemap'
    path = DEST + '/' + name
    material = ASSETS.load_asset(path) if ASSETS.does_asset_exist(path) else None
    if material is None:
        material = TOOLS.create_asset(name, DEST, unreal.Material, unreal.MaterialFactoryNew())
    if not isinstance(material, unreal.Material):
        raise RuntimeError('Could not create ' + path)
    EDIT.delete_all_material_expressions(material)
    material.set_editor_property('material_domain', unreal.MaterialDomain.MD_POST_PROCESS)
    material.set_editor_property('blendable_location', unreal.BlendableLocation.BL_REPLACING_TONEMAPPER)
    material.set_editor_property('disable_pre_exposure_scale', True)
    scene = node(material, unreal.MaterialExpressionSceneTexture, -520, -160,
                 scene_texture_id=unreal.SceneTextureId.PPI_POST_PROCESS_INPUT0)
    bloom = node(material, unreal.MaterialExpressionSceneTexture, -520, 0,
                 scene_texture_id=unreal.SceneTextureId.PPI_POST_PROCESS_INPUT2)
    eye = node(material, unreal.MaterialExpressionEyeAdaptation, -520, 150)
    curve = node(material, unreal.MaterialExpressionVectorParameter, -520, 240,
                 parameter_name='SourceGTCurve', default_value=unreal.LinearColor(1.2, .2, .2, 1.3))
    resolve = node(material, unreal.MaterialExpressionCustom, -140, 0,
                   output_type=unreal.CustomMaterialOutputType.CMOT_FLOAT3, code=r'''
// hdr_resolve_04 applies exposure before the ACES input matrix. The
// Undo pre-exposure explicitly and apply UE's adapted gain in scene units.
float3 hdr = (Scene.rgb + Bloom.rgb) * (View.OneOverPreExposure * ExposureScale);
float3 x = clamp(float3(dot(hdr, float3(.597190,.354580,.048230)),
                        dot(hdr, float3(.076000,.908340,.015660)),
                        dot(hdr, float3(.028400,.133830,.837770))), 0.0, 150.0);

// tonemap_lut_bake_00. Evaluate the native toe, linear section and shoulder
// analytically in place of sampling its 8192-entry luminance table.
float c = Curve.x, m = Curve.y, l = Curve.z, b = Curve.w;
float l0 = (1.0-m)*l/c;
float s0 = m+l0, s1 = m+c*l0;
float3 toeWeight = 1.0-smoothstep(0.0,m,x);
float3 shoulderWeight = step(s0,x);
float3 toe = m*pow(x/m,b);
float3 linearSection = m+c*(x-m);
float3 shoulder = 1.0-(1.0-s1)*exp(-c*max(x-s0,0.0)/(1.0-s1));
float3 y = toe*toeWeight + linearSection*(1.0-toeWeight-shoulderWeight) + shoulder*shoulderWeight;

float3 rgb = saturate(float3(dot(y, float3(1.604750,-.531080,-.073670)),
                             dot(y, float3(-.102080,1.108130,-.006050)),
                             dot(y, float3(-.003270,-.072760,1.076020))));
return lerp(12.92*rgb,1.055*pow(rgb,1.0/2.4)-.055,step(.0031308,rgb));
''')
    bindings = [('Scene', scene, 'Color'), ('Bloom', bloom, 'Color'),
                ('ExposureScale', eye, ''), ('Curve', curve, 'RGBA')]
    inputs = []
    for name, _, _ in bindings:
        entry = unreal.CustomInput()
        entry.set_editor_property('input_name', name)
        inputs.append(entry)
    resolve.set_editor_property('inputs', inputs)
    for name, source, output in bindings:
        link(source, output, resolve, name)
    if not EDIT.connect_material_property(resolve, '', unreal.MaterialProperty.MP_EMISSIVE_COLOR):
        raise RuntimeError('Could not connect source HDR resolve')
    EDIT.recompile_material(material)
    if not ASSETS.save_loaded_asset(material):
        raise RuntimeError('Could not save source HDR resolve')
    unreal.log('SOURCE_SUNNY_TONEMAP_READY')


if __name__ == '__main__':
    main()
