float3 L=max(Lengths.xyz,1.0);
float2 DX=ddx(WarpP.xy), DY=ddy(WarpP.xy);
float2 U0=WaveUV0, U1=WaveUV1, U2=WaveUV2;
// sea_012 writes the coarse derivatives of the undisplaced water position
// into the prepass. sea_037 scales those same derivatives for each lookup.
float2 X0=SourceFidelity>.5 ? WaveFootprint.xy/L.x : ddx(U0);
float2 Y0=SourceFidelity>.5 ? WaveFootprint.zw/L.x : ddy(U0);
float2 X1=SourceFidelity>.5 ? WaveFootprint.xy/L.y : ddx(U1);
float2 Y1=SourceFidelity>.5 ? WaveFootprint.zw/L.y : ddy(U1);
float2 X2=SourceFidelity>.5 ? WaveFootprint.xy/L.z : ddx(U2);
float2 Y2=SourceFidelity>.5 ? WaveFootprint.zw/L.z : ddy(U2);
float2 A=Texture2DSampleGrad(Grad0,Grad0Sampler,U0,X0,Y0).xy;
float2 B=Texture2DSampleGrad(Grad1,Grad0Sampler,U1,X1,Y1).xy;
// sea_049 uses 2x anisotropy for the long/medium gradients, 4x for the
// short gradient, and a separate trilinear sampler for the moments.
float2 C=Texture2DSampleGrad(Grad2,Grad2Sampler,U2,X2,Y2).xy;
float3 SA=Texture2DSampleGrad(M0,M0Sampler,U0,X0,Y0).xyz;
float3 SB=Texture2DSampleGrad(M1,M0Sampler,U1,X1,Y1).xyz;
float3 SC=Texture2DSampleGrad(M2,M0Sampler,U2,X2,Y2).xyz;
float ShortAmplitude=max(Amplitude,Extra.x);
float2 Long0=A*Amplitude;
float2 Long1=B*Amplitude;
float2 Short=C*ShortAmplitude;
float2 LongSum=Long0+Long1;
float2 Mean=LongSum+Short;
float Footprint=saturate(200.0*max(length(X0),length(Y0)));
float2 FilteredVariance;
float CrossVariance=0.0;
CrossMoment=Mean.x*Mean.y;
if (SourceFidelity>.5)
{
    // sea_037: the local deformation changes the mean normal only. The
    // sampled second moment and its cross terms are from the three FFT bands.
    float2 LocalUV=(WaveP.xy-LocalDomainRelative.xy)/LocalDomainRelative.z+.5;
    if (all(LocalUV>=0.0) && all(LocalUV<=1.0))
    {
        float2 LocalNormal=Texture2DSampleLevel(LocalField,LocalFieldSampler,LocalUV,0).ba;
        Mean-=clamp(LocalNormal,-.5,.5);
    }
    float2 RawSecond=Amplitude*Amplitude*(SA.xy+SB.xy)+ShortAmplitude*ShortAmplitude*SC.xy
        +2.0*Long0*Long1+2.0*LongSum*Short;
    float RawCross=Amplitude*Amplitude*(SA.z+SB.z)+ShortAmplitude*ShortAmplitude*SC.z
        +dot(Long0,Long1.yx)+dot(LongSum,Short.yx);
    float2 Second=max(0.0,lerp(Mean*Mean,RawSecond,Footprint));
    CrossMoment=lerp(Mean.x*Mean.y,RawCross,Footprint);
    if (!any(DetailStrength.xyz>.001))
        return float4(Mean,Second);
    FilteredVariance=Second-Mean*Mean;
    CrossVariance=CrossMoment-Mean.x*Mean.y;
}
else
{
    float2 LongVariance=Amplitude*Amplitude*max(0.0,SA.xy-A*A+SB.xy-B*B);
    float2 ShortVariance=ShortAmplitude*ShortAmplitude*max(0.0,SC.xy-C*C);
    FilteredVariance=(LongVariance+ShortVariance)*Footprint;
}

