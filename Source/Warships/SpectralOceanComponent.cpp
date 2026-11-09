#include "SpectralOceanComponent.h"
#include "OceanFFTDispatch.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureCube.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "TextureResource.h"
#include "Engine/World.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Math/Float16Color.h"
#include "RenderingThread.h"

namespace
{
    TWeakObjectPtr<USpectralOceanComponent> ActiveOcean;
    constexpr double Tau = 2. * PI;
    constexpr int SpectrumResolution = FOceanFFTDispatch::Resolution;

    // Equivalent mathematics recovered from fft_spectrum_gen_000 DXBC. It is not a Phillips substitute.
    double DirectionNormalization(double S)
    {
        if (S < 5.) return -.000564*FMath::Pow(S,4.) + .00776*FMath::Pow(S,3.) - .044*S*S + .192*S + .163;
        return -4.8e-8*FMath::Pow(S,4.) + 1.07e-5*FMath::Pow(S,3.) - .000953*S*S + .059*S + .393;
    }

    double SpectrumDensity(double K, double Theta, const FNavalSpectrumBand& Band, const UOceanSpectrumProfile& Profile)
    {
        if (K < 1.e-6) return 0.;
        const double G = 9.81;
        const double U = FMath::Max(.1, double(Profile.BaseWindSpeed * Band.WindMultiplier));
        const double Fetch = FMath::Max(1., double(Band.Fetch * Profile.FetchScale));
        const double KD = K * Profile.Depth;
        const double Tanh = FMath::Tanh(FMath::Min(KD, 20.));
        const double Omega = FMath::Sqrt(G * K * Tanh);
        const double Peak = 22. * FMath::Pow(U * Fetch / (G*G), -.33);
        const double Alpha = .076 * FMath::Pow(G * Fetch / (U*U), -.22);
        const double Sigma = Omega <= Peak ? .07 : .09;
        const double Enhancement = FMath::Exp(-.5 * FMath::Square((Omega - Peak) / (Sigma * Peak)));
        double Energy = Band.Amplitude * Alpha * G * G * FMath::Pow(Omega, -5.)
            * FMath::Exp(-1.25 * FMath::Pow(Peak / Omega, 4.)) * FMath::Pow(double(Band.PeakEnhancement), Enhancement);
        const double X = Omega * FMath::Sqrt(Profile.Depth / G);
        Energy *= X <= 1. ? .5*X*X : X < 2. ? 1.-.5*FMath::Square(2.-X) : 1.;
        const double Ratio = Omega / Peak;
        double S = Ratio > 1. ? 9.77 * FMath::Pow(Ratio, -2.5) : 6.97 * FMath::Pow(Ratio, 5.);
        S += 16. * FMath::Tanh(FMath::Min(Ratio, 20.)) * Band.Swell * Band.Swell;
        const double Base = .636639 * FMath::Square(FMath::Cos(Theta));
        const double WindAngle = FMath::DegreesToRadians(double(Profile.WindAngleDegrees + Band.WindAngleOffset));
        const double Direction = DirectionNormalization(S) * FMath::Pow(FMath::Abs(FMath::Cos(.5*(Theta-WindAngle))), 2.*S);
        Energy *= FMath::Lerp(Base, Direction, double(Band.SpreadBlend));
        const double SechSquared = KD < 20. ? 1. / FMath::Square(FMath::Cosh(KD)) : 0.;
        const double Derivative = .5 * G * (Tanh + KD * SechSquared) / Omega;
        return FMath::Max(0., 2. * Energy * FMath::Exp(-.0001*K*K) * FMath::Abs(Derivative) / K * FMath::Square(Tau/Band.PatchLength));
    }

    UTextureRenderTarget2D* CreateField(UObject* Owner)
    {
        UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(Owner);
        Target->ClearColor = FLinearColor::Black;
        Target->bCanCreateUAV = true;
        Target->bSupportsUAV = true;
        Target->bAutoGenerateMips = true;
        Target->AddressX = TA_Wrap; Target->AddressY = TA_Wrap;
        Target->MipsAddressU = TA_Wrap; Target->MipsAddressV = TA_Wrap;
        Target->Filter = TF_Trilinear;
        Target->InitCustomFormat(SpectrumResolution, SpectrumResolution, PF_FloatRGBA, true);
        Target->UpdateResourceImmediate(true);
        return Target;
    }
}

