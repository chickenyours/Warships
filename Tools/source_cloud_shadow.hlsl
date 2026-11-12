// sea_019 and deferred_shadow_resolve_002. Both layers contain red-channel
// optical coverage. The profile's distances and texture transforms use BW.
if (Enabled<.5)
    return 1.0;

float2 NativeXY=float2(-P.y,P.x)/1500.0;
float2 Dx=ddx_coarse(NativeXY);
float2 Dy=ddy_coarse(NativeXY);
float2 CameraDelta=(View.xy-P.xy)/1500.0;
float DistanceWeight=1.0-saturate((dot(CameraDelta,CameraDelta)-Fade.x)/Fade.y);
float HeightWeight=1.0-saturate((View.z/1500.0-Fade.z)/Fade.w);
float Weight=DistanceWeight*HeightWeight;
if (View.z<0.0)
    Weight*=saturate(1.0+P.z/75.0);
float VolumeVisibility=1.0;
if (UseProjection>.5)
{
    // Trace from sea level. Move elevated receivers back down the sun ray
    // before sampling the world-space transmittance texture.
    float2 UV=(P.xy-ToSun.xy*(P.z/max(.05,ToSun.z)))/ProjectionWidth+.5;
    if (all(UV>0.0) && all(UV<1.0))
        VolumeVisibility=Texture2DSampleLevel(Projection,ProjectionSampler,UV,0).r;
    if (UseProjection>1.5)
        return lerp(1.0,VolumeVisibility,Weight);
}
float Alpha=0.0;
bool Dock=DockContrast>.5;
float4 Layer0=Dock ? DockLayer0 : SunnyLayer0;
float4 Layer1=Dock ? DockLayer1 : SunnyLayer1;
float4 Drift=Dock ? DockDrift : SunnyDrift;
float Clock=Time+TimeOffset;
if (Layer0.x>.001)
{
    float2 UV=NativeXY*Layer0.y+Layer0.zw+frac(Drift.xy*Clock);
    Alpha=Texture2DSampleGrad(Map0,Map0Sampler,UV,Dx*Layer0.y,Dy*Layer0.y).r*Layer0.x;
}
if (Layer1.x>.001)
{
    float2 UV=NativeXY*Layer1.y+Layer1.zw+frac(Drift.zw*Clock);
    float2 UVdx=Dx*Layer1.y, UVdy=Dy*Layer1.y;
    float Mask=Dock ? Texture2DSampleGrad(DockMap1,DockMap1Sampler,UV,UVdx,UVdy).r
                    : Texture2DSampleGrad(Map1,Map1Sampler,UV,UVdx,UVdy).r;
    Alpha+=Mask*Layer1.x;
}
return lerp(1.0,min(VolumeVisibility,1.0-saturate(Alpha)),Weight);
