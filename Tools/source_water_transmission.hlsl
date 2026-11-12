// sea_037:805-811, 1129-1177, 1203-1323. The opaque copy used by UE's
// desktop Single Layer Water supplies native t4/t13 equivalents in the same view.
float2 Dx1=WaveFootprint.xy/Lengths.y, Dy1=WaveFootprint.zw/Lengths.y;
float2 Dx2=WaveFootprint.xy/Lengths.z, Dy2=WaveFootprint.zw/Lengths.z;
float3 G1=Texture2DSampleGrad(Grad1,Grad0Sampler,WaveUV1,Dx1,Dy1).xyz;
float3 G2=Texture2DSampleGrad(Grad2,Grad2Sampler,WaveUV2,Dx2,Dy2).xyz;
float2 LongSlope=(G0.xy+G1.xy)*Amplitude;
float2 ShortSlope=G2.xy*max(Amplitude,VariationExtra.x);
float3 Local=0.0;
float2 LocalUV=(WaveP.xy-LocalDomainRelative.xy)/LocalDomainRelative.z+.5;
if (all(LocalUV>=0.0) && all(LocalUV<=1.0))
    Local=Texture2DSampleLevel(LocalField,LocalFieldSampler,LocalUV,0).rba;
float2 RefractionSlope=LongSlope+.35*ShortSlope-clamp(Local.yz,-.5,.5);
float Thickness=abs(OpaqueViewDepth-ViewDepth)*length(View.xyz-SurfaceP.xyz)/(max(1.0,ViewDepth)*1500.0);
float SelectedThickness=Thickness;

#if PIXELSHADER && IS_BASE_PASS && MATERIAL_SHADINGMODEL_SINGLELAYERWATER && !HIT_PROXY_SHADER && !SCENE_TEXTURES_DISABLED && !SINGLE_LAYER_WATER_MOBILE_SHADING && (SINGLE_LAYER_WATER_SHADING_QUALITY == SINGLE_LAYER_WATER_SHADING_QUALITY_FULL)
float4 UVBounds=SingleLayerWater.SceneWithoutSingleLayerWaterMinMaxUV;
float2 UV=clamp(Parameters.ViewBufferUV,UVBounds.xy,UVBounds.zw);
float3 WaterPosition=GetTranslatedWorldPosition(Parameters);
float BaseDepth=mul(float4(WaterPosition+float3(P.xy-SurfaceP.xy,0),1),ResolvedView.TranslatedWorldToClip).w;
float Distortion=saturate(25.0*Thickness*1500.0/max(BaseDepth,1.0));
// The native normal's horizontal components are (-UE.Y,UE.X). FFT
// gradients are stored as positive height derivatives, opposite the normal.
float2 NativeNormal=normalize(float3(RefractionSlope.y,-RefractionSlope.x,1)).xy;
float2 ViewToBuffer=ResolvedView.ViewSizeAndInvSize.xy*ResolvedView.BufferSizeAndInvSize.zw;
float2 ShiftedUV=clamp(UV+NativeNormal*(.3*RefractionDistortion*Distortion)*ViewToBuffer,UVBounds.xy,UVBounds.zw);
if (Distortion<=.003333) ShiftedUV=UV;

float DeviceZ=SingleLayerWater.SceneDepthWithoutSingleLayerWaterTexture.SampleLevel(View.SharedPointClampedSampler,ShiftedUV,0).r;
if (DeviceZ>1.e-9)
{
    float OpaqueDepth=ConvertFromDeviceZ(DeviceZ);
    float3 Behind=SvPositionToTranslatedWorld(float4(ShiftedUV*ResolvedView.BufferSizeAndInvSize.xy,DeviceZ,1.0));
    float Path=length(WaterPosition-Behind);
    float Keep=1.0;
    if (OpaqueDepth<ViewDepth)
    {
        ShiftedUV=UV;
        Path=Thickness*1500.0;
        Keep=1.0-saturate(2.0*Thickness-.2);
    }
    else SelectedThickness=Path/1500.0;
    if (Keep>=.001)
    {
        float3 Opaque=SingleLayerWater.SceneColorWithoutSingleLayerWaterTexture.SampleLevel(
            SingleLayerWaterSceneColorSampler,ShiftedUV,0).rgb;
        float SunPath=max(0.0,(WaterPosition.z-Behind.z)/max(L.z,1.e-4));
        Refracted=Keep*max(Opaque*(ResolvedView.OneOverPreExposure/RadianceUnits),.0001)
            *exp(-Absorption.rgb*(Path+SunPath));
    }
}
#endif