UOceanSpectrumProfile::UOceanSpectrumProfile()
{
    FNavalSpectrumBand Long;
    Bands.Add(Long);
    FNavalSpectrumBand Medium;
    Medium.PatchLength = 60; Medium.WindMultiplier = .867f; Medium.Fetch = 100;
    Medium.Amplitude = 1; Medium.SpreadBlend = .83f; Medium.Swell = .3f; Medium.Choppiness = 1.8f;
    Medium.MinimumWaveLength = 1.2f; Medium.MaximumWaveLength = 12;
    Bands.Add(Medium);
    FNavalSpectrumBand Short;
    Short.PatchLength = 7; Short.WindMultiplier = 1.468f; Short.Fetch = 100;
    Short.Amplitude = 1.2f; Short.SpreadBlend = .703f; Short.Swell = .328f; Short.Choppiness = 1.4f;
    Short.MinimumWaveLength = .055f; Short.MaximumWaveLength = 1.2f;
    Bands.Add(Short);
}

USpectralOceanComponent::USpectralOceanComponent()
{
    PrimaryComponentTick.bCanEverTick = true;
    PrimaryComponentTick.TickGroup = TG_PrePhysics;
}

USpectralOceanComponent* USpectralOceanComponent::Active() { return ActiveOcean.Get(); }

void USpectralOceanComponent::BeginPlay()
{
    Super::BeginPlay();
    if (!Profile)
    {
        FString Preset;
        FParse::Value(FCommandLine::Get(), TEXT("WaterPreset="), Preset);
        const TCHAR* Path = Preset.Equals(TEXT("Solomon"), ESearchCase::IgnoreCase)
            ? TEXT("/Game/Naval/OceanV4/DA_SolomonWater.DA_SolomonWater")
            : Preset.Equals(TEXT("Harbor"), ESearchCase::IgnoreCase)
            ? TEXT("/Game/Naval/OceanV4/DA_HarborWater.DA_HarborWater")
            : TEXT("/Game/Naval/OceanV4/DA_DockWater.DA_DockWater");
        Profile = LoadObject<UOceanSpectrumProfile>(nullptr, Path);
    }
    if (!Profile) Profile = LoadObject<UOceanSpectrumProfile>(nullptr, TEXT("/Game/Naval/DA_OceanProfile.DA_OceanProfile"));
    if (!Profile) Profile = NewObject<UOceanSpectrumProfile>(this);
    InitializeSpectrum();
    ActiveOcean = this;
    if (FParse::Param(FCommandLine::Get(), TEXT("OceanFarQueryValidate")))
    {
        double MaxStepCm = 0.;
        bool bFinite = true;
        for (int32 Axis = 0; Axis < 2; ++Axis)
        {
            const FVector Start(Axis == 0 ? 100000000. : -100000000.,
                Axis == 0 ? -100000000. : 100000000., 0.);
            double Previous = SampleHeight(Start, 11.);
            for (int32 Index = 1; Index <= 128; ++Index)
            {
                const FVector Offset = Axis == 0 ? FVector(Index * 10., 0, 0) : FVector(0, Index * 10., 0);
                const double Current = SampleHeight(Start + Offset, 11.);
                bFinite &= FMath::IsFinite(Current);
                MaxStepCm = FMath::Max(MaxStepCm, FMath::Abs(Current - Previous));
                Previous = Current;
            }
        }
        const bool bPass = bFinite && MaxStepCm < 25.;
        if (bPass)
        {
            UE_LOG(LogTemp, Display, TEXT("OCEAN_FAR_QUERY_PASS max_10cm_step=%.4fcm range=1000km"), MaxStepCm);
        }
        else
        {
            UE_LOG(LogTemp, Error, TEXT("OCEAN_FAR_QUERY_FAIL max_10cm_step=%.4fcm range=1000km"), MaxStepCm);
        }
        if (!bPass) FPlatformMisc::RequestExitWithStatus(false, 3);
    }
    UE_LOG(LogTemp, Display, TEXT("OCEAN_SOURCE_PRESET %s"), *Profile->SourcePreset.ToString());
    UE_LOG(LogTemp, Display, TEXT("OCEAN_APPEARANCE profile=%s time_scale=%.2f foam_fade=%.3f foam_coverage=%.3f ripple=%.2f"),
        *Profile->GetName(), Profile->WaveTimeScale, Profile->FoamFadeRate, Profile->FoamCoverage, Profile->WindRippleStrength);
}

