#include "SourceWakeStamps.h"

#include "ShipSystems.h"
#include "Engine/Texture2D.h"
#include "Engine/World.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

namespace SourceWake
{
constexpr int32 PacketWidth = 5;
constexpr int32 PacketHeight = 192;
struct FScalar
{
    TArray<FVector2f> Points; // source order converted to (time,value)
    int32 Parameter = 1; // 1=particle age, 5=particle index
    int32 Sampling = 2; // 0=loop, 1=ping-pong, 2=once
    float At(float Time) const
    {
        if (Points.IsEmpty()) return 1.f;
        const float End = Points.Last().X;
        if (End > 0.f && Sampling != 2)
        {
            Time = FMath::Fmod(FMath::Max(0.f,Time), End*(Sampling==1 ? 2.f : 1.f));
            if (Time > End) Time=2.f*End-Time;
        }
        if (Time <= Points[0].X) return Points[0].Y;
        for (int32 I=1; I<Points.Num(); ++I)
            if (Time <= Points[I].X)
                return FMath::Lerp(Points[I-1].Y, Points[I].Y,
                    FMath::Clamp((Time-Points[I-1].X)/FMath::Max(.000001f,Points[I].X-Points[I-1].X),0.f,1.f));
        return Points.Last().Y;
    }
    float Evaluate(float Age,int32 Index) const { return At(Parameter==5 ? float(Index) : Age); }
};
struct FTintKey { float Time; FLinearColor Color; };
struct FIntensity { int32 Channel; FScalar Curve; TArray<int32> Flags; };
struct FLayer
{
    const TCHAR* Name=TEXT("");
    bool bBow=true;
    int32 Atlas=1;
    float Rate=1, MaxAge=1, SizeMin=1, SizeMax=1, ScaleX=1;
    float AgeScaleMin=1, AgeScaleMax=1, AuxScale=1, AuxScaleMax=0, Yaw=0, YawRange=0;
    float TilingU=1,TilingV=1,InheritVelocity=1,StreamHalfLife=1;
    bool FlipU=false,FlipV=false,bHasStream=false,bHasDamping=false;
    // All seven selected source renderers set velocityOriented=true.
    bool bVelocityOriented=true;
    FVector Origin=FVector::ZeroVector, Difference=FVector::ZeroVector, Stream=FVector::ZeroVector;
    TOptional<FVector> PropellerAnchor;
    int32 Group() const { return bBow ? 0 : PropellerAnchor.IsSet() ? 2 : 1; }
    FVector2f Center=FVector2f::ZeroVector;
    TArray<FScalar> SizeCurves, XCurves;
    FScalar Damping;
    TArray<FTintKey> Tint;
    TArray<FIntensity> Intensities;
    FLinearColor ColorAt(float Age) const
    {
        if (Tint.IsEmpty()) return FLinearColor::White;
        if (Age<=Tint[0].Time) return Tint[0].Color;
        for(int32 I=1;I<Tint.Num();++I) if(Age<=Tint[I].Time)
        {
            const float T=FMath::Clamp((Age-Tint[I-1].Time)/FMath::Max(.000001f,Tint[I].Time-Tint[I-1].Time),0.f,1.f);
            return Tint[I-1].Color+(Tint[I].Color-Tint[I-1].Color)*T;
        }
        return Tint.Last().Color;
    }
};
struct FStamp
{
    FVector2D Position=FVector2D::ZeroVector,InitialVelocity=FVector2D::ZeroVector,StreamVelocity=FVector2D::ZeroVector;
    float Elapsed=0,Size=1,AgeScale=1,AuxScale=1,Yaw=0;
    int32 Layer=0,Frame=0,Index=0;
    float Modifiers[26];
};
FVector SourceVector(const FVector& V,float Units) { return FVector(V.Z,-V.X,V.Y)*Units; }

TArray<FLayer> BuildLayers()
{
    TArray<FLayer> Layers;
    {
        // assets.bin system 0x943a61a: foam_waves_start_R_long
        FLayer L;
        L.Name=TEXT("foam_waves_start_R_long"); L.bBow=true; L.Atlas=2;
        L.Rate=4.5f; L.MaxAge=3.79999995f; L.SizeMin=0.699999988f; L.SizeMax=0.699999988f; L.ScaleX=0.850000024f;
        L.AgeScaleMin=0.5f; L.AgeScaleMax=0.550000012f; L.AuxScale=1.f;
        L.Yaw=0.f; L.YawRange=24.9981491f; L.TilingU=2.f; L.TilingV=2.f;
        L.Center=FVector2f(0.f,0.400000006f); L.InheritVelocity=1.f;
        L.Origin=FVector(0.f,0.f,-0.349999994f); L.Difference=FVector(0.f,0.f,0.f); L.FlipU=true; L.FlipV=false;
        L.SizeCurves.Add(FScalar{{{0.f,0.121600002f},{0.166999996f,0.216000006f},{0.339700013f,0.324299991f},{0.518899977f,0.49000001f},{0.761399984f,0.722199976f},{1.01139998f,0.883899987f},{1.27649999f,1.f},{1.5f,1.f}},1,2});
        L.XCurves.Add(FScalar{{{0.f,1.f}},1,2});
        L.Tint={{0.f,FLinearColor(0.f,1.f,0.f,0.f)},{0.2949f,FLinearColor(0.150000006f,1.f,0.949999988f,0.949999988f)},{1.3391f,FLinearColor(0.100000001f,1.f,0.949999988f,0.949999988f)},{3.29999995f,FLinearColor(0.f,0.f,0.f,0.f)}};
        L.bHasDamping=true; L.Damping=FScalar{{{0.f,1.f},{1.f,0.0199999996f}},1,2};
        L.bHasStream=true; L.Stream=FVector(1.29999995f,0.f,0.f); L.StreamHalfLife=1.f;
        L.SizeCurves.Add(FScalar{{{0.f,0.699999988f},{2.35039997f,1.5f},{5.f,0.699999988f}},5,0});
        L.XCurves.Add(FScalar{{{0.f,1.f}},1,2});
        L.Intensities.Add({0,FScalar{{{0.f,2.5f},{5.f,1.f},{10.f,1.f}},1,2},{14}});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{1.30560005f,0.302300006f},{1.72220004f,0.5f},{2.47219992f,0.651199996f},{3.94440007f,0.744199991f},{5.6111002f,0.883700013f},{8.02779961f,0.953499973f},{10.f,1.f}},1,2},{19}});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{1.20000005f,0.f},{5.f,1.f},{5.55560017f,1.13020003f},{6.25f,1.20000005f},{10.f,1.20000005f}},1,2},{2,21}});
        L.Intensities.Add({0,FScalar{{{0.f,0.100000001f},{1.f,0.600000024f},{5.f,1.f},{5.6111002f,1.10230005f},{6.25f,1.20000005f},{10.f,1.20000005f}},1,2},{23}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{3.25f,1.51160002f},{5.25f,1.72090006f},{7.97219992f,1.95350003f},{10.f,2.f}},1,2},{14}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{10.f,1.29999995f}},1,2},{23}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{1.5f,1.f},{10.f,0.697700024f}},1,2},{19}});
        L.Intensities.Add({3,FScalar{{{0.f,0.330000013f},{2.5f,0.649999976f},{6.f,0.850000024f},{10.f,1.f}},1,2},{8}});
        L.Intensities.Add({3,FScalar{{{0.f,3.f},{2.5f,2.f},{7.5f,1.39999998f},{10.f,1.f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.300000012f},{10.f,2.5f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.800000012f},{1.13890004f,1.19299996f},{2.83330011f,1.4023f},{5.25f,1.48599994f},{10.f,1.79999995f}},1,2},{23}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{10.f,1.5f}},1,2},{8}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{1.97220004f,0.860499978f},{4.30560017f,0.720899999f},{6.8888998f,0.639500022f},{10.f,0.660000026f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,2.70000005f},{1.38890004f,2.60579991f},{2.27780008f,2.38599992f},{2.88890004f,1.94649994f},{3.5f,1.35000002f},{4.25f,1.07500005f},{5.f,1.f},{5.72200012f,1.07500005f},{6.5f,1.35000002f},{10.f,1.35000002f}},1,2},{8}});
        L.Intensities.Add({5,FScalar{{{0.f,0.370000005f},{1.29999995f,0.38499999f},{2.20000005f,0.419999987f},{2.79999995f,0.50999999f},{3.5f,0.74000001f},{4.25f,0.930000007f},{5.f,1.f},{10.f,1.f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,1.5f},{1.58329999f,1.43019998f},{2.80559993f,1.32560003f},{3.88890004f,1.16859996f},{5.f,1.f},{10.f,1.f}},1,2},{23}});
        Layers.Add(MoveTemp(L));
    }
    {
        // assets.bin system 0x943a7e2: foam_wave_far_R_midl_0
        FLayer L;
        L.Name=TEXT("foam_wave_far_R_midl_0"); L.bBow=true; L.Atlas=1;
        L.Rate=3.5f; L.MaxAge=3.20000005f; L.SizeMin=0.5f; L.SizeMax=0.699999988f; L.ScaleX=1.5f;
        L.AgeScaleMin=0.5f; L.AgeScaleMax=0.550000012f; L.AuxScale=0.550000012f;
        L.Yaw=125.002202f; L.YawRange=24.9981491f; L.TilingU=2.f; L.TilingV=2.f;
        L.Center=FVector2f(0.f,0.400000006f); L.InheritVelocity=1.f;
        L.Origin=FVector(0.f,0.f,-0.379999995f); L.Difference=FVector(0.f,0.f,0.0299999993f); L.FlipU=true; L.FlipV=true;
        L.SizeCurves.Add(FScalar{{{0.f,0.f},{0.341899991f,0.316199988f},{1.47010005f,0.88380003f},{1.89699996f,1.f},{2.30769992f,1.08650005f},{2.78600001f,1.12699997f},{4.f,1.20000005f}},1,2});
        L.XCurves.Add(FScalar{{{0.f,1.f},{0.613499999f,1.f},{1.02960002f,0.953000009f},{1.375f,0.851400018f},{1.64999998f,0.75f}},1,2});
        L.Tint={{0.f,FLinearColor(0.f,1.f,0.f,0.f)},{0.0386000015f,FLinearColor(0.f,1.f,0.899999976f,0.899999976f)},{0.819400012f,FLinearColor(0.f,1.f,0.899999976f,0.899999976f)},{2.1256001f,FLinearColor(0.f,0.800000012f,0.699999988f,0.699999988f)},{3.20000005f,FLinearColor(0.f,0.f,0.f,0.f)}};
        L.bHasStream=true; L.Stream=FVector(0.660000026f,0.f,0.f); L.StreamHalfLife=1.f;
        L.bHasDamping=true; L.Damping=FScalar{{{0.f,1.f},{1.f,0.0199999996f}},1,2};
        L.SizeCurves.Add(FScalar{{{0.f,0.75f},{3.29060006f,1.5f},{7.f,0.75f}},5,0});
        L.XCurves.Add(FScalar{{{0.f,1.f}},1,2});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{1.f,0.f},{1.66670001f,0.337199986f},{2.33330011f,0.546500027f},{3.05559993f,0.662800014f},{3.94440007f,0.744199991f},{5.6111002f,0.883700013f},{8.02779961f,0.953499973f},{10.f,1.f}},1,2},{19}});
        L.Intensities.Add({0,FScalar{{{0.f,0.543500006f},{5.f,1.f},{5.6111002f,1.14830005f},{6.25f,1.25f},{10.f,1.25f}},1,2},{23}});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{5.f,1.f},{5.55560017f,1.13020003f},{6.25f,1.20000005f},{10.f,1.20000005f}},1,2},{2,21}});
        L.Intensities.Add({0,FScalar{{{0.f,2.5f},{5.f,1.f},{10.f,1.f}},1,2},{14}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{3.22219992f,1.54359996f},{5.30560017f,1.85759997f},{8.08329964f,2.14529991f},{10.f,2.25f}},1,2},{14}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{10.f,1.29999995f}},1,2},{23}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{1.5f,1.f},{10.f,0.697700024f}},1,2},{19}});
        L.Intensities.Add({3,FScalar{{{0.f,0.330000013f},{2.5f,0.649999976f},{6.f,0.850000024f},{10.f,1.f}},1,2},{8}});
        L.Intensities.Add({3,FScalar{{{0.f,3.f},{2.5f,2.f},{7.5f,1.39999998f},{10.f,1.f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.899999976f},{10.f,3.f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.800000012f},{1.13890004f,1.19299996f},{2.83330011f,1.4023f},{5.25f,1.48599994f},{10.f,1.79999995f}},1,2},{23}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{10.f,1.5f}},1,2},{8}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{1.80560005f,0.895299971f},{4.44439983f,0.755800009f},{7.08330011f,0.697700024f},{10.f,0.660000026f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,2.70000005f},{1.38890004f,2.60579991f},{2.27780008f,2.38599992f},{2.88890004f,1.94649994f},{3.5f,1.35000002f},{4.25f,1.07500005f},{5.f,1.f},{5.72200012f,1.07500005f},{6.5f,1.35000002f},{10.f,1.35000002f}},1,2},{8}});
        L.Intensities.Add({5,FScalar{{{0.f,0.370000005f},{1.29999995f,0.38499999f},{2.20000005f,0.419999987f},{2.79999995f,0.50999999f},{3.5f,0.74000001f},{4.25f,0.930000007f},{5.f,1.f},{10.f,1.f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,1.5f},{1.58329999f,1.43019998f},{2.80559993f,1.32560003f},{3.88890004f,1.16859996f},{5.f,1.f},{10.f,1.f}},1,2},{23}});
        Layers.Add(MoveTemp(L));
    }
    {
        // assets.bin system 0x943a9aa: foam_wave_far_R_midl
        FLayer L;
        L.Name=TEXT("foam_wave_far_R_midl"); L.bBow=true; L.Atlas=1;
        L.Rate=4.5f; L.MaxAge=3.20000005f; L.SizeMin=0.5f; L.SizeMax=0.699999988f; L.ScaleX=1.25f;
        L.AgeScaleMin=0.5f; L.AgeScaleMax=0.550000012f; L.AuxScale=0.800000012f;
        L.Yaw=125.002202f; L.YawRange=24.9981491f; L.TilingU=2.f; L.TilingV=2.f;
        L.Center=FVector2f(0.f,0.400000006f); L.InheritVelocity=1.f;
        L.Origin=FVector(0.f,0.f,-0.379999995f); L.Difference=FVector(0.f,0.f,0.0299999993f); L.FlipU=true; L.FlipV=true;
        L.SizeCurves.Add(FScalar{{{0.f,0.f},{0.256399989f,0.291900009f},{1.47010005f,0.88380003f},{1.89699996f,1.f},{2.30769992f,1.08650005f},{2.78600001f,1.12699997f},{4.f,1.20000005f}},1,2});
        L.XCurves.Add(FScalar{{{0.f,1.f},{0.613499999f,1.f},{1.02960002f,0.953000009f},{1.375f,0.851400018f},{1.64999998f,0.75f}},1,2});
        L.Tint={{0.f,FLinearColor(0.f,1.f,0.f,0.f)},{0.0386000015f,FLinearColor(0.f,1.f,0.899999976f,0.899999976f)},{0.819400012f,FLinearColor(0.f,1.f,0.899999976f,0.899999976f)},{2.1256001f,FLinearColor(0.f,0.800000012f,0.699999988f,0.699999988f)},{3.20000005f,FLinearColor(0.f,0.f,0.f,0.f)}};
        L.bHasStream=true; L.Stream=FVector(1.10000002f,0.f,0.f); L.StreamHalfLife=1.f;
        L.bHasDamping=true; L.Damping=FScalar{{{0.f,1.f},{1.f,0.0199999996f}},1,2};
        L.SizeCurves.Add(FScalar{{{0.f,0.75f},{3.29060006f,1.5f},{7.f,0.75f}},5,0});
        L.XCurves.Add(FScalar{{{0.f,1.f}},1,2});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{1.30560005f,0.302300006f},{1.72220004f,0.5f},{2.47219992f,0.651199996f},{3.94440007f,0.744199991f},{5.6111002f,0.883700013f},{8.02779961f,0.953499973f},{10.f,1.f}},1,2},{19}});
        L.Intensities.Add({0,FScalar{{{0.f,0.100000001f},{1.f,0.5f},{5.f,1.f},{5.6111002f,1.14830005f},{6.25f,1.25f},{10.f,1.25f}},1,2},{23}});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{5.f,1.f},{5.55560017f,1.13020003f},{6.25f,1.20000005f},{10.f,1.20000005f}},1,2},{2,21}});
        L.Intensities.Add({0,FScalar{{{0.f,2.5f},{5.f,1.f},{10.f,1.f}},1,2},{14}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{3.22219992f,1.54359996f},{5.30560017f,1.85759997f},{8.08329964f,2.14529991f},{10.f,2.25f}},1,2},{14}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{10.f,1.29999995f}},1,2},{23}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{1.5f,1.f},{10.f,0.697700024f}},1,2},{19}});
        L.Intensities.Add({3,FScalar{{{0.f,0.330000013f},{2.5f,0.649999976f},{6.f,0.850000024f},{10.f,1.f}},1,2},{8}});
        L.Intensities.Add({3,FScalar{{{0.f,3.f},{2.5f,2.f},{7.5f,1.39999998f},{10.f,1.f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.600000024f},{10.f,3.f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.800000012f},{1.13890004f,1.19299996f},{2.83330011f,1.4023f},{5.25f,1.48599994f},{10.f,1.79999995f}},1,2},{23}});
        L.Intensities.Add({4,FScalar{{{0.f,0.75f},{10.f,1.5f}},1,2},{8}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{1.80560005f,0.895299971f},{4.44439983f,0.755800009f},{7.08330011f,0.697700024f},{10.f,0.660000026f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,2.70000005f},{1.38890004f,2.60579991f},{2.27780008f,2.38599992f},{2.88890004f,1.94649994f},{3.5f,1.35000002f},{4.25f,1.07500005f},{5.f,1.f},{5.72200012f,1.07500005f},{6.5f,1.35000002f},{10.f,1.35000002f}},1,2},{8}});
        L.Intensities.Add({5,FScalar{{{0.f,0.370000005f},{1.29999995f,0.38499999f},{2.20000005f,0.419999987f},{2.79999995f,0.50999999f},{3.5f,0.74000001f},{4.25f,0.930000007f},{5.f,1.f},{10.f,1.f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,1.5f},{1.58329999f,1.43019998f},{2.80559993f,1.32560003f},{3.88890004f,1.16859996f},{5.f,1.f},{10.f,1.f}},1,2},{23}});
        Layers.Add(MoveTemp(L));
    }
    {
        // assets.bin system 0x943af02: foam_waves_start_L_long
        FLayer L;
        L.Name=TEXT("foam_waves_start_L_long"); L.bBow=true; L.Atlas=2;
        L.Rate=4.5f; L.MaxAge=3.79999995f; L.SizeMin=0.699999988f; L.SizeMax=0.699999988f; L.ScaleX=0.850000024f;
        L.AgeScaleMin=0.5f; L.AgeScaleMax=0.550000012f; L.AuxScale=1.f;
        L.Yaw=0.f; L.YawRange=24.9981491f; L.TilingU=2.f; L.TilingV=2.f;
        L.Center=FVector2f(0.f,0.400000006f); L.InheritVelocity=1.f;
        L.Origin=FVector(0.f,0.f,-0.349999994f); L.Difference=FVector(0.f,0.f,0.f); L.FlipU=false; L.FlipV=false;
        L.SizeCurves.Add(FScalar{{{0.f,0.155399993f},{0.166999996f,0.216000006f},{0.339700013f,0.324299991f},{0.518899977f,0.49000001f},{0.761399984f,0.722199976f},{1.01139998f,0.883899987f},{1.26300001f,0.986000001f},{1.5f,1.f}},1,2});
        L.XCurves.Add(FScalar{{{0.f,1.f}},1,2});
        L.Tint={{0.f,FLinearColor(0.f,1.f,0.f,0.f)},{0.334800005f,FLinearColor(0.150000006f,1.f,0.949999988f,0.949999988f)},{1.3391f,FLinearColor(0.100000001f,1.f,0.949999988f,0.949999988f)},{3.29999995f,FLinearColor(0.f,0.f,0.f,0.f)}};
        L.bHasDamping=true; L.Damping=FScalar{{{0.f,1.f},{1.f,0.0199999996f}},1,2};
        L.bHasStream=true; L.Stream=FVector(-1.39999998f,0.f,0.f); L.StreamHalfLife=1.f;
        L.SizeCurves.Add(FScalar{{{0.f,0.699999988f},{2.35039997f,1.5f},{5.f,0.699999988f}},5,0});
        L.XCurves.Add(FScalar{{{0.f,1.f}},1,2});
        L.Intensities.Add({0,FScalar{{{0.f,2.5f},{5.f,1.f},{10.f,1.f}},1,2},{14}});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{1.30560005f,0.302300006f},{1.72220004f,0.5f},{2.47219992f,0.651199996f},{3.94440007f,0.744199991f},{5.6111002f,0.883700013f},{8.02779961f,0.953499973f},{10.f,1.f}},1,2},{19}});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{1.20000005f,0.f},{5.f,1.f},{5.55560017f,1.13020003f},{6.25f,1.20000005f},{10.f,1.20000005f}},1,2},{2,21}});
        L.Intensities.Add({0,FScalar{{{0.f,0.100000001f},{1.f,0.600000024f},{5.f,1.f},{5.6111002f,1.10230005f},{6.25f,1.20000005f},{10.f,1.20000005f}},1,2},{23}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{3.25f,1.51160002f},{5.25f,1.72090006f},{7.97219992f,1.95350003f},{10.f,2.f}},1,2},{14}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{10.f,1.29999995f}},1,2},{23}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{1.5f,1.f},{10.f,0.697700024f}},1,2},{19}});
        L.Intensities.Add({3,FScalar{{{0.f,0.330000013f},{2.5f,0.649999976f},{6.f,0.850000024f},{10.f,1.f}},1,2},{8}});
        L.Intensities.Add({3,FScalar{{{0.f,3.f},{2.5f,2.f},{7.5f,1.39999998f},{10.f,1.f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.300000012f},{10.f,2.5f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.800000012f},{1.13890004f,1.19299996f},{2.83330011f,1.4023f},{5.25f,1.48599994f},{10.f,1.79999995f}},1,2},{23}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{10.f,1.5f}},1,2},{8}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{1.80560005f,0.895299971f},{4.44439983f,0.755800009f},{7.08330011f,0.697700024f},{10.f,0.660000026f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,1.35000002f},{3.5f,1.35000002f},{4.25f,1.07500005f},{5.f,1.f},{5.75f,1.07500005f},{6.5f,1.35000002f},{7.05560017f,1.97790003f},{7.66669989f,2.38599992f},{8.55560017f,2.60579991f},{10.f,2.70000005f}},1,2},{8}});
        L.Intensities.Add({5,FScalar{{{0.f,1.f},{5.f,1.f},{5.75f,0.930000007f},{6.5f,0.74000001f},{7.05000019f,0.50999999f},{7.5999999f,0.419999987f},{8.55000019f,0.38499999f},{10.f,0.370000005f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,1.f},{5.f,1.f},{5.8888998f,1.18599999f},{7.08330011f,1.32560003f},{8.30560017f,1.41279995f},{10.f,1.5f}},1,2},{23}});
        Layers.Add(MoveTemp(L));
    }
    {
        // assets.bin system 0x943b0ca: foam_wave_far_L_midl_0
        FLayer L;
        L.Name=TEXT("foam_wave_far_L_midl_0"); L.bBow=true; L.Atlas=1;
        L.Rate=3.5f; L.MaxAge=3.20000005f; L.SizeMin=0.5f; L.SizeMax=0.699999988f; L.ScaleX=1.5f;
        L.AgeScaleMin=0.5f; L.AgeScaleMax=0.550000012f; L.AuxScale=0.550000012f;
        L.Yaw=-125.002202f; L.YawRange=24.9981491f; L.TilingU=2.f; L.TilingV=2.f;
        L.Center=FVector2f(0.f,0.400000006f); L.InheritVelocity=1.f;
        L.Origin=FVector(0.f,0.f,-0.379999995f); L.Difference=FVector(0.f,0.f,0.0299999993f); L.FlipU=false; L.FlipV=true;
        L.SizeCurves.Add(FScalar{{{0.f,0.f},{0.341899991f,0.316199988f},{1.47010005f,0.88380003f},{1.89699996f,1.f},{2.30769992f,1.08650005f},{2.78600001f,1.12699997f},{4.f,1.20000005f}},1,2});
        L.XCurves.Add(FScalar{{{0.f,1.f},{0.613499999f,1.f},{1.02960002f,0.953000009f},{1.375f,0.851400018f},{1.64999998f,0.75f}},1,2});
        L.Tint={{0.f,FLinearColor(0.f,1.f,0.f,0.f)},{0.0386000015f,FLinearColor(0.f,1.f,0.899999976f,0.899999976f)},{0.819400012f,FLinearColor(0.f,1.f,0.899999976f,0.899999976f)},{2.1256001f,FLinearColor(0.f,0.800000012f,0.699999988f,0.699999988f)},{3.20000005f,FLinearColor(0.f,0.f,0.f,0.f)}};
        L.bHasStream=true; L.Stream=FVector(-0.660000026f,0.f,0.f); L.StreamHalfLife=1.f;
        L.bHasDamping=true; L.Damping=FScalar{{{0.f,1.f},{1.f,0.0199999996f}},1,2};
        L.SizeCurves.Add(FScalar{{{0.f,0.75f},{3.29060006f,1.5f},{7.f,0.75f}},5,0});
        L.XCurves.Add(FScalar{{{0.f,1.f}},1,2});
        L.Intensities.Add({0,FScalar{{{0.f,2.5f},{5.f,1.f},{10.f,1.f}},1,2},{14}});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{1.f,0.f},{1.66670001f,0.337199986f},{2.33330011f,0.546500027f},{3.05559993f,0.662800014f},{3.94440007f,0.744199991f},{5.6111002f,0.883700013f},{8.02779961f,0.953499973f},{10.f,1.f}},1,2},{19}});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{5.f,1.f},{5.55560017f,1.13020003f},{6.25f,1.20000005f},{10.f,1.20000005f}},1,2},{2,21}});
        L.Intensities.Add({0,FScalar{{{0.f,0.543500006f},{5.f,1.f},{5.6111002f,1.14830005f},{6.25f,1.25f},{10.f,1.25f}},1,2},{23}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{3.22219992f,1.54359996f},{5.30560017f,1.85759997f},{8.08329964f,2.14529991f},{10.f,2.25f}},1,2},{14}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{10.f,1.29999995f}},1,2},{23}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{1.5f,1.f},{10.f,0.697700024f}},1,2},{19}});
        L.Intensities.Add({3,FScalar{{{0.f,0.330000013f},{2.5f,0.649999976f},{6.f,0.850000024f},{10.f,1.f}},1,2},{8}});
        L.Intensities.Add({3,FScalar{{{0.f,3.f},{2.5f,2.f},{7.5f,1.39999998f},{10.f,1.f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.899999976f},{10.f,3.f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.800000012f},{1.13890004f,1.19299996f},{2.83330011f,1.4023f},{5.25f,1.48599994f},{10.f,1.79999995f}},1,2},{23}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{10.f,1.5f}},1,2},{8}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{1.80560005f,0.895299971f},{4.44439983f,0.755800009f},{7.08330011f,0.697700024f},{10.f,0.660000026f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,1.35000002f},{3.5f,1.35000002f},{4.25f,1.07500005f},{5.f,1.f},{5.75f,1.07500005f},{6.5f,1.35000002f},{7.05560017f,1.97790003f},{7.66669989f,2.38599992f},{8.55560017f,2.60579991f},{10.f,2.70000005f}},1,2},{8}});
        L.Intensities.Add({5,FScalar{{{0.f,1.f},{5.f,1.f},{5.75f,0.930000007f},{6.5f,0.74000001f},{7.05000019f,0.50999999f},{7.5999999f,0.419999987f},{8.55000019f,0.38499999f},{10.f,0.370000005f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,1.f},{5.f,1.f},{5.8888998f,1.18599999f},{7.08330011f,1.32560003f},{8.30560017f,1.41279995f},{10.f,1.5f}},1,2},{23}});
        Layers.Add(MoveTemp(L));
    }
    {
        // assets.bin system 0x943b292: foam_wave_far_L_midl
        FLayer L;
        L.Name=TEXT("foam_wave_far_L_midl"); L.bBow=true; L.Atlas=1;
        L.Rate=4.5f; L.MaxAge=3.20000005f; L.SizeMin=0.5f; L.SizeMax=0.699999988f; L.ScaleX=1.25f;
        L.AgeScaleMin=0.5f; L.AgeScaleMax=0.550000012f; L.AuxScale=0.800000012f;
        L.Yaw=-125.002202f; L.YawRange=24.9981491f; L.TilingU=2.f; L.TilingV=2.f;
        L.Center=FVector2f(0.f,0.400000006f); L.InheritVelocity=1.f;
        L.Origin=FVector(0.f,0.f,-0.379999995f); L.Difference=FVector(0.f,0.f,0.0299999993f); L.FlipU=false; L.FlipV=true;
        L.SizeCurves.Add(FScalar{{{0.f,0.f},{0.256399989f,0.291900009f},{1.35039997f,0.908100009f},{1.89699996f,1.f},{2.30769992f,1.08650005f},{2.78600001f,1.12699997f},{4.f,1.20000005f}},1,2});
        L.XCurves.Add(FScalar{{{0.f,1.f},{0.613499999f,1.f},{1.02960002f,0.953000009f},{1.375f,0.851400018f},{1.64999998f,0.75f}},1,2});
        L.Tint={{0.f,FLinearColor(0.f,1.f,0.f,0.f)},{0.0386000015f,FLinearColor(0.f,1.f,0.899999976f,0.899999976f)},{0.819400012f,FLinearColor(0.f,1.f,0.899999976f,0.899999976f)},{2.1256001f,FLinearColor(0.f,0.800000012f,0.699999988f,0.699999988f)},{3.20000005f,FLinearColor(0.f,0.f,0.f,0.f)}};
        L.bHasStream=true; L.Stream=FVector(-1.10000002f,0.f,0.f); L.StreamHalfLife=1.f;
        L.bHasDamping=true; L.Damping=FScalar{{{0.f,1.f},{1.f,0.0199999996f}},1,2};
        L.SizeCurves.Add(FScalar{{{0.f,0.75f},{3.29060006f,1.5f},{7.f,0.75f}},5,0});
        L.XCurves.Add(FScalar{{{0.f,1.f}},1,2});
        L.Intensities.Add({0,FScalar{{{0.f,2.5f},{5.f,1.f},{10.f,1.f}},1,2},{14}});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{1.30560005f,0.302300006f},{1.72220004f,0.5f},{2.47219992f,0.651199996f},{3.94440007f,0.744199991f},{5.6111002f,0.883700013f},{8.02779961f,0.953499973f},{10.f,1.f}},1,2},{19}});
        L.Intensities.Add({0,FScalar{{{0.f,0.f},{5.f,1.f},{5.55560017f,1.13020003f},{6.25f,1.20000005f},{10.f,1.20000005f}},1,2},{2,21}});
        L.Intensities.Add({0,FScalar{{{0.f,0.100000001f},{1.f,0.5f},{5.f,1.f},{5.6111002f,1.14830005f},{6.25f,1.25f},{10.f,1.25f}},1,2},{23}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{3.22219992f,1.54359996f},{5.30560017f,1.85759997f},{8.08329964f,2.14529991f},{10.f,2.25f}},1,2},{14}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{10.f,1.29999995f}},1,2},{23}});
        L.Intensities.Add({3,FScalar{{{0.f,1.f},{1.5f,1.f},{10.f,0.697700024f}},1,2},{19}});
        L.Intensities.Add({3,FScalar{{{0.f,0.330000013f},{2.5f,0.649999976f},{6.f,0.850000024f},{10.f,1.f}},1,2},{8}});
        L.Intensities.Add({3,FScalar{{{0.f,3.f},{2.5f,2.f},{7.5f,1.39999998f},{10.f,1.f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.600000024f},{10.f,3.f}},1,2},{2,21}});
        L.Intensities.Add({4,FScalar{{{0.f,0.800000012f},{1.13890004f,1.19299996f},{2.83330011f,1.4023f},{5.25f,1.48599994f},{10.f,1.79999995f}},1,2},{23}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{10.f,1.5f}},1,2},{8}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{1.80560005f,0.895299971f},{4.44439983f,0.755800009f},{7.08330011f,0.697700024f},{10.f,0.660000026f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,1.35000002f},{3.5f,1.35000002f},{4.25f,1.07500005f},{5.f,1.f},{5.75f,1.07500005f},{6.5f,1.35000002f},{7.05560017f,1.97790003f},{7.66669989f,2.38599992f},{8.55560017f,2.60579991f},{10.f,2.70000005f}},1,2},{8}});
        L.Intensities.Add({5,FScalar{{{0.f,1.f},{5.f,1.f},{5.75f,0.930000007f},{6.5f,0.74000001f},{7.05000019f,0.50999999f},{7.5999999f,0.419999987f},{8.55000019f,0.38499999f},{10.f,0.370000005f}},1,2},{14}});
        L.Intensities.Add({5,FScalar{{{0.f,1.f},{5.f,1.f},{5.8888998f,1.18599999f},{7.08330011f,1.32560003f},{8.30560017f,1.41279995f},{10.f,1.5f}},1,2},{23}});
        Layers.Add(MoveTemp(L));
    }
    {
        // assets.bin system 0x9523dd6: foam
        FLayer L;
        L.Name=TEXT("foam"); L.bBow=false; L.Atlas=0;
        L.Rate=6.f; L.MaxAge=15.f; L.SizeMin=0.75f; L.SizeMax=0.75f; L.ScaleX=1.25f;
        L.AgeScaleMin=0.349999994f; L.AgeScaleMax=0.400000006f; L.AuxScale=0.550000012f;
        L.Yaw=0.f; L.YawRange=9.99811372f; L.TilingU=1.f; L.TilingV=1.f;
        L.Center=FVector2f(0.f,-0.800000012f); L.InheritVelocity=1.f;
        L.Origin=FVector(0.f,0.f,1.f); L.Difference=FVector(0.f,0.f,0.f); L.FlipU=false; L.FlipV=true;
        L.Tint={{0.f,FLinearColor(0.f,0.f,0.f,0.f)},{0.112300001f,FLinearColor(0.f,1.f,0.850000024f,0.850000024f)},{0.636500001f,FLinearColor(0.f,0.5f,0.800000012f,0.800000012f)},{2.2651f,FLinearColor(0.f,0.349999994f,0.800000012f,0.800000012f)},{4.51149988f,FLinearColor(0.f,0.100000001f,0.550000012f,0.550000012f)},{7.75f,FLinearColor(0.f,0.f,0.f,0.f)}};
        L.bHasDamping=true; L.Damping=FScalar{{{0.f,1.f},{0.0397000015f,0.682399988f},{0.100000001f,0.364899993f},{0.192300007f,0.128399998f},{0.300000012f,0.00499999989f}},1,2};
        L.SizeCurves.Add(FScalar{{{0.f,0.00680000009f},{0.230800003f,0.371600002f},{0.435900003f,0.614899993f},{0.820500016f,0.770299971f},{1.33329999f,0.891900003f},{2.33330011f,1.f},{6.f,1.f}},1,2});
        L.XCurves.Add(FScalar{{{0.f,1.f}},1,2});
        L.SizeCurves.Add(FScalar{{{0.f,0.75f},{11.5384998f,1.f},{25.f,0.75f}},5,0});
        L.XCurves.Add(FScalar{{{0.f,1.f}},1,2});
        L.Intensities.Add({0,FScalar{{{0.f,0.127900004f},{5.f,1.f},{10.f,1.f}},1,2},{19}});
        L.Intensities.Add({0,FScalar{{{0.f,0.5f},{5.f,1.f},{10.f,1.f}},1,2},{23}});
        L.Intensities.Add({0,FScalar{{{0.f,2.5f},{1.55560005f,2.35470009f},{2.88890004f,2.12210011f},{3.97219992f,1.74419999f},{5.11100006f,1.f},{10.f,1.f}},1,2},{8}});
        L.Intensities.Add({0,FScalar{{{0.f,0.400000006f},{5.f,1.f},{10.f,1.f}},1,2},{14}});
        L.Intensities.Add({0,FScalar{{{0.f,0.5f},{2.5f,1.f},{10.f,1.f}},1,2},{22}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{10.f,5.5f}},1,2},{23}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{1.63890004f,0.790700018f},{3.91669989f,0.511600018f},{7.02780008f,0.325599998f},{10.f,0.209299996f}},1,2},{19}});
        L.Intensities.Add({4,FScalar{{{0.f,1.f},{10.f,2.5f}},1,2},{0,11}});
        Layers.Add(MoveTemp(L));
    }
