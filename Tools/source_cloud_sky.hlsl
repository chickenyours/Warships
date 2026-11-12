// Render the same density used by the solar projection, on sky pixels only.
// HG phase and the three scattering orders follow volumetrics_clouds_035.
struct FSourceCloudSky
{
    float ShellDistance(float3 Eye, float3 Ray, float Altitude)
    {
        const float Radius=6360000.0;
        float B=dot(Eye,Ray)+Radius*Ray.z;
        float C=dot(Eye,Eye)+2.0*Radius*(Eye.z-Altitude)-Altitude*Altitude;
        float Root=sqrt(max(0.0,B*B-C));
        return B>0.0 ? -C/max(B+Root,1.0) : Root-B;
    }

    float Phase(float Cosine, float Eccentricity)
    {
        float G2=Eccentricity*Eccentricity;
        return .07957747*(1.0-G2)/pow(max(.001,1.0+G2-2.0*Eccentricity*Cosine),1.5);
    }
};

float3 Ray=normalize(-ToEye);
if (Enabled<.5 || Ray.z<-.02)
    return 0.0;

FSourceCloudSky Trace;
float3 Eye=EyePosition*.01;
float Near=max(0.0,Trace.ShellDistance(Eye,Ray,Layer.x));
float Far=Trace.ShellDistance(Eye,Ray,Layer.x+Layer.y);
float Range=1.0-smoothstep(90000.0,180000.0,Near);
if (Far<=Near || Range<=.001)
    return 0.0;

float3 SunDirection=normalize(ToSun);
float Cosine=dot(Ray,SunDirection);
float3 Phase=0.0;
float EccentricityScale=1.0;
[unroll] for (int Order=0; Order<3; ++Order)
{
    Phase[Order]=lerp(Trace.Phase(Cosine,PhaseParams.x*EccentricityScale),
                     Trace.Phase(Cosine,-PhaseParams.y*EccentricityScale),PhaseParams.z);
    EccentricityScale*=MultipleScattering.z;
}

int Steps=(int)(MarchingSteps*(.75+.25*saturate(1.0-Ray.z)));
float Step=min(Far-Near,50000.0)/Steps;
uint2 Pixel=(uint2)Parameters.SvPosition.xy;
uint Frame=View.StateFrameIndexMod8;
float Jitter=RayJitter.Load(int4(Pixel&127u,Frame,0)).r;
float LightJitter=RayJitter.Load(int4((Pixel+uint2(31,79))&127u,Frame,0)).r;
float Transmittance=1.0;
float3 Scattered=0.0;
FSourceCloudDensity Cloud;
float3 Ambient=TextureCubeSampleLevel(CloudProbe,CloudProbeSampler,float3(0,1,0),5.0).rgb;
[loop] for (int Index=0; Index<Steps; ++Index)
{
    float Travel=Near+(Index+Jitter-.5)*Step;
    float3 Point=Eye+Ray*Travel;
    float Lod=log2(1.0+abs(Travel)/15000.0);
    float Density=Cloud.Evaluate(Point,Lod,Layer,Transform,Influence,NoiseScaleStrength,DensityParams,
        LayoutMap,LayoutMapSampler,ProfileMap,ProfileMapSampler,NoiseMap,NoiseMapSampler);
    if (Density<=1.e-7)
        continue;

    float LightStep=min(max(0.0,Trace.ShellDistance(Point,SunDirection,Layer.x+Layer.y)),MaxLightTrace)/4.0;
    float SunDepth=0.0;
    [loop] for (int LightIndex=0; LightIndex<4; ++LightIndex)
    {
        float3 Sample=Point+SunDirection*((LightIndex+LightJitter)*LightStep);
        SunDepth+=LightStep*Cloud.Evaluate(Sample,Lod,Layer,Transform,Influence,NoiseScaleStrength,DensityParams,
            LayoutMap,LayoutMapSampler,ProfileMap,ProfileMapSampler,NoiseMap,NoiseMapSampler);
    }

    float Scatter=0.0;
    float OrderGain=1.0;
    float OrderOcclusion=1.0;
    [unroll] for (int Order=0; Order<3; ++Order)
    {
        Scatter+=Phase[Order]*OrderGain*exp(-SunDepth*OrderOcclusion);
        OrderGain*=MultipleScattering.x;
        OrderOcclusion*=MultipleScattering.y;
    }
    float Segment=exp(-Density*Step);
    float3 Light=(Ambient*lerp(1.0,exp(-SunDepth),PhaseParams.w)+3.14159265*SunColor*Scatter)*Albedo;
    Scattered+=Transmittance*(1.0-Segment)*Light;
    Transmittance*=Segment;
    if (Transmittance<=.01)
        break;
}
return float4(Scattered*Range,(1.0-Transmittance)*Range);