void USpectralOceanComponent::EndPlay(const EEndPlayReason::Type Reason)
{
    if (ActiveOcean.Get() == this) ActiveOcean.Reset();
    Super::EndPlay(Reason);
}

void USpectralOceanComponent::InitializeSpectrum()
{
    const int Count = FMath::Min(Profile->Bands.Num(), 3);
    for (int BandIndex = 0; BandIndex < Count; ++BandIndex)
    {
        const FNavalSpectrumBand& Band = Profile->Bands[BandIndex];
        const double LowK = Profile->bUseSourceBandWindows
            ? (BandIndex == 0 ? .0001 : Tau * Profile->SpectrumIntersection / Band.PatchLength)
            : Tau / Band.MaximumWaveLength;
        const double HighK = Profile->bUseSourceBandWindows
            ? (BandIndex+1 < Count ? Tau * Profile->SpectrumIntersection / Profile->Bands[BandIndex+1].PatchLength : 9999.0)
            : Tau / Band.MinimumWaveLength;
        TArray<FVector2f> H0;
        H0.SetNumZeroed(SpectrumResolution*SpectrumResolution);
        FRandomStream Random(Profile->Seed + BandIndex*7919);
        for (int Y=0; Y<SpectrumResolution; ++Y) for (int X=0; X<SpectrumResolution; ++X)
        {
            if (X == SpectrumResolution/2 || Y == SpectrumResolution/2) continue;
            const int SX = X < SpectrumResolution/2 ? X : X-SpectrumResolution;
            const int SY = Y < SpectrumResolution/2 ? Y : Y-SpectrumResolution;
            const double KX = SX * Tau / Band.PatchLength;
            const double KY = SY * Tau / Band.PatchLength;
            const double K = FMath::Sqrt(KX*KX+KY*KY);
            if (K < LowK || K > HighK) continue;
            // Source h0 uses k=(N/2-index)*2pi/L, while its positive IFFT and
            // checkerboard resolve give exp(-i*k*x). Our wrapped q gives
            // exp(+i*q*x), so source k=-q: reflect the directional spectrum.
            // The negative choppiness below makes the same change for -i*k*H.
            // Source (X,Z) maps to UE (Z,-X). Rotate the query back into source axes.
            const double Theta = FMath::Atan2(-KY,-KX) + (Profile->bUseSourceBandWindows ? PI*.5 : 0.);
            double Density = SpectrumDensity(K, Theta, Band, *Profile);
            if (Profile->bUseSourceBandWindows && BandIndex == 0 && Profile->LargeWave.Amplitude > 0)
            {
                FNavalSpectrumBand Large = Profile->LargeWave;
                Large.PatchLength = Band.PatchLength;
                Density += SpectrumDensity(K, Theta, Large, *Profile);
            }
            const double Amplitude = FMath::Sqrt(Density) * Profile->HeightScale;
            const double Radius = FMath::Sqrt(-2. * FMath::Loge(FMath::Max(1.e-7, double(Random.FRand()))));
            const double Angle = Tau * Random.FRand();
            H0[Y*SpectrumResolution+X] = FVector2f(Amplitude * Radius * FMath::Cos(Angle), Amplitude * Radius * FMath::Sin(Angle));
        }
        TArray<FLinearColor> Pixels;
        Pixels.SetNumZeroed(SpectrumResolution*SpectrumResolution);
        TArray<FMode> Modes;
        double Energy = 0.;
        for (int Y=0; Y<SpectrumResolution; ++Y) for (int X=0; X<SpectrumResolution; ++X)
        {
            const FVector2f A = H0[Y*SpectrumResolution+X];
            const FVector2f B = H0[((SpectrumResolution-Y)%SpectrumResolution)*SpectrumResolution+(SpectrumResolution-X)%SpectrumResolution];
            Pixels[Y*SpectrumResolution+X] = FLinearColor(A.X,A.Y,B.X,B.Y);
            FMode Mode;
            Mode.K = FVector2f((X<SpectrumResolution/2?X:X-SpectrumResolution)*Tau/Band.PatchLength,(Y<SpectrumResolution/2?Y:Y-SpectrumResolution)*Tau/Band.PatchLength);
            Mode.PatchLength = Band.PatchLength;
            Mode.BandIndex = uint8(BandIndex);
            const double Magnitude = Mode.K.Size();
            Mode.H0=A; Mode.Opposite=B;
            Mode.Omega=FMath::Sqrt(9.81*Magnitude*FMath::Tanh(FMath::Min(Magnitude*Profile->Depth,20.)));
            Mode.Choppy=-Band.Choppiness;
            Mode.Power=A.SizeSquared()+B.SizeSquared();
            Modes.Add(Mode);
            Energy += A.SizeSquared()*2.;
        }
        UTexture2D* Texture = UTexture2D::CreateTransient(SpectrumResolution,SpectrumResolution,PF_A32B32G32R32F);
        Texture->SRGB=false; Texture->NeverStream=true; Texture->Filter=TF_Nearest;
        void* Data=Texture->GetPlatformData()->Mips[0].BulkData.Lock(LOCK_READ_WRITE);
        FMemory::Memcpy(Data,Pixels.GetData(),Pixels.Num()*sizeof(FLinearColor));
        Texture->GetPlatformData()->Mips[0].BulkData.Unlock();
        Texture->UpdateResource();
        InitialSpectra.Add(Texture);
        Displacements.Add(CreateField(this));
        GradientA.Add(CreateField(this)); GradientB.Add(CreateField(this));
        Moments.Add(CreateField(this));
        FullModes.Add(Modes);
        Modes.Sort([](const FMode& A,const FMode& B){return A.Power>B.Power;});
        const int Retained=FMath::Min(Modes.Num(),BandIndex==0?512:BandIndex==1?128:32);
        double RetainedEnergy=0.;
        for(int Index=0;Index<Retained;++Index)
        {
            PhysicsModes.Add(Modes[Index]); RetainedEnergy+=Modes[Index].Power;
            HeightBoundCentimeters+=(Modes[Index].H0.Size()+Modes[Index].Opposite.Size())*Profile->SpectrumUnitCentimeters;
        }
        UE_LOG(LogTemp,Display,TEXT("OCEAN_SPECTRUM band=%d patch=%.1f expectedRMS_m=%.3f physics_energy=%.1f%%"),
            BandIndex,Band.PatchLength,FMath::Sqrt(Energy)*Profile->SpectrumUnitCentimeters/100.,Energy>0?100.*RetainedEnergy/Energy:0.);
    }
}