#include "SourcePropellerWake.inl"
    return Layers;
}
}

struct FSourceWakeRuntimeData
{
    TArray<SourceWake::FLayer> Layers=SourceWake::BuildLayers();
    TArray<SourceWake::FStamp> Stamps;
    TArray<float> Accumulators;
    TArray<int32> Serials;
    FRandomStream Random{13533378};
    FRandomStream PropellerRandom{13533379};
    FSourceWakeRuntimeData() { Accumulators.Init(0.f,Layers.Num()); Serials.Init(0,Layers.Num()); }
};

USourceWakeStampsComponent::USourceWakeStampsComponent()
{
    PrimaryComponentTick.bCanEverTick=true;
    PrimaryComponentTick.TickGroup=TG_PostPhysics;
    IntensityChannels.Init(1.f,6);
    // Channel 5's paired left/right curves share their neutral values at 5.
    // Using 1 here permanently selected the source's one-sided response.
    IntensityChannels[5]=5.f;
}
USourceWakeStampsComponent::~USourceWakeStampsComponent() = default;

void USourceWakeStampsComponent::BeginPlay()
{
    Super::BeginPlay();
    Ship=Cast<ANavalShip>(GetOwner());
    if (!Ship) { SetComponentTickEnabled(false); return; }
    if (Ship->Motion) AddTickPrerequisiteComponent(Ship->Motion);
    Runtime=MakeShared<FSourceWakeRuntimeData>();
    bPreviousSternWake=FParse::Param(FCommandLine::Get(),TEXT("WakePreviousStern"));
    if(bPreviousSternWake)
    {
        SternFoamWidthAdapter=.70f;
        SternFoamCoverageAdapter=.65f;
    }
    if(FParse::Param(FCommandLine::Get(),TEXT("WakeLegacyOrientation"))) bUseVelocityAlignedBasis=false;
    if(FParse::Param(FCommandLine::Get(),TEXT("WakeLegacyIntensity")) && IntensityChannels.IsValidIndex(5)) IntensityChannels[5]=1.f;
    FParse::Value(FCommandLine::Get(),TEXT("WakeStreamScale="),StreamVelocityAdapter);
    if(FParse::Param(FCommandLine::Get(),TEXT("WakeLegacyDrift"))) StreamVelocityAdapter=1.f;
    if(FParse::Param(FCommandLine::Get(),TEXT("WakeLegacySternFoam")))
    {
        SternFoamWidthAdapter=1.f;
        SternFoamCoverageAdapter=1.f;
    }
    FParse::Value(FCommandLine::Get(),TEXT("WakeSternWidth="),SternFoamWidthAdapter);
    FParse::Value(FCommandLine::Get(),TEXT("WakeSternCoverage="),SternFoamCoverageAdapter);
    StreamVelocityAdapter=FMath::Max(0.f,StreamVelocityAdapter);
    SternFoamWidthAdapter=FMath::Clamp(SternFoamWidthAdapter,.25f,1.f);
    SternFoamCoverageAdapter=FMath::Clamp(SternFoamCoverageAdapter,.1f,1.f);
    bLogWakeDiagnostics|=FParse::Param(FCommandLine::Get(),TEXT("WakeDiagnostics"));
    UE_LOG(LogTemp,Display,TEXT("SOURCE_WAKE_ADAPTER velocity_basis=%d channel5=%.2f halfextent_factor=%.2f stream_scale=%.2f stern_width=%.2f stern_coverage=%.2f (UE adapters; native CPU basis/velocity units unresolved)"),
        bUseVelocityAlignedBasis,IntensityChannels.IsValidIndex(5)?IntensityChannels[5]:5.f,HalfExtentPerSourceSize,StreamVelocityAdapter,SternFoamWidthAdapter,SternFoamCoverageAdapter);
    PreviousPosition=Ship->GetActorLocation();
    PreviousYaw=Ship->GetActorRotation().Yaw;
    CreatePacketTexture();
    UploadPackets();
}

