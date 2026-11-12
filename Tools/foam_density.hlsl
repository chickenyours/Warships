// Persistent FFT foam energy selects connected regions. Texture values reveal
// film, branching membranes and bubbles at different densities; no stamp cells.
float3 L=max(Lengths.xyz,1.0);
// The source sea_037 samples warped coordinates with unwarped world-position
// derivatives for both persistent foam history and Jacobian moments.
float2 X0=SourceFidelity>.5 ? WaveFootprint.xy/L.x : ddx(WaveUV0);
float2 Y0=SourceFidelity>.5 ? WaveFootprint.zw/L.x : ddy(WaveUV0);
float2 X1=SourceFidelity>.5 ? WaveFootprint.xy/L.y : ddx(WaveUV1);
float2 Y1=SourceFidelity>.5 ? WaveFootprint.zw/L.y : ddy(WaveUV1);
float2 X2=SourceFidelity>.5 ? WaveFootprint.xy/L.z : ddx(WaveUV2);
float2 Y2=SourceFidelity>.5 ? WaveFootprint.zw/L.z : ddy(WaveUV2);
float4 G0=Texture2DSampleGrad(Grad0,Grad0Sampler,WaveUV0,X0,Y0);
float4 G1=Texture2DSampleGrad(Grad1,Grad0Sampler,WaveUV1,X1,Y1);
float4 G2=Texture2DSampleGrad(Grad2,Grad2Sampler,WaveUV2,X2,Y2);
float J0=Texture2DSampleGrad(M0,M0Sampler,WaveUV0,X0,Y0).w;
float J1=Texture2DSampleGrad(M1,M0Sampler,WaveUV1,X1,Y1).w;
float J2=Texture2DSampleGrad(M2,M0Sampler,WaveUV2,X2,Y2).w;
float Weight=saturate(2.0*Amplitude);
float Energy=(G0.z+G1.z+G2.z)*Weight;
RawFoam=0.0;