void USpectralOceanComponent::TickComponent(float Dt,ELevelTick Type,FActorComponentTickFunction* Tick)
{
    Super::TickComponent(Dt,Type,Tick);
    if (!Profile || InitialSpectra.IsEmpty()) return;
    SimulationTime=GetWorld()->GetTimeSeconds()*Profile->WaveTimeScale;
    TArray<FOceanFFTBandDispatch> Bands;
    for(int Index=0;Index<InitialSpectra.Num();++Index)
    {
        FOceanFFTBandDispatch Band;
        Band.H0=InitialSpectra[Index]; Band.Displacement=Displacements[Index];
        Band.Gradient=bWriteA?GradientA[Index].Get():GradientB[Index].Get();
        Band.PreviousGradient=bWriteA?GradientB[Index].Get():GradientA[Index].Get();
        Band.Moments=Moments[Index];
        Band.PatchLengthMeters=Profile->Bands[Index].PatchLength;
        // Positive source UI choppiness is converted to UE crest-compressing displacement.
        Band.Choppiness=-Profile->Bands[Index].Choppiness;
        Bands.Add(Band);
    }
    FOceanFFTDispatch::Execute(Bands,SimulationTime,Dt,Profile->Depth,Profile->FoamFadeRate,
        Profile->FoamCoverage,Profile->SpectrumUnitCentimeters/100.f);
    bWriteA=!bWriteA;
    if (FParse::Param(FCommandLine::Get(),TEXT("FoamStats")) && !bFoamStatsSaved && SimulationTime>8.f)
    {
        bFoamStatsSaved=true;
        for(int Index=0;Index<GradientA.Num();++Index)
        {
            TArray<FFloat16Color> Pixels;
            UTextureRenderTarget2D* Field=!bWriteA?GradientA[Index].Get():GradientB[Index].Get();
            if(Field->GameThread_GetRenderTargetResource()->ReadFloat16Pixels(Pixels))
            {
                TArray<float> Sorted; double Sum=0.;
                for(const FFloat16Color& Pixel:Pixels){const float F=Pixel.B.GetFloat(); Sorted.Add(F); Sum+=F;}
                Sorted.Sort();
                if(!Sorted.IsEmpty()) UE_LOG(LogTemp,Display,TEXT("FOAM_FIELD band=%d min=%.5f q25=%.5f median=%.5f q75=%.5f q95=%.5f q99=%.5f max=%.5f mean=%.5f"),
                    Index,Sorted[0],Sorted[Sorted.Num()/4],Sorted[Sorted.Num()/2],Sorted[3*Sorted.Num()/4],Sorted[95*Sorted.Num()/100],Sorted[99*Sorted.Num()/100],Sorted.Last(),Sum/Sorted.Num());
                TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Pixels.GetData()),Pixels.Num()*sizeof(FFloat16Color));
                FFileHelper::SaveArrayToFile(Bytes,*(FPaths::ProjectSavedDir()/FString::Printf(TEXT("FoamField%d.rgba16f"),Index)));
            }
        }
    }

    if(!bValidated && SimulationTime>5.f && FParse::Param(FCommandLine::Get(),TEXT("OceanFFTValidate")))
    {
        bValidated=true;
        ValidateGPU(SimulationTime);
    }
}