void USourceWakeStampsComponent::CreatePacketTexture()
{
    if (PacketTexture) return;
    PacketTexture=UTexture2D::CreateTransient(SourceWake::PacketWidth,SourceWake::PacketHeight,PF_A32B32G32R32F);
    if (!PacketTexture) return;
    PacketTexture->SRGB=false;
    PacketTexture->Filter=TF_Nearest;
    PacketTexture->AddressX=TA_Clamp;
    PacketTexture->AddressY=TA_Clamp;
    PacketTexture->NeverStream=true;
    PacketTexture->UpdateResource();
}

void USourceWakeStampsComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    Runtime.Reset();
    UploadedCount=0;
    Super::EndPlay(Reason);
}

void USourceWakeStampsComponent::ResetStamps()
{
    if(Runtime)
    {
        Runtime->Stamps.Reset();
        for(float& V:Runtime->Accumulators) V=0.f;
    }
    UploadedCount=0;
    PacketBounds=FLinearColor(0,0,0,0);
    if(Ship) { PreviousPosition=Ship->GetActorLocation(); PreviousYaw=Ship->GetActorRotation().Yaw; }
    UploadPackets();
}

void USourceWakeStampsComponent::TickComponent(float DeltaTime,ELevelTick TickType,FActorComponentTickFunction* Function)
{
    Super::TickComponent(DeltaTime,TickType,Function);
    if(!Ship || !Ship->Motion || !Runtime) return;
    const FVector Position=Ship->GetActorLocation();
    const float Yaw=Ship->GetActorRotation().Yaw;
    const FVector ActualVelocity=Ship->Motion->Velocity;
    const float VelocityYaw=ActualVelocity.SizeSquared2D()>400.f ?
        FMath::RadiansToDegrees(FMath::Atan2(ActualVelocity.Y,ActualVelocity.X)) : Yaw;
    // Discontinuities reset the emitter: no line is bridged across a teleport.
    if(FVector::Dist2D(Position,PreviousPosition)>50000.f) ResetStamps();
    const float Dt=FMath::Max(0.f,DeltaTime);
    const float YawDelta=FMath::FindDeltaAngleDegrees(PreviousYaw,Yaw);
    const double TurnRate=Dt>UE_SMALL_NUMBER ? FMath::DegreesToRadians(YawDelta)/Dt : 0.;
    const float ClockScale=FMath::Max(0.f,LifecycleTimeAdapter);
    for(SourceWake::FStamp& S:Runtime->Stamps)
    {
        const SourceWake::FLayer& L=Runtime->Layers[S.Layer];
        const float MidAge=(S.Elapsed+Dt*.5f)*ClockScale*S.AgeScale;
        if(bApplySourceVelocityCurves)
        {
            // Explicit port adapter: source inherited velocity is attenuated by
            // the recovered dampfer curve; stream approaches its target by halfLife.
            const float Damping=L.bHasDamping ? L.Damping.At(MidAge) : 1.f;
            const float StreamBlend=L.bHasStream ? 1.f-FMath::Exp2(-S.Elapsed/FMath::Max(.001f,L.StreamHalfLife)) : 0.f;
            S.Position+=(S.InitialVelocity*Damping+S.StreamVelocity*StreamBlend)*Dt;
        }
        S.Elapsed+=Dt;
    }
    Runtime->Stamps.RemoveAll([&](const SourceWake::FStamp& S)
    {
        const SourceWake::FLayer& L=Runtime->Layers[S.Layer];
        return S.Elapsed*ClockScale*S.AgeScale>=L.MaxAge ||
            (!L.Tint.IsEmpty() && S.Elapsed*ClockScale*S.AuxScale>L.Tint.Last().Time) ||
            (!bPreviousSternWake && L.Group()==1 &&
                ((S.Elapsed>=4.f && S.Index%2!=0) || (S.Elapsed>=10.f && S.Index%4!=0)));
    });
    const float Knots=Ship->Motion->GetSpeedKnots();
    const bool bEmit=bEnabled && !Ship->Motion->bStationary && Knots>.4f &&
        Ship->GetVelocity().SizeSquared2D()>400.f && (!Ship->Damage || !Ship->Damage->bSinking);
    for(int32 LayerIndex=0;LayerIndex<Runtime->Layers.Num();++LayerIndex)
    {
        const SourceWake::FLayer& L=Runtime->Layers[LayerIndex];
        const bool bPropeller=L.PropellerAnchor.IsSet();
        float& Acc=Runtime->Accumulators[LayerIndex];
        if(!bEmit || (bPropeller && (bPreviousSternWake || Ship->Motion->Gear<=0)))
        {
            Acc=0.f;
            continue;
        }
        FRandomStream& Random=bPropeller ? Runtime->PropellerRandom : Runtime->Random;
        float Mods[26]; for(float& V:Mods) V=1.f;
        for(const SourceWake::FIntensity& C:L.Intensities)
        {
            float Input=IntensityChannels.IsValidIndex(C.Channel) ? IntensityChannels[C.Channel] : 1.f;
            if(C.Channel==0 && bMapSpeedToIntensity0)
                Input=10.f*FMath::Clamp(Knots/FMath::Max(1.f,FullIntensitySpeedKnots),0.f,1.f);
            if(C.Channel==5 && bPropeller)
                Input+=2.f*FMath::Clamp(FMath::RadiansToDegrees(TurnRate)/6.,-1.,1.);
            const float Value=C.Curve.At(FMath::Clamp(Input,0.f,10.f));
            for(int32 Flag:C.Flags) if(Flag>=0 && Flag<26) Mods[Flag]*=Value;
        }
        const float Rate=FMath::Max(0.f,L.Rate*Mods[19]*RateTimeAdapter);
        // Drop excess hitch-time emission rather than batching hundreds at one position.
        const float EmitDt=FMath::Min(Dt,.25f);
        Acc+=Rate*EmitDt;
        int32 Spawned=0;
        while(Acc>=1.f && Spawned++<16)
        {
            Acc-=1.f;
            const float BackTime=Rate>0.f ? Acc/Rate : 0.f;
            const float Alpha=Dt>0.f ? FMath::Clamp(1.f-BackTime/Dt,0.f,1.f) : 1.f;
            const float SpawnYaw=PreviousYaw+YawDelta*Alpha;
            const FRotator Rotation(0,SpawnYaw,0);
            SourceWake::FStamp S;
            S.Layer=LayerIndex;
            S.Index=Runtime->Serials[LayerIndex]++;
            S.Frame=Random.RandRange(0,63);
            S.Size=Random.FRandRange(L.SizeMin,L.SizeMax)*Mods[23];
            S.AgeScale=FMath::Max(.001f,Random.FRandRange(L.AgeScaleMin,L.AgeScaleMax)*Mods[8]);
            S.AuxScale=FMath::Max(.001f,(bPropeller ? Random.FRandRange(L.AuxScale,L.AuxScaleMax) : L.AuxScale)*Mods[14]);
            const float RandomYaw=Random.FRandRange(-L.YawRange,L.YawRange);
            const FVector Anchor=L.PropellerAnchor.Get(L.bBow ? BowAnchorSource : SternAnchorSource);
            const FVector Local=Anchor+L.Origin+L.Difference*Random.FRand();
            const FVector Offset=Rotation.RotateVector(SourceWake::SourceVector(Local,SourceUnitCentimeters));
            const bool bUseSternTangent=!bPreviousSternWake && !L.bBow;
            const FVector AnchorVelocity=ActualVelocity+FVector(-Offset.Y,Offset.X,0)*TurnRate;
            const float AnchorYaw=bUseSternTangent && AnchorVelocity.SizeSquared2D()>400.
                ? AnchorVelocity.Rotation().Yaw : VelocityYaw;
            // Anchors remain in the hull frame. For source velocityOriented
            // layers, orient the texture in the measured travel frame instead
            // of the leading hull heading. This is an explicit UE adapter:
            // the complete native CPU particle-basis writer is not recovered.
            const float BasisYaw=bUseVelocityAlignedBasis && L.bVelocityOriented ? AnchorYaw : SpawnYaw;
            // Source X -> UE -Y, source Z -> UE +X; retain the source yaw sign.
            S.Yaw=FMath::DegreesToRadians(BasisYaw-90.f-L.Yaw-RandomYaw);
            const FVector World=FMath::Lerp(PreviousPosition,Position,Alpha)+Offset;
            S.Position=FVector2D(World.X,World.Y);
            const FVector Velocity=(bUseSternTangent ? AnchorVelocity : ActualVelocity)*L.InheritVelocity;
            S.InitialVelocity=FVector2D(Velocity.X,Velocity.Y);
            FVector Stream=L.Stream; Stream.X*=Mods[2]; Stream.Y*=Mods[17]; Stream.Z*=Mods[21];
            const FVector Target=Rotation.RotateVector(SourceWake::SourceVector(Stream,SourceUnitCentimeters*StreamVelocityAdapter));
            S.StreamVelocity=FVector2D(Target.X,Target.Y);
            for(int32 I=0;I<26;++I) S.Modifiers[I]=Mods[I];
            Runtime->Stamps.Add(S);
        }
        if(Acc>=1.f) Acc=FMath::Frac(Acc);
    }
    const int32 Budget=FMath::Clamp(StampBudget,16,bPreviousSternWake ? 160 : SourceWake::PacketHeight);
    if(Runtime->Stamps.Num()>Budget)
    {
        if(bPreviousSternWake)
            Runtime->Stamps.RemoveAt(0,Runtime->Stamps.Num()-Budget,EAllowShrinking::No);
        else
        {
            int32 Counts[3]={};
            for(const SourceWake::FStamp& S:Runtime->Stamps) ++Counts[Runtime->Layers[S.Layer].Group()];
            const int32 Stern=FMath::Min(Counts[1],Budget*30/100);
            const int32 Propeller=FMath::Min(Counts[2],Budget*25/100);
            const int32 Limits[]={Budget-Stern-Propeller,Stern,Propeller};
            Runtime->Stamps.RemoveAll([&](const SourceWake::FStamp& S)
            {
                const int32 Group=Runtime->Layers[S.Layer].Group();
                if(Counts[Group]<=Limits[Group]) return false;
                --Counts[Group];
                return true;
            });
        }
    }
    PreviousPosition=Position; PreviousYaw=Yaw;
    DiagnosticAccumulator+=Dt;
    if(bLogWakeDiagnostics && DiagnosticAccumulator>=2.f)
    {
        DiagnosticAccumulator=0.f;
        int32 RightCount=0,LeftCount=0,SternCount=0,PropellerCount=0;
        for(const SourceWake::FStamp& S:Runtime->Stamps)
        {
            if(S.Layer<3) ++RightCount;
            else if(S.Layer<6) ++LeftCount;
            else if(Runtime->Layers[S.Layer].PropellerAnchor.IsSet()) ++PropellerCount;
            else ++SternCount;
        }
        UE_LOG(LogTemp,Display,TEXT("SOURCE_WAKE_STATE hull_yaw=%.2f velocity_yaw=%.2f drift_deg=%.2f channel5=%.2f stamps_R=%d L=%d stern=%d propeller=%d"),
            Yaw,VelocityYaw,FMath::FindDeltaAngleDegrees(Yaw,VelocityYaw),IntensityChannels.IsValidIndex(5)?IntensityChannels[5]:5.f,RightCount,LeftCount,SternCount,PropellerCount);
    }
    UploadAccumulator+=Dt;
    const float UploadInterval=1.f/FMath::Max(1.f,UploadHz);
    if(UploadAccumulator>=UploadInterval)
    {
        // Preserve fractional time so uneven frame lengths do not slow the wake.
        UploadAccumulator=FMath::Fmod(UploadAccumulator,UploadInterval);
        UploadPackets();
    }
}

