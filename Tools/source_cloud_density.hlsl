// Low-cloud density core from volumetrics_clouds_012. Coordinates are mapped
// to UE metres before this kernel. The profile's vertical axis runs top-down.
struct FSourceCloudDensity
{
    float Evaluate(float3 WorldM, float Lod, float4 Layer, float4 LayoutTransform, float4 Influence,
        float4 NoiseScaleStrength, float4 DensityParams, Texture2D LayoutMap, SamplerState LayoutSampler,
        Texture2D ProfileMap, SamplerState ProfileSampler, Texture3D NoiseMap, SamplerState NoiseSampler)
    {
        const float PlanetRadiusM=6360000.0;
        float2 Horizontal=float2(-WorldM.y,WorldM.x);
        float Altitude=WorldM.z+dot(Horizontal,Horizontal)/(2.0*PlanetRadiusM);
        float H=(Altitude-Layer.x)/Layer.y;
        if (H<=0.0 || H>=1.0)
            return 0.0;

        float2 Plane=Horizontal/Layer.z;
        float2 UV=float2(Plane.x*LayoutTransform.x+Plane.y*LayoutTransform.y,
                        -Plane.x*LayoutTransform.y+Plane.y*LayoutTransform.x)-LayoutTransform.zw;
        float3 Coverage=Texture2DSampleLevel(LayoutMap,LayoutSampler,UV,Lod).rgb;
        float3 Weighted=Coverage*Influence.rgb;
        float CoverageWeight=max(Weighted.r,max(Weighted.g,Weighted.b));
        if (CoverageWeight<=0.0)
            return 0.0;

        float Row=1.0-H;
        float3 Profile;
        Profile.r=Texture2DSampleLevel(ProfileMap,ProfileSampler,float2(Coverage.r,Row),Lod).r;
        Profile.g=Texture2DSampleLevel(ProfileMap,ProfileSampler,float2(Coverage.g,Row),Lod).g;
        Profile.b=Texture2DSampleLevel(ProfileMap,ProfileSampler,float2(Coverage.b,Row),Lod).b;
        Profile*=Influence.rgb;
        float Base=max(Profile.r,max(Profile.g,Profile.b))-.5;

        float3 LayoutPosition=float3(UV.x+.5,WorldM.z/Layer.z,UV.y+.5);
        float3 NoiseUV=LayoutPosition*NoiseScaleStrength.xyz;
        float Deform=saturate((.95*H+.05)*Influence.w);
        NoiseUV+=float3(Deform,4.0*(Deform-.5)*(Deform-.5),Deform)*DensityParams.z;
        float Noise=NoiseMap.SampleLevel(NoiseSampler,NoiseUV,0).g;
        float Density=Base+(Noise-DensityParams.x+Layer.w)*NoiseScaleStrength.w;
        return pow(saturate(Density*CoverageWeight*DensityParams.y),DensityParams.w);
    }
};