if (Style<.5)
{
    const float CentimetersPerBW=1500.0;
    float2 BW=float2(-P.y,P.x)/CentimetersPerBW;
    float2 FootprintX=float2(-WaveFootprint.y,WaveFootprint.x)/CentimetersPerBW;
    float2 FootprintY=float2(-WaveFootprint.w,WaveFootprint.z)/CentimetersPerBW;
    float LowScale=.5*Profile.y;
    float HighScale=4.0*Profile.y;

    // sea_037:861–870 uses the displaced surface ray and the weighted FFT
    // normal including local deformation. The shift only affects lookup UV.
    float3 ViewOffset=SurfacePosition.xyz-View.xyz;
    float RayLength=length(ViewOffset);
    float3 ViewRay=ViewOffset/max(RayLength,1.e-6);
    float3 SourceNormal=normalize(float3(-MeanSlope.xy,1.0));
    float Denom=dot(SourceNormal,ViewRay);
    Denom=abs(Denom)<1.e-6 ? (Denom<0.0 ? -1.e-6 : 1.e-6) : Denom;
    float2 HighUV=BW*HighScale-.01*float2(-ViewRay.y,ViewRay.x)/Denom;
    // The linear data masks share a trilinear wrap sampler on SM5.
    float2 Low=Texture2DSampleGrad(LowMap,Grad0Sampler,BW*LowScale,
        FootprintX*LowScale,FootprintY*LowScale).rg;
    float2 High=Texture2DSampleGrad(HighMap,Grad0Sampler,HighUV,
        FootprintX*HighScale,FootprintY*HighScale).rg;
    float SourceDensity=smoothstep(Profile.z,1.0,Energy);
    float2 Coarse=saturate(SourceDensity+Low-1.0);
    float SourceCore=8.0*dot(Coarse,Coarse)+4.0*saturate(SourceDensity+High.r-1.0);
    float J=(J0+J1+J2)*Amplitude+20.0*(1.0-Weight);
    float JHigh=smoothstep(1.0,6.0,J);
    float JLow=1.0-smoothstep(-3.0,2.0,J);
    float CrestCore=max(SourceCore-.2*JHigh,0.0)*(1.0+.8*JLow);

    // sea_037:887–943. Preserve the source value noise's global phase so the
    // modulation does not repeat with any of the foam or FFT textures.
    float2 NoiseUV=BW*.1;
    float2 Cell=floor(NoiseUV);
    float2 Fraction=frac(NoiseUV);
    float2 Blend=Fraction*Fraction*(3.0-2.0*Fraction);
    float Hash00=frac(sin(dot(Cell,float2(12.9898,78.233002)))*43758.546875);
    float Hash10=frac(sin(dot(Cell+float2(1,0),float2(12.9898,78.233002)))*43758.546875);
    float Hash01=frac(sin(dot(Cell+float2(0,1),float2(12.9898,78.233002)))*43758.546875);
    float Hash11=frac(sin(dot(Cell+float2(1,1),float2(12.9898,78.233002)))*43758.546875);
    float Noise=lerp(lerp(Hash00,Hash10,Blend.x),lerp(Hash01,Hash11,Blend.x),Blend.y);
    float NoiseSquared=Noise*Noise;
    float NoiseFourth=NoiseSquared*NoiseSquared;
    float CameraHeight=abs(View.z)/CentimetersPerBW;
    float WaveHats=High.r*JLow*FoamHats*lerp(1.0,NoiseFourth*SourceDensity,saturate(CameraHeight/11.0));
    float Crest=saturate((CrestCore+WaveHats)*saturate(2.0*(High.g-(.3+.5*saturate(.25*J)))));

    // sea_037:944–958 applies the same noise to the combined crest and hats.
    float DepthBW=ViewDepth/CentimetersPerBW;
    float NoiseMix=saturate(saturate((DepthBW-50.0)/70.0)+smoothstep(-5.0,30.0,CameraHeight));
    float WorldCameraMod=lerp(1.0,NoiseFourth,NoiseMix)*(1.0-saturate((CameraHeight-15.0)/135.0));
    Crest*=WorldCameraMod;

    // sea_037:959–990. The space map's green channel places terrain foam.
    // Its red channel is already included in the shared wave amplitude.
    float AmplitudeRamp=saturate(1.25*Amplitude-.125);
    float ShoreJ=1.0-smoothstep(-2.0,3.0,J);
    float BinocularRamp=saturate((BinocularFactor-.2)/.7);
    float ShoreFar=saturate((DepthBW-200.0*BinocularRamp-5.0)/25.0);
    float ShoreNear=1.0-ShoreFar;
    float CoastDetail=saturate(6.0*(Low.r+Low.g-1.1))*High.g
        *lerp(.2,1.0,AmplitudeRamp)*ShoreNear;
    CoastDetail+=High.g*Low.r*(saturate(8.0*(High.r-.1)+ShoreFar)*Low.g+.1);
    float CoastFoam=(High.r+Low.r*Low.g+8.0*ShoreJ)
        *saturate(5.0*(High.g-(.3+.3*ShoreNear)))*AmplitudeRamp;
    CoastFoam+=CoastDetail+10.0*High.r*ShoreJ;
    CoastFoam=saturate(CoastFoam*SpaceVariation.y*ShoreFadeFactor);
    Crest+=CoastFoam*(1.0-Crest);
    // sea_037:957–988 carries the wave-energy coverage separately from
    // the fine crest and wake masks for the submerged foam transmission.
    float UnderEnergy=lerp(Energy*WorldCameraMod,1.0,CoastFoam);

    // sea_037:991–1009. Wake already represents the decoded deformation
    // coverage 1-exp(sum(log(retention))) from the source particle stamps.
    float WakeMask=High.g-.4;
    WakeMask=saturate(4.0*WakeMask*WakeMask)*saturate((Low.g-.1)*4.0);
    WakeMask*=lerp(.15,1.0,AmplitudeRamp)*ShoreJ;
    WakeMask+=Profile.x*max(AmplitudeRamp,.15);
    float WakeCoverage=saturate(WakeMask*Wake);
    float Coverage=saturate((Crest+WakeCoverage-Crest*WakeCoverage)*Profile.w);
    RawFoam=Coverage;
    // Pixel depths are along the camera forward axis. The ray-length ratio
    // reconstructs the Euclidean thickness used by the original depth pass.
    float ThicknessBW=abs(SceneDepth-ViewDepth)*RayLength/(max(1.0,ViewDepth)*CentimetersPerBW);
    Coverage*=smoothstep(0.0,.2,ThicknessBW);
    return float4(saturate(Coverage*Detail.y),UnderEnergy,ThicknessBW,Energy);
}