// Independent asset-derived slope field, not a resampled clone of FFT band 2.
// Four phases at the larger scale and two at the small scale. All use the same
// material XY axes, so the two diagonal second moments remain valid.
float2 DMean=0, DVariance=0;
float Distance=length(View.xyz-P.xyz);
// Keep the asset-derived broad slopes into tactical zoom. The derivative
// sampling below still filters subpixel detail instead of aliasing it.
float2 Far=float2(1-smoothstep(300000.0,800000.0,Distance),
                  1-smoothstep(100000.0,650000.0,Distance));
[unroll] for(int I=0; I<6; ++I)
{
    float2 Offset,Velocity;
    float Scale,Weight;
    if(I==0){Offset=float2(.4181,.3548);Velocity=float2(.003,.002);Scale=2300;Weight=.25*DetailStrength.x*Far.x;}
    else if(I==1){Offset=float2(.864861,.148384);Velocity=float2(-.0017,.0031);Scale=2300;Weight=.25*DetailStrength.x*Far.x;}
    else if(I==2){Offset=float2(.651340,.751638);Velocity=float2(.0021,-.0026);Scale=2300;Weight=.25*DetailStrength.x*Far.x;}
    else if(I==3){Offset=float2(.095,.839);Velocity=float2(-.0025,-.0013);Scale=2300;Weight=.25*DetailStrength.x*Far.x;}
    else if(I==4){Offset=float2(.272,.618);Velocity=float2(.0085,-.005);Scale=790;Weight=.5*DetailStrength.y*Far.y;}
    else {Offset=float2(.739,.127);Velocity=float2(-.006,.009);Scale=790;Weight=.5*DetailStrength.y*Far.y;}
    float2 UV=P.xy/Scale+Offset+T*Velocity;
    float4 M=Texture2DSampleGrad(DetailMoments,Grad0Sampler,UV,ddx(UV),ddy(UV));
    DMean+=Weight*M.xy;
    DVariance+=Weight*Weight*max(0.0,M.zw-M.xy*M.xy);
}
Mean+=DMean;
// Visual-only short-ripple adapter. The shipped sea_037 pixel shader binds
// only the three FFT gradient/moment pairs, with no separate normal texture.
// Reuse band 2 at a smaller world footprint to expose dense surface facets;
// vertex displacement, CPU buoyancy and foam history keep the original 7 m
// source band. Swapping axes breaks exact spatial overlap without inventing
// a scrolling normal map. Explicit derivatives suppress distant aliasing.
if (DetailStrength.z>.001)
{
    float RippleFrequency=clamp(DetailStrength.w,1.0,3.0);
    float RippleGain=saturate(DetailStrength.z)*ShortAmplitude;
    // WavePhase2.zw is the camera origin wrapped by the shorter ripple period.
    // Keeping it separate from the source-band phase avoids a jump at each
    // 7 m patch boundary when RippleFrequency is noninteger. The animated
    // Grad2 content retains its original temporal evolution.
    float2 RippleUV=(WarpP.xy/L.z).yx*RippleFrequency
        +float2(WavePhase2.w,WavePhase2.z)+.5/256.0+float2(.37,.71);
    float2 RippleDx=(DX/L.z).yx*RippleFrequency;
    float2 RippleDy=(DY/L.z).yx*RippleFrequency;
    float2 RippleSlope=Texture2DSampleGrad(Grad2,Grad0Sampler,RippleUV,RippleDx,RippleDy).yx;
    float2 RippleMoment=Texture2DSampleGrad(M2,Grad0Sampler,RippleUV,RippleDx,RippleDy).yx;
    Mean+=RippleSlope*RippleGain;
    float2 RippleVariance=RippleGain*RippleGain*max(0.0,RippleMoment-RippleSlope*RippleSlope);
    FilteredVariance+=RippleVariance*Footprint;
}
CrossMoment=Mean.x*Mean.y+CrossVariance;
return float4(Mean,max(0.0,Mean*Mean+FilteredVariance+DVariance));