void USourceWakeStampsComponent::UploadPackets()
{
    // UE's UpdateTextureRegions does not invoke cleanup when no resource exists.
    if(!PacketTexture || !Runtime || !PacketTexture->GetResource()) return;
    constexpr uint32 Pitch=SourceWake::PacketWidth*sizeof(FLinearColor);
    constexpr uint32 Bytes=Pitch*SourceWake::PacketHeight;
    uint8* Buffer=static_cast<uint8*>(FMemory::Malloc(Bytes));
    FMemory::Memzero(Buffer,Bytes);
    FLinearColor* Texels=reinterpret_cast<FLinearColor*>(Buffer);
    UploadedCount=0;
    FVector2D Minimum(TNumericLimits<double>::Max(),TNumericLimits<double>::Max());
    FVector2D Maximum(-TNumericLimits<double>::Max(),-TNumericLimits<double>::Max());
    for(const SourceWake::FStamp& S:Runtime->Stamps)
    {
        if(UploadedCount>=SourceWake::PacketHeight) break;
        const SourceWake::FLayer& L=Runtime->Layers[S.Layer];
        const float Age=S.Elapsed*FMath::Max(0.f,LifecycleTimeAdapter)*S.AgeScale;
        FLinearColor Tint=L.ColorAt(S.Elapsed*FMath::Max(0.f,LifecycleTimeAdapter)*S.AuxScale);
        Tint.R*=S.Modifiers[7]*S.Modifiers[18]; Tint.G*=S.Modifiers[22]*S.Modifiers[13];
        Tint.B*=S.Modifiers[9]*S.Modifiers[15]; Tint.A*=S.Modifiers[12]*S.Modifiers[24];
        // Age the gaps and longitudinal size together so a bounded packet
        // still carries the bend in the older section of the wake.
        const bool bStern=L.Group()==1;
        const bool bPropeller=L.PropellerAnchor.IsSet();
        float LengthLOD=1.f;
        float SternWidth=bStern ? SternFoamWidthAdapter : 1.f;
        if(bStern)
        {
            Tint.A*=SternFoamCoverageAdapter;
            if(!bPreviousSternWake)
            {
                const float Mid=FMath::SmoothStep(2.5f,4.f,S.Elapsed);
                const float Far=FMath::SmoothStep(7.f,10.f,S.Elapsed);
                LengthLOD+=.55f*Mid+.72f*Far;
                SternWidth*=1.f+.28f*FMath::SmoothStep(1.5f,7.f,S.Elapsed);
                if(S.Index%2!=0) Tint.A*=1.f-Mid;
                else if(S.Index%4!=0) Tint.A*=1.f-Far;
                Tint.A*=1.f-.52f*FMath::SmoothStep(4.f,24.f,S.Elapsed);
            }
        }
        // Calibrate the projected propeller foam to the transom's beam. Keep
        // water between overlapping original atlas stamps visible.
        if(bPropeller) Tint.A*=L.Atlas==2 ? .48f : .35f;
        if(Tint.A*Tint.B<.0001f) continue;
        float Size=S.Size,ScaleX=L.ScaleX*S.Modifiers[3];
        for(const SourceWake::FScalar& C:L.SizeCurves) Size*=C.Evaluate(Age,S.Index);
        for(const SourceWake::FScalar& C:L.XCurves) ScaleX*=C.Evaluate(Age,S.Index);
        if(bPropeller) Size*=.71f;
        const float HalfY=FMath::Max(1.f,Size*SourceUnitCentimeters*HalfExtentPerSourceSize*S.Modifiers[16]*LengthLOD);
        // This layer's U axis lies across the stern stream; narrow only that
        // axis, leaving age, travel distance and the bow-side layers intact.
        const float HalfX=FMath::Max(1.f,Size*SourceUnitCentimeters*HalfExtentPerSourceSize*ScaleX*SternWidth);
        const float C=FMath::Cos(S.Yaw),Sn=FMath::Sin(S.Yaw);
        const FVector2D U(C,Sn),V(-Sn,C);
        // Custom centre is interpreted in the [-1,1] quad coordinate system;
        // the shipped VS receives that same coordinate domain in its contour.
        const FVector2D Center=S.Position+U*(HalfX*L.Center.X)+V*(HalfY*L.Center.Y);
        const float ExtentX=FMath::Abs(C)*HalfX+FMath::Abs(Sn)*HalfY;
        const float ExtentY=FMath::Abs(Sn)*HalfX+FMath::Abs(C)*HalfY;
        Minimum.X=FMath::Min(Minimum.X,Center.X-ExtentX); Minimum.Y=FMath::Min(Minimum.Y,Center.Y-ExtentY);
        Maximum.X=FMath::Max(Maximum.X,Center.X+ExtentX); Maximum.Y=FMath::Max(Maximum.Y,Center.Y+ExtentY);
        FLinearColor* Row=Texels+UploadedCount*SourceWake::PacketWidth;
        Row[0]=FLinearColor(Center.X,Center.Y,HalfX,HalfY);
        Row[1]=FLinearColor(C,Sn,float(S.Frame),float(L.Atlas));
        Row[2]=Tint;
        Row[3]=FLinearColor(L.TilingU*S.Modifiers[0],L.TilingV*S.Modifiers[11],L.FlipU?1.f:0.f,L.FlipV?1.f:0.f);
        Row[4]=FLinearColor(ExtentX,ExtentY,float(S.Layer),S.Elapsed);
        ++UploadedCount;
    }
    PacketBounds=UploadedCount ? FLinearColor(Minimum.X,Minimum.Y,Maximum.X,Maximum.Y) : FLinearColor(0,0,0,0);
    if(!bPacketDumped && UploadedCount>0 && Ship && GetWorld() && GetWorld()->GetTimeSeconds()>=24.f &&
        FParse::Param(FCommandLine::Get(),TEXT("WakePacketDump")))
    {
        bPacketDumped=true;
        TArray<uint8> Snapshot; Snapshot.Append(Buffer,Bytes);
        FFileHelper::SaveArrayToFile(Snapshot,*(FPaths::ProjectSavedDir()/TEXT("WakePackets.rgba32f")));
        const FVector Position=Ship->GetActorLocation();
        const FVector Velocity=Ship->Motion->Velocity;
        const FString Meta=FString::Printf(TEXT("{\"count\":%d,\"time\":%.6f,\"ship_xy\":[%.6f,%.6f],\"yaw\":%.6f,\"velocity_xy\":[%.6f,%.6f],\"stream_scale\":%.6f}"),
            UploadedCount,GetWorld()->GetTimeSeconds(),Position.X,Position.Y,Ship->GetActorRotation().Yaw,Velocity.X,Velocity.Y,StreamVelocityAdapter);
        FFileHelper::SaveStringToFile(Meta,*(FPaths::ProjectSavedDir()/TEXT("WakePackets.json")),FFileHelper::EEncodingOptions::ForceUTF8WithoutBOM);
        UE_LOG(LogTemp,Display,TEXT("WAKE_PACKET_DUMP count=%d time=%.3f"),UploadedCount,GetWorld()->GetTimeSeconds());
    }
    FUpdateTextureRegion2D* Region=new FUpdateTextureRegion2D(0,0,0,0,SourceWake::PacketWidth,SourceWake::PacketHeight);
    PacketTexture->UpdateTextureRegions(0,1,Region,Pitch,sizeof(FLinearColor),Buffer,
        [](uint8* Data,const FUpdateTextureRegion2D* Regions) { FMemory::Free(Data); delete Regions; });
}

void USourceWakeStampsComponent::ApplyToMaterial(UMaterialInstanceDynamic* Material) const
{
    if(!Material) return;
    if(PacketTexture) Material->SetTextureParameterValue(TEXT("SourceWakePackets"),PacketTexture);
    Material->SetScalarParameterValue(TEXT("SourceWakeCount"),bEnabled ? UploadedCount : 0);
    Material->SetVectorParameterValue(TEXT("SourceWakeBounds"),PacketBounds);
    Material->SetVectorParameterValue(TEXT("SourceWakePacketInvSize"),FLinearColor(1.f/SourceWake::PacketWidth,1.f/SourceWake::PacketHeight,0,0));
}
