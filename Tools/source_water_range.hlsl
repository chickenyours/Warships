// sea_049:1707–2110. Reconstruct the correlated nine-tap reflection
// footprint in native XZ, then project each ray into UE's mirrored view.
float SharpRange=140.0*(1.0-ReflectionRange.x);
float Sharpness=ReflectionRange.x*(1.0-smoothstep(0.0,1.0,(ReflectionDepth+SharpRange)/(50.0+SharpRange)));
float2 NativeMean=float2(Slope.y,-Slope.x)*lerp(VarianceScale,Sharpness,Sharpness);
float3 NativeSecond=float3(Second.y,Second.x,-CrossMoment)*(VarianceScale*VarianceScale);
float3 Covariance=max(NativeSecond-float3(NativeMean*NativeMean,NativeMean.x*NativeMean.y),float3(0,0,.001));
float2 SigmaSlope=sqrt(Covariance.xy);
float Correlation=Covariance.z/(SigmaSlope.x*SigmaSlope.y+.001);
float Residual=sqrt(max(1.0-Correlation*Correlation,.001));

float3 MeanRay=reflect(-V,N);
float PlaneDistance=dot(CaptureFar.xyz-ShadedP,CaptureForward.xyz);
float MeanDenom=dot(MeanRay,CaptureForward.xyz);
float3 MeanHit=ShadedP+MeanRay*(PlaneDistance/(abs(MeanDenom)>1.e-5 ? MeanDenom : 1.e-5));
MeanHit.z=max(MeanHit.z,CaptureParams.z);
float3 MeanOffset=MeanHit-CaptureOrigin.xyz;
float2 MeanNDC=float2(dot(MeanOffset,CaptureRight.xyz)*CaptureRight.w,-dot(MeanOffset,CaptureUp.xyz)*CaptureUp.w)
    / max(1.0,dot(MeanOffset,CaptureForward.xyz));
float2 CenterPixels=(MeanNDC*.5+.5)*CaptureSize.xy;
float ProjectedMip=VarianceScale*clamp(log2(max(1.e-8,max(length(ddx_coarse(CenterPixels)),length(ddy_coarse(CenterPixels))))),0,4);
float FootprintBase=PMREMWeight*(log2(max(1.e-8,.8*min(CaptureSize.x,CaptureSize.y)*max(SigmaSlope.x,SigmaSlope.y)))+.8);
// The source RT includes sky. UE keeps geometry coverage in a separate RT
// and fills its clear pixels from the authored probe at the matching footprint.
float SkyMipOffset=log2(256.0/max(1.0,CaptureUp.w*CaptureSize.y));
float3 SumRGB=0.0;
float SumWeight=0.0;
float SumCoverage=0.0;
[loop] for (uint Tap=0;Tap<9;++Tap)
{
    int X=int(Tap%3u)-1;
    int Y=int(Tap/3u)-1;
    float2 Z=.8*float2(X,Y);
    float2 NativeSlope=NativeMean+SigmaSlope*float2(Z.x,Correlation*Z.x+Residual*Z.y);
    float3 Facet=normalize(float3(NativeSlope.y,-NativeSlope.x,1));
    float NoV=max(.001,dot(Facet,V));
    float3 TapRay=reflect(-V,Facet);
    TapRay.z=max(0.0,TapRay.z);
    float3 SkyRay=normalize(TapRay+float3(0,0,1.e-6));
    float TapMip=max(ProjectedMip,FootprintBase+.499066*log2(4.0*NoV));
    float4 Scene=0.0;
    float Coverage=0.0;
    float TapDenom=dot(TapRay,CaptureForward.xyz);
    if (CaptureParams.x>.5 && abs(TapDenom)>1.e-5)
    {
        float3 Hit=ShadedP+TapRay*(PlaneDistance/TapDenom);
        Hit.z=max(Hit.z,CaptureParams.z);
        float3 Offset=Hit-CaptureOrigin.xyz;
        float Depth=dot(Offset,CaptureForward.xyz);
        if (Depth>1.0)
        {
            float2 UV=.5+.5*float2(dot(Offset,CaptureRight.xyz)*CaptureRight.w,
                                   -dot(Offset,CaptureUp.xyz)*CaptureUp.w)/Depth;
            SkyRay=normalize(Offset);
            if (all(UV>=0.0) && all(UV<=1.0))
            {
                Scene=Texture2DSampleLevel(Planar,PlanarSampler,UV,max(0.0,TapMip));
                Coverage=saturate(1.0-Scene.a);
            }
        }
    }
    float SkyMip=clamp(max(FootprintMip,TapMip+SkyMipOffset)+SourceReflectionMipBias,0,6);
    float3 Sky=SourceReflectionSkyReady>.5
        ? TextureCubeSampleLevel(LiveSkyCube,ProbeSampler,SkyRay,SkyMip).rgb/RadianceUnits
        : TextureCubeSampleLevel(EnvironmentProbe,ProbeSampler,float3(-SkyRay.y,SkyRay.z,SkyRay.x),SkyMip).rgb;
    float Kernel=(X!=0 && Y!=0) ? .527292 : (X!=0 || Y!=0) ? .726149 : 1.0;
    float Weight=NoV*Kernel;
    SumRGB+=Weight*(Scene.rgb/RadianceUnits+(1.0-Coverage)*Sky);
    SumWeight+=Weight;
    SumCoverage+=Coverage;
}
Environment=SumRGB/max(1.e-6,SumWeight);
CaptureCoverage=SumCoverage/9.0;
CaptureMix=1.0;