float VariationScale=VariationParams.w*.001/1500.0;
float2 VarDx=float2(-WaveFootprint.y,WaveFootprint.x)*VariationScale;
float2 VarDy=float2(-WaveFootprint.w,WaveFootprint.z)*VariationScale;
float GradientScale=1.0+2.0*saturate(1.818182*BinocularFactor-.727273);
float VariationG=Texture2DSampleGrad(VariationMap,VariationMapSampler,float2(-P.y,P.x)*VariationScale,
    VarDx*GradientScale,VarDy*GradientScale).g;
float SecondAmount=SecondaryTurbidity.a;
float SecondBlend=saturate((pow(max(0.0,VariationG),.3+.7*SecondAmount)+.4*SecondAmount-(1.0-SecondAmount))
    / max(1.e-6,SecondAmount));
float3 TurbidColor=lerp(Turbid.rgb,SecondaryTurbidity.rgb,SecondBlend);
TurbidColor=lerp(TurbidColor,.5*(Turbid.rgb+SecondaryTurbidity.rgb),
    step(1.e-6,SecondAmount)*saturate((Height-4.0)/36.0));
float FoamHistory=max(0.0,FoamState.w);
float Desaturation=max(0.0,min(1.0,2.0*pow(FoamHistory,TurbidityDesaturationPower))-saturate((Height-4.0)/14.0));
float3 Desaturated=lerp(max(Turbid.r,max(Turbid.g,Turbid.b)),Turbid.rgb,.3);
TurbidColor=lerp(TurbidColor,Desaturated,Desaturation);

float HeightBW=SurfaceP.z/1500.0;
float DepthTint=lerp(clamp(abs(HeightBW-.5),.3,1.0)*max(DirectVisibility,.6),.5,H);
float3 Nsmooth=lerp(N,normalize(float3(-G0.xy*Amplitude,1)),max(.5,SubsurfaceEnv.w));
float OneMinusViewZ2=max(1.0-V.z*V.z,0.0);
float CrestViewFade=SourceWaterLighting>.5 ? OneMinusViewZ2 : (1.0-saturate(abs(V.z)));
float Crest=saturate((Amplitude+clamp(4.0*Local.x,0.0,.5)-.1)/.6)*G0.w
    *max(HeightBW+1.0,0.0)*max(dot(V,Nsmooth),0.0)*OneMinusViewZ2*CrestViewFade
    *(200.0/(ReflectionDepth+200.0))*(1.0-saturate(Height/30.0));
float3 Subsurface=0.0;
if (Crest>=.001)
{
    float SunHeight=2.5*saturate((HeightBW-SubsurfaceSun.x)/max(.01,SubsurfaceSun.y-SubsurfaceSun.x));
    float EnvHeight=5.0*saturate((HeightBW-SubsurfaceEnv.x)/max(.01,SubsurfaceEnv.y-SubsurfaceEnv.x));
    float SunFacing=pow(saturate(dot(-L,V)),SubsurfaceSun.w);
    float BackFacing=pow(max(0.0,1.0-dot(L,Nsmooth)),.4);
    float3 EnvRay=refract(-V,Nsmooth,.750188);
    float3 EnvLight=TextureCubeSampleLevel(Probe,ProbeSampler,float3(-EnvRay.y,EnvRay.z,EnvRay.x),5.0).rgb;
    Subsurface=(DirectSun*SunHeight*SunFacing*BackFacing*SubsurfaceSun.z
        +EnvLight*EnvHeight*SubsurfaceEnv.z*(1.0-SunFacing))*SubsurfaceColor.rgb*Crest;
}
Body=(TurbidColor*DepthTint*Turbid.a+Subsurface)*UnderParams.w*smoothstep(0.0,.3,SelectedThickness);