void USpectralOceanComponent::ApplyToMaterial(UMaterialInstanceDynamic* Material) const
{
    if(!Material || !Profile) return;
    FLinearColor Lengths(30000,6000,700,0);
    for(int Index=0;Index<Displacements.Num();++Index)
    {
        Material->SetTextureParameterValue(FName(*FString::Printf(TEXT("Disp%d"),Index)),Displacements[Index]);
        Material->SetTextureParameterValue(FName(*FString::Printf(TEXT("Grad%d"),Index)),!bWriteA?GradientA[Index].Get():GradientB[Index].Get());
        Material->SetTextureParameterValue(FName(*FString::Printf(TEXT("Moment%d"),Index)),Moments[Index]);
        Lengths.Component(Index)=Profile->Bands[Index].PatchLength*Profile->SpectrumUnitCentimeters;
    }
    Material->SetVectorParameterValue(TEXT("PatchLengths"),Lengths);
    Material->SetScalarParameterValue(TEXT("WaveTime"),GetWorld()->GetTimeSeconds());
}

void USpectralOceanComponent::ApplyAppearance(UMaterialInstanceDynamic* Material) const
{
    if (!Material || !Profile) return;
    const FString ProfileName = Profile->GetName();
    const bool bSourceProfile = ProfileName.Equals(TEXT("DA_DockWater"), ESearchCase::IgnoreCase)
        || ProfileName.Equals(TEXT("DA_SolomonWater"), ESearchCase::IgnoreCase);
    if (Profile->ReflectionProbe) Material->SetTextureParameterValue(TEXT("SourceReflectionProbe"), Profile->ReflectionProbe);
    Material->SetVectorParameterValue(TEXT("SourceVariation"), Profile->Variation);
    Material->SetVectorParameterValue(TEXT("SourceVariationExtra"), Profile->VariationExtra);
    Material->SetVectorParameterValue(TEXT("SourceFoamSurface"), Profile->FoamSurface);
    Material->SetScalarParameterValue(TEXT("SourceFoamHats"), Profile->FoamHats);
    Material->SetVectorParameterValue(TEXT("FoamFilaments"), Profile->FoamFilaments);
    // Material-only detail: preserve the source FFT displacement and physics.
    // The source shader has no independent normal map; reuse its third FFT
    // gradient at a denser footprint so visual scale can be A/B checked.
    float RippleStrength = bSourceProfile ? .35f : 0.f;
    float RippleFrequency = bSourceProfile ? 2.f : 1.f;
    FParse::Value(FCommandLine::Get(), TEXT("RippleStrength="), RippleStrength);
    FParse::Value(FCommandLine::Get(), TEXT("RippleFrequency="), RippleFrequency);
    RippleStrength = FMath::Clamp(RippleStrength, 0.f, 1.f);
    RippleFrequency = FMath::Clamp(RippleFrequency, 1.f, 3.f);
    Material->SetVectorParameterValue(TEXT("WaterDetailStrength"), bSourceProfile
        ? FLinearColor(0.f, 0.f, RippleStrength, RippleFrequency)
        : FLinearColor(.32f, .10f, 0.f, 0.f));
    Material->SetScalarParameterValue(TEXT("SolarGlitterGain"), bSourceProfile ? 1.f : 4.8f);
    Material->SetScalarParameterValue(TEXT("SourceFidelity"), bSourceProfile ? 1.f : 0.f);
    float SourceOpticsDebug = 0.f;
    FParse::Value(FCommandLine::Get(), TEXT("SourceOpticsDebug="), SourceOpticsDebug);
    Material->SetScalarParameterValue(TEXT("SourceOpticsDebug"), FMath::Clamp(SourceOpticsDebug, 0.f, 5.f));
    float FoamDebug = 0.f, FoamStyle = bSourceProfile ? 0.f : 1.f;
    FParse::Value(FCommandLine::Get(), TEXT("FoamDebug="), FoamDebug);
    FParse::Value(FCommandLine::Get(), TEXT("FoamStyle="), FoamStyle);
    Material->SetScalarParameterValue(TEXT("FoamDebug"), FMath::Clamp(FoamDebug, 0.f, 5.f));
    float FarGroupGain = bSourceProfile ? 0.f : .5f;
    FParse::Value(FCommandLine::Get(), TEXT("FarGroupGain="), FarGroupGain);
    Material->SetScalarParameterValue(TEXT("FarGroupGain"), FMath::Clamp(FarGroupGain, 0.f, 2.f));
    Material->SetScalarParameterValue(TEXT("FoamStyle"), FMath::Clamp(FoamStyle, 0.f, 1.f));
    float FoamTile = 5500.f, FoamStrength = 1.f, FoamNormal = .10f;
    float FoamLow = .28f, FoamHigh = .48f, FoamGain = 1.f;
    FParse::Value(FCommandLine::Get(), TEXT("FoamTile="), FoamTile);
    FParse::Value(FCommandLine::Get(), TEXT("FoamStrength="), FoamStrength);
    FParse::Value(FCommandLine::Get(), TEXT("FoamNormal="), FoamNormal);
    FParse::Value(FCommandLine::Get(), TEXT("FoamLow="), FoamLow);
    FParse::Value(FCommandLine::Get(), TEXT("FoamHigh="), FoamHigh);
    FParse::Value(FCommandLine::Get(), TEXT("FoamGain="), FoamGain);
    Material->SetVectorParameterValue(TEXT("FoamDensityDetail"), FLinearColor(FoamTile,FoamStrength,FoamNormal,0));
    Material->SetVectorParameterValue(TEXT("FoamDensityRamp"), FLinearColor(FoamLow,FMath::Max(FoamLow+.01f,FoamHigh),FoamGain,0));

    Material->SetVectorParameterValue(TEXT("SourceWaterOptics"), Profile->WaterOptics);
    Material->SetVectorParameterValue(TEXT("WaterAbsorptionPerCm"), Profile->AbsorptionPerCm);
    Material->SetVectorParameterValue(TEXT("SourceTurbidity"), Profile->Turbidity);
    Material->SetVectorParameterValue(TEXT("SourceSolarColor"), Profile->SolarColor);
    Material->SetScalarParameterValue(TEXT("SourceGlitterIntensity"), Profile->GlitterIntensity);
    Material->SetScalarParameterValue(TEXT("SourceGlitterGlossiness"), Profile->GlitterGlossiness);
}