// Density selects the fine film used by the Harbor style.
float Density=.17*smoothstep(Ramp.x,Ramp.y,Energy*Ramp.z);
// Follow the same material coordinates as the displaced water mesh. A small
// long-wave slope distortion deforms detail continuously without a birth clock.
const float2 Axis=float2(.9063078,.4226183);
const float2 Cross=float2(-Axis.y,Axis.x);
float2 PatchUV=float2(P.x*.91-P.y*.41,P.x*.41+P.y*.91)/26000.0+float2(.17,.63);
float2 Patch=Texture2DSampleGrad(LowMap,MaskSampler,PatchUV,ddx(PatchUV),ddy(PatchUV)).rg;
float2 DetailP=P.xy+(G0.xy+G1.xy)*45.0+(Patch-.5)*850.0;
float2 UV=float2(dot(DetailP,Axis),dot(DetailP,Cross))/max(100.0,Detail.x);
float2 UX=ddx(UV), UY=ddy(UV);
float2 FineUV=UV*1.7;
float Fine=Texture2DSampleGrad(Film,MaskSampler,FineUV,UX*1.7*.7,UY*1.7*.7).r;
// The coarse branch gives longer membranes; fine detail resolves in close views.
float2 UV2=UV*.43+float2(.31,.73);
float Broad=Texture2DSampleGrad(Film,MaskSampler,UV2,UX*.43,UY*.43).r;
// Reveal each scale before combining it. Averaging unrelated images first
// breaks an existing bright membrane wherever the other image has a dark pore.
float FineCover=saturate(Density*(Fine*10.0+2.0)-1.0);
float BroadCover=saturate(Density*(Broad*10.0+2.0)-1.0);
float Layered=1.0-(1.0-FineCover)*(1.0-BroadCover*.28);
// Preserve dim translucent films around the brighter membranes, not only edges.
float FilmBody=saturate(Density*(Fine*5.5+1.8)-.85)*.10;
Layered=saturate(Layered+FilmBody);
// Broad, rotated patches break the repeated film tile and leave open water.
float PatchGate=lerp(.38,1.0,smoothstep(.32,.78,Patch.x*.7+Patch.y*.3));
float Distance=length(View.xyz-P.xyz);
float FarFade=1.0-smoothstep(180000.0,650000.0,Distance);
float HarborSea=saturate(Layered*Detail.y*PatchGate*Profile.w*FarFade);
float Coverage=saturate(1.0-(1.0-HarborSea)*(1.0-saturate(Wake*Profile.x)));

// Paired source normal, sampled with precisely the same material coordinates.
float2 N0=Texture2DSampleGrad(FilmNormal,MaskSampler,FineUV,UX*1.7*.7,UY*1.7*.7).rg*2.0-1.0;
float2 N1=Texture2DSampleGrad(FilmNormal,MaskSampler,UV2,UX*.43,UY*.43).rg*2.0-1.0;
float2 N=lerp(N0,N1,.27);
float2 MicroSlope=(Axis*N.x+Cross*N.y)*Detail.z*Coverage;
return float4(Coverage,MicroSlope,Energy);
