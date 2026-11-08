// Persistent FFT foam energy selects connected regions. Texture values reveal
// film, branching membranes and bubbles at different densities; no stamp cells.
float3 L=max(Lengths.xyz,1.0);
float2 DX=ddx(WaveP.xy), DY=ddy(WaveP.xy);
float2 Centre=.5/256.0;
float4 G0=Texture2DSampleGrad(Grad0,Grad0Sampler,WaveP.xy/L.x+WavePhase01.xy+Centre,DX/L.x,DY/L.x);
float4 G1=Texture2DSampleGrad(Grad1,Grad1Sampler,WaveP.xy/L.y+WavePhase01.zw+Centre,DX/L.y,DY/L.y);
float4 G2=Texture2DSampleGrad(Grad2,Grad2Sampler,WaveP.xy/L.z+WavePhase2.xy+Centre,DX/L.z,DY/L.z);
float J0=Texture2DSampleGrad(M0,M0Sampler,WaveP.xy/L.x+WavePhase01.xy+Centre,DX/L.x,DY/L.x).w;
float J1=Texture2DSampleGrad(M1,M1Sampler,WaveP.xy/L.y+WavePhase01.zw+Centre,DX/L.y,DY/L.y).w;
float J2=Texture2DSampleGrad(M2,M2Sampler,WaveP.xy/L.z+WavePhase2.xy+Centre,DX/L.z,DY/L.z).w;
float Weight=saturate(2.0*Amplitude);
float Energy=(G0.z+G1.z+G2.z)*Weight;
// Density is optical coverage of a fine foam film. Limit its range so a strong
// FFT crest reveals a web of membranes rather than filling every texel white.
float Density=.17*smoothstep(Ramp.x,Ramp.y,Energy*Ramp.z);
float SourceDensity=smoothstep(Profile.z,1.0,Energy);
float J=(J0+J1+J2)*Amplitude+20.0*(1.0-Weight);

// Retained source baseline, with original double-frequency coverage arithmetic.
float2 BW=float2(-P.y,P.x)/1500.0;
float2 LowUV=BW*(.5*Profile.y), HighUV=BW*(4.0*Profile.y);
// All these masks and Grad0 use trilinear/wrap filtering. Reuse its sampler
// to stay below SM5's sixteen-sampler limit without changing texture inputs.
float2 Low=Texture2DSampleGrad(LowMap,Grad0Sampler,LowUV,ddx(LowUV),ddy(LowUV)).rg;
float2 High=Texture2DSampleGrad(HighMap,Grad0Sampler,HighUV,ddx(HighUV),ddy(HighUV)).rg;
float2 Coarse=saturate(SourceDensity+Low-1.0);
float Source=8.0*dot(Coarse,Coarse)+4.0*saturate(SourceDensity+High.r-1.0);
float LowJ=1.0-smoothstep(-3.0,2.0,J);
Source=max(0.0,Source-.2*smoothstep(1.0,6.0,J))*(1.0+.8*LowJ);
Source+=High.r*LowJ*.75;
Source=saturate(Source*saturate(2.0*(High.g-(.3+.5*saturate(.25*J)))));

// Follow the same material coordinates as the displaced water mesh. A small
// long-wave slope distortion deforms detail continuously without a birth clock.
const float2 Axis=float2(.9063078,.4226183);
const float2 Cross=float2(-Axis.y,Axis.x);
float2 PatchUV=float2(P.x*.91-P.y*.41,P.x*.41+P.y*.91)/26000.0+float2(.17,.63);
float2 Patch=Texture2DSampleGrad(LowMap,Grad0Sampler,PatchUV,ddx(PatchUV),ddy(PatchUV)).rg;
float2 DetailP=P.xy+(G0.xy+G1.xy)*45.0+(Patch-.5)*850.0;
float2 UV=float2(dot(DetailP,Axis),dot(DetailP,Cross))/max(100.0,Detail.x);
float2 UX=ddx(UV), UY=ddy(UV);
float2 FineUV=UV*1.7;
float Fine=Texture2DSampleGrad(Film,Grad0Sampler,FineUV,UX*1.7*.7,UY*1.7*.7).r;
// The coarse branch gives longer membranes; fine detail resolves in close views.
float2 UV2=UV*.43+float2(.31,.73);
float Broad=Texture2DSampleGrad(Film,Grad0Sampler,UV2,UX*.43,UY*.43).r;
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
float Sea=saturate(lerp(Source,Layered,saturate(Style))*Detail.y*PatchGate);
float Distance=length(View.xyz-P.xyz);
float FarFade=1.0-smoothstep(180000.0,650000.0,Distance);
Sea*=Profile.w*FarFade;
float Coverage=saturate(1.0-(1.0-Sea)*(1.0-saturate(Wake*Profile.x)));

// Paired source normal, sampled with precisely the same material coordinates.
float2 N0=Texture2DSampleGrad(FilmNormal,Grad0Sampler,FineUV,UX*1.7*.7,UY*1.7*.7).rg*2.0-1.0;
float2 N1=Texture2DSampleGrad(FilmNormal,Grad0Sampler,UV2,UX*.43,UY*.43).rg*2.0-1.0;
float2 N=lerp(N0,N1,.27);
float2 MicroSlope=(Axis*N.x+Cross*N.y)*Detail.z*Coverage;
return float4(Coverage,MicroSlope,Energy);