double USpectralOceanComponent::EvaluateHeight(const TArray<FMode>& Modes,const FVector2d& Position,double Time)
{
    double Height=0.;
    for(const FMode& Mode:Modes)
    {
        double S,C; FMath::SinCos(&S,&C,double(Mode.Omega)*Time);
        const double Real=(Mode.H0.X+Mode.Opposite.X)*C-(Mode.H0.Y+Mode.Opposite.Y)*S;
        const double Imag=(Mode.H0.Y-Mode.Opposite.Y)*C+(Mode.H0.X-Mode.Opposite.X)*S;
        const double Period = FMath::Max(1., double(Mode.PatchLength));
        double SP,CP; FMath::SinCos(&SP,&CP,double(Mode.K.X)*FMath::Fmod(Position.X, Period)
            + double(Mode.K.Y)*FMath::Fmod(Position.Y, Period));
        Height+=Real*CP-Imag*SP;
    }
    return Height;
}

double USpectralOceanComponent::SampleHeight(const FVector& Position,double Time) const
{
    if(!Profile)return 0.;
    Time *= Profile->WaveTimeScale;
    UpdatePhysicsPhases(Time);
    // The source query shader also iterates four times to invert horizontal choppiness.
    const FVector2d Desired=FVector2d(Position.X,Position.Y)/Profile->SpectrumUnitCentimeters;
    FVector2d Undisplaced=Desired;
    // Every retained mode repeats at its band's patch length. Wrap in double
    // before converting the small phase to float for the hot sin/cos loop.
    auto WrappedPosition = [this](const FVector2d& Point, FVector2d (&Wrapped)[3])
    {
        for (int32 Band = 0; Band < 3; ++Band)
        {
            const double Period = Profile->Bands.IsValidIndex(Band)
                ? FMath::Max(1., double(Profile->Bands[Band].PatchLength)) : 1.;
            Wrapped[Band] = FVector2d(FMath::Fmod(Point.X, Period), FMath::Fmod(Point.Y, Period));
        }
    };
    for(int Iteration=0;Iteration<4;++Iteration)
    {
        FVector2d Offset=FVector2d::ZeroVector;
        FVector2d Wrapped[3];
        WrappedPosition(Undisplaced, Wrapped);
        for(int32 Index=0;Index<PhysicsModes.Num();++Index)
        {
            const FMode& Mode=PhysicsModes[Index];
            const FPhysicsPhase& Phase=PhysicsPhases[Index];
            const FVector2d& P = Wrapped[Mode.BandIndex];
            float S,C;
            FMath::SinCos(&S,&C,float(double(Mode.K.X)*P.X+double(Mode.K.Y)*P.Y));
            const double Horizontal=(Phase.Real*S+Phase.Imag*C)*Phase.ChoppyOverK;
            Offset.X+=Mode.K.X*Horizontal;
            Offset.Y+=Mode.K.Y*Horizontal;
        }
        Undisplaced=Desired-Offset;
    }
    double Height=0.;
    FVector2d Wrapped[3];
    WrappedPosition(Undisplaced, Wrapped);
    for(int32 Index=0;Index<PhysicsModes.Num();++Index)
    {
        const FMode& Mode=PhysicsModes[Index];
        const FPhysicsPhase& Phase=PhysicsPhases[Index];
        const FVector2d& P = Wrapped[Mode.BandIndex];
        float S,C;
        FMath::SinCos(&S,&C,float(double(Mode.K.X)*P.X+double(Mode.K.Y)*P.Y));
        Height+=Phase.Real*C-Phase.Imag*S;
    }
    return Height*Profile->SpectrumUnitCentimeters;
}

