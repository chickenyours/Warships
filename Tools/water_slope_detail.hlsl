float3 L=max(Lengths.xyz,1.0);
float2 DX=ddx(WaveP.xy), DY=ddy(WaveP.xy);
float2 U0=WaveP.xy/L.x+WavePhase01.xy+.5/256.0;
float2 U1=WaveP.xy/L.y+WavePhase01.zw+.5/256.0;
float2 U2=WaveP.xy/L.z+WavePhase2.xy+.5/256.0;
float Warp=Extra.z*saturate((length(View.xyz-P.xyz)/1500.0-8.0)/42.0);
U0+=Warp*float2(sin(U0.y*Extra.w),cos(U0.x*Extra.w));
U1+=Warp*float2(sin(U1.y*Extra.w),cos(U1.x*Extra.w));
U2+=Warp*float2(sin(U2.y*Extra.w),cos(U2.x*Extra.w));
float2 A=Texture2DSampleGrad(Grad0,Grad0Sampler,U0,DX/L.x,DY/L.x).xy;
float2 B=Texture2DSampleGrad(Grad1,Grad0Sampler,U1,DX/L.y,DY/L.y).xy;
float2 C=Texture2DSampleGrad(Grad2,Grad0Sampler,U2,DX/L.z,DY/L.z).xy;
float2 SA=Texture2DSampleGrad(M0,Grad0Sampler,U0,DX/L.x,DY/L.x).xy;
float2 SB=Texture2DSampleGrad(M1,Grad0Sampler,U1,DX/L.y,DY/L.y).xy;
float2 SC=Texture2DSampleGrad(M2,Grad0Sampler,U2,DX/L.z,DY/L.z).xy;
float ShortAmplitude=max(Amplitude,Extra.x);
float2 Mean=(A+B)*Amplitude+C*ShortAmplitude;
float2 Variance=Amplitude*Amplitude*max(0.0,SA+SB-A*A-B*B)
    +ShortAmplitude*ShortAmplitude*max(0.0,SC-C*C);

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
    float4 M=Texture2DSampleGrad(DetailMoments,Grad0Sampler,UV,DX/Scale,DY/Scale);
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
    float2 RippleUV=(WaveP.xy/L.z).yx*RippleFrequency
        +float2(WavePhase2.w,WavePhase2.z)+.5/256.0+float2(.37,.71);
    float2 RippleDx=(DX/L.z).yx*RippleFrequency;
    float2 RippleDy=(DY/L.z).yx*RippleFrequency;
    float2 RippleSlope=Texture2DSampleGrad(Grad2,Grad0Sampler,RippleUV,RippleDx,RippleDy).yx;
    float2 RippleMoment=Texture2DSampleGrad(M2,Grad0Sampler,RippleUV,RippleDx,RippleDy).yx;
    Mean+=RippleSlope*RippleGain;
    Variance+=RippleGain*RippleGain*max(0.0,RippleMoment-RippleSlope*RippleSlope);
}
float FFTBlend=saturate(200.0*max(length(DX/L.x),length(DY/L.x)));
return float4(Mean,Mean*Mean+Variance*FFTBlend+DVariance);