void USpectralOceanComponent::UpdatePhysicsPhases(double Time) const
{
    if(PhysicsPhaseTime==Time && PhysicsPhases.Num()==PhysicsModes.Num()) return;
    PhysicsPhases.SetNumUninitialized(PhysicsModes.Num());
    for(int32 Index=0;Index<PhysicsModes.Num();++Index)
    {
        const FMode& Mode=PhysicsModes[Index];
        FPhysicsPhase& Phase=PhysicsPhases[Index];
        double S,C;
        FMath::SinCos(&S,&C,double(Mode.Omega)*Time);
        Phase.Real=(Mode.H0.X+Mode.Opposite.X)*C-(Mode.H0.Y+Mode.Opposite.Y)*S;
        Phase.Imag=(Mode.H0.Y-Mode.Opposite.Y)*C+(Mode.H0.X-Mode.Opposite.X)*S;
        const float K=Mode.K.Size();
        Phase.ChoppyOverK=K>=1.e-7f ? Mode.Choppy/K : 0.;
    }
    PhysicsPhaseTime=Time;
}

FVector USpectralOceanComponent::SampleNormal(const FVector& Position,double Time) const
{
    constexpr double Step=100.;
    return FVector(-(SampleHeight(Position+FVector(Step,0,0),Time)-SampleHeight(Position-FVector(Step,0,0),Time))/(2*Step),
        -(SampleHeight(Position+FVector(0,Step,0),Time)-SampleHeight(Position-FVector(0,Step,0),Time))/(2*Step),1.).GetSafeNormal();
}

void USpectralOceanComponent::ValidateGPU(float Time)
{
    double MaxError=0.,MaxHorizontalError=0.,MaxImaginary=0.; bool Passed=true;
    const FIntPoint Samples[]={FIntPoint(0,0),FIntPoint(17,31),FIntPoint(117,203)};
    for(int Band=0;Band<Displacements.Num();++Band)
    {
        TArray<FFloat16Color> Data;
        Passed &= Displacements[Band]->GameThread_GetRenderTargetResource()->ReadFloat16Pixels(Data);
        if(Data.Num()!=SpectrumResolution*SpectrumResolution){Passed=false;continue;}
        for(FIntPoint Sample:Samples)
        {
            const FVector2d Point(double(Sample.X)*Profile->Bands[Band].PatchLength/SpectrumResolution,double(Sample.Y)*Profile->Bands[Band].PatchLength/SpectrumResolution);
            const double Reference=EvaluateHeight(FullModes[Band],Point,Time)*Profile->SpectrumUnitCentimeters/100.;
            FVector2d HorizontalReference=FVector2d::ZeroVector;
            for(const FMode& Mode:FullModes[Band])
            {
                const float Magnitude=Mode.K.Size();
                if(Magnitude<1.e-7f)continue;
                float S,C,SP,CP;
                FMath::SinCos(&S,&C,Mode.Omega*Time);
                FMath::SinCos(&SP,&CP,float(Mode.K.X*Point.X+Mode.K.Y*Point.Y));
                const double Real=(Mode.H0.X+Mode.Opposite.X)*C-(Mode.H0.Y+Mode.Opposite.Y)*S;
                const double Imag=(Mode.H0.Y-Mode.Opposite.Y)*C+(Mode.H0.X-Mode.Opposite.X)*S;
                const double Displacement=(Real*SP+Imag*CP)*Mode.Choppy/Magnitude;
                HorizontalReference+=FVector2d(Mode.K.X,Mode.K.Y)*Displacement;
            }
            HorizontalReference*=Profile->SpectrumUnitCentimeters/100.;
            const FFloat16Color Pixel=Data[Sample.Y*SpectrumResolution+Sample.X];
            MaxError=FMath::Max(MaxError,FMath::Abs(Pixel.B.GetFloat()-Reference));
            MaxHorizontalError=FMath::Max(MaxHorizontalError,(FVector2d(Pixel.R.GetFloat(),Pixel.G.GetFloat())-HorizontalReference).Size());
            MaxImaginary=FMath::Max(MaxImaginary,double(Pixel.A.GetFloat()));
        }
    }
    Passed &= FMath::IsFinite(MaxError) && FMath::IsFinite(MaxHorizontalError) && MaxError<.015 && MaxHorizontalError<.015 && MaxImaginary<.005;
    UE_LOG(LogTemp,Display,TEXT("OCEAN_FFT_%s max_height_error_m=%.6f max_horizontal_error_m=%.6f imaginary_residual_m=%.6f"),Passed?TEXT("PASS"):TEXT("FAIL"),MaxError,MaxHorizontalError,MaxImaginary);
    if(!Passed)FPlatformMisc::RequestExitWithStatus(false,2);
}
