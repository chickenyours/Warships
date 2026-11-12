#include "SpectralOceanComponent.h"
#include "OceanFFTDispatch.h"
#include "Engine/Texture2D.h"
#include "Engine/TextureCube.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/TextureLODSettings.h"
#include "DeviceProfiles/DeviceProfile.h"
#include "DeviceProfiles/DeviceProfileManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "TextureResource.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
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

    // fft_spectrum_gen_000 and _001 seed a 32-bit hash from the native
    // centred (N+1)-wide lattice. All cascades use the same texel hash.
    FVector2f SourceSpectrumGaussian(int WrappedX, int WrappedY)
    {
        const int SourceX = SpectrumResolution / 2 - WrappedY;
        const int SourceY = SpectrumResolution / 2 + WrappedX;
        uint32 State = uint32(SourceY * (SpectrumResolution + 1) + SourceX);
        auto Next = [&State]()
        {
            State = 1664525u * State + 1013904223u;
            State = (State ^ 61u) ^ (State >> 16);
            State *= 9u;
            State ^= State >> 4;
            State *= 0x27d4eb2du;
            State ^= State >> 15;
            return float(State);
        };

        // The first hash warms the state. Each Gaussian then consumes two
        // independent draws, using cosine for both components in the DXBC.
        Next();
        auto Gaussian = [&Next]()
        {
            constexpr float UIntRange = 4294967296.f;
            const float Uniform = Next();
            const float Angle = Next() * (6.283185f / UIntRange);
            const float Radius = Uniform < 4294.967285f ? 5.256522f
                : FMath::Sqrt(-1.38629436f * FMath::Log2(Uniform / UIntRange));
            return Radius * FMath::Cos(Angle);
        };

        const float Real = Gaussian();
        const float Imaginary = Gaussian();
        return FVector2f(Real, Imaginary);
    }

    // Equivalent mathematics recovered from fft_spectrum_gen_000 DXBC. It is not a Phillips substitute.
    double DirectionNormalization(double S)
    {
        if (S < 5.) return -.000564*FMath::Pow(S,4.) + .00776*FMath::Pow(S,3.) - .044*S*S + .192*S + .163;
        return -4.8e-8*FMath::Pow(S,4.) + 1.07e-5*FMath::Pow(S,3.) - .000953*S*S + .059*S + .393;
    }

    double SpectrumDensity(double K, double Theta, const FNavalSpectrumBand& Band, const UOceanSpectrumProfile& Profile, double CrossSea)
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
        // UE visual adapter: rotate the whole source directional distribution,
        // including both its base and wind-spread terms. Each rotated term has
        // the same angular integral as its native counterpart. CrossSea=0
        // exactly recovers the shipped spectrum; the optional per-band mix is
        // applied by InitializeSpectrum after its band-specific weighting.
        constexpr double CrossAngle = 1.10;
        const double NativeBase = .636639 * FMath::Square(FMath::Cos(Theta));
        const double WindAngle = FMath::DegreesToRadians(double(Profile.WindAngleDegrees + Band.WindAngleOffset));
        const double NativeDirection = DirectionNormalization(S) * FMath::Pow(FMath::Abs(FMath::Cos(.5*(Theta-WindAngle))), 2.*S);
        const double NativeAngular = FMath::Lerp(NativeBase, NativeDirection, double(Band.SpreadBlend));
        double Angular = NativeAngular;
        if (CrossSea > 0.)
        {
            const double CrossBase = .636639 * FMath::Square(FMath::Cos(Theta-CrossAngle));
            const double CrossDirection = DirectionNormalization(S) * FMath::Pow(FMath::Abs(FMath::Cos(.5*(Theta-WindAngle-CrossAngle))), 2.*S);
            const double CrossAngular = FMath::Lerp(CrossBase, CrossDirection, double(Band.SpreadBlend));
            Angular = FMath::Lerp(NativeAngular, CrossAngular, FMath::Clamp(CrossSea, 0., 1.));
        }
        Energy *= Angular;
        const double SechSquared = KD < 20. ? 1. / FMath::Square(FMath::Cosh(KD)) : 0.;
        const double Derivative = .5 * G * (Tanh + KD * SechSquared) / Omega;
        return FMath::Max(0., 2. * Energy * FMath::Exp(-.0001*K*K) * FMath::Abs(Derivative) / K * FMath::Square(Tau/Band.PatchLength));
    }

    bool IsReferenceVisualProfile(const UOceanSpectrumProfile* Profile)
    {
        return Profile && (Profile->GetName().Equals(TEXT("DA_DockWater"), ESearchCase::IgnoreCase)
            || Profile->GetName().Equals(TEXT("DA_SolomonWater"), ESearchCase::IgnoreCase));
    }

    double ReferenceCrossSeaScale(const UOceanSpectrumProfile* Profile)
    {
        if (!IsReferenceVisualProfile(Profile)) return 0.;
        static const double Value = [] { float V = 0.f; FParse::Value(FCommandLine::Get(), TEXT("OceanCrossSea="), V); return double(FMath::Clamp(V, 0.f, 1.f)); }();
        return Value;
    }

    double ReferenceMotionScale(const UOceanSpectrumProfile* Profile)
    {
        if (!IsReferenceVisualProfile(Profile)) return 1.;
        static const double Value = [] { float V = 1.f; FParse::Value(FCommandLine::Get(), TEXT("OceanMotionScale="), V); return double(FMath::Clamp(V, .25f, 1.5f)); }();
        return Value;
    }

    // Apply a continuous macro-scale domain warp before each periodic FFT lookup.
    // Work in double precision so buoyancy remains stable far from the world origin.
    FVector2d WarpMacroOceanCoordinate(const FVector2d& Position, double UnitCentimeters, double Strength)
    {
        if (Strength <= 0.) return Position;
        const double WorldX = Position.X * UnitCentimeters;
        const double WorldY = Position.Y * UnitCentimeters;
        const double A = Tau * FMath::Fmod(WorldX / 43000. + WorldY / 71000., 1.);
        const double B = Tau * FMath::Fmod(WorldX / 67000. - WorldY / 51000., 1.);
        const double C = Tau * FMath::Fmod(WorldX / 181000. + WorldY / 257000., 1.);
        const FVector2d WarpCentimeters(
            2400. * FMath::Sin(A) + 1300. * FMath::Sin(B + 1.2) + 1500. * FMath::Sin(C + .4),
            2200. * FMath::Cos(B) + 1000. * FMath::Cos(A - .7) + 1300. * FMath::Cos(C - 1.1));
        return Position + WarpCentimeters * (Strength / UnitCentimeters);
    }

    UTextureRenderTarget2D* CreateField(UObject* Owner, TextureGroup SamplerGroup = TEXTUREGROUP_RenderTarget)
    {
        UTextureRenderTarget2D* Target = NewObject<UTextureRenderTarget2D>(Owner);
        Target->ClearColor = FLinearColor::Black;
        Target->bCanCreateUAV = true;
        Target->bSupportsUAV = true;
        Target->bAutoGenerateMips = true;
        Target->AddressX = TA_Wrap; Target->AddressY = TA_Wrap;
        Target->MipsAddressU = TA_Wrap; Target->MipsAddressV = TA_Wrap;
        Target->Filter = SamplerGroup == TEXTUREGROUP_RenderTarget ? TF_Trilinear : TF_Default;
        Target->LODGroup = SamplerGroup;
        Target->InitCustomFormat(SpectrumResolution, SpectrumResolution, PF_FloatRGBA, true);
        Target->UpdateResourceImmediate(true);
        return Target;
    }
}

const FNavalDockContrastSettings* UOceanSpectrumProfile::ActiveDockContrast() const
{
    return Daylight.DockContrast.AmbientSH.Num() == 7
        && !FParse::Param(FCommandLine::Get(), TEXT("LegacyCloudContrast"))
        && !FParse::Param(FCommandLine::Get(), TEXT("LegacyWaterOptics"))
        && !FParse::Param(FCommandLine::Get(), TEXT("LegacyWaterLighting"))
        ? &Daylight.DockContrast : nullptr;
}

FLinearColor UOceanSpectrumProfile::SceneSolarAngles() const
{
    if (!Daylight.SkyMaterial) return SolarAngles;
    const FNavalDockContrastSettings* Dock = ActiveDockContrast();
    const FLinearColor Native = Dock ? Dock->SolarAngles : Daylight.SolarAngles;
    // Convert the native incoming ray to UE (Z,-X,Y) and reverse it toward the light.
    return FLinearColor(180.f - Native.R, Native.G, Native.B, Native.A);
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
    if (IsReferenceVisualProfile(Profile))
    {
        // query_displacements_cs samples the authored DDS red channel at mip 1.
        // The packaged CPU copy avoids depending on the renderer's texture format
        // or whether the texture bulk data stays resident after the GPU upload.
        TArray<uint8> MipData;
        const FString MipPath = FPaths::ProjectContentDir() / TEXT("Naval/OceanV2/CPU/waves_variation_mip1.bin");
        int32 Dimensions[2] = {};
        constexpr int32 HeaderBytes = sizeof(Dimensions);
        if (FFileHelper::LoadFileToArray(MipData, *MipPath) && MipData.Num() >= HeaderBytes)
        {
            FMemory::Memcpy(Dimensions, MipData.GetData(), HeaderBytes);
            const int32 PixelCount = MipData.Num() - HeaderBytes;
            if (Dimensions[0] > 0 && Dimensions[1] > 0 && int64(Dimensions[0]) * Dimensions[1] == PixelCount)
            {
                SourceVariationMipRed.Append(MipData.GetData() + HeaderBytes, PixelCount);
                SourceVariationMipWidth = Dimensions[0];
                SourceVariationMipHeight = Dimensions[1];
            }
        }
        if (SourceVariationMipRed.IsEmpty())
            UE_LOG(LogTemp, Warning, TEXT("Missing or invalid original query mip: %s"), *MipPath);
        UE_LOG(LogTemp, Display, TEXT("OCEAN_SOURCE_QUERY variation_mip=%dx%d mode=%s"),
            SourceVariationMipWidth, SourceVariationMipHeight,
            SourceVariationMipRed.IsEmpty() ? TEXT("native_band0_unmodulated") : TEXT("native_band0"));
    }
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
    const double CrossSea = ReferenceCrossSeaScale(Profile);
    const bool bSourceAnisotropy = IsReferenceVisualProfile(Profile)
        && !FParse::Param(FCommandLine::Get(), TEXT("OceanSourceTrilinear"));
    if (bSourceAnisotropy)
    {
        const UTextureLODSettings* LodSettings = UDeviceProfileManager::Get().GetActiveProfile()->GetTextureLODSettings();
        UE_LOG(LogTemp, Display, TEXT("OCEAN_SOURCE_GRADIENT_SAMPLERS long_medium=%d short=%d"),
            LodSettings->GetTextureLODGroup(TEXTUREGROUP_Project01).MaxAniso,
            LodSettings->GetTextureLODGroup(TEXTUREGROUP_Project02).MaxAniso);
    }
    for (int BandIndex = 0; BandIndex < Count; ++BandIndex)
    {
        const FNavalSpectrumBand& Band = Profile->Bands[BandIndex];
        // Preserve the broad native swell while crossing progressively more
        // of the medium and short crests. A CLI value of .5 gives .15/.30/.50.
        const double BandCrossSea = CrossSea * (BandIndex == 0 ? .30 : BandIndex == 1 ? .60 : 1.0);
        const double LowK = Profile->bUseSourceBandWindows
            ? (BandIndex == 0 ? .0001 : Tau * Profile->SpectrumIntersection / Band.PatchLength)
            : Tau / Band.MaximumWaveLength;
        const double HighK = Profile->bUseSourceBandWindows
            ? (BandIndex+1 < Count ? Tau * Profile->SpectrumIntersection / Profile->Bands[BandIndex+1].PatchLength : 9999.0)
            : Tau / Band.MinimumWaveLength;
        TArray<FVector2f> H0;
        H0.SetNumZeroed(SpectrumResolution*SpectrumResolution);
        FRandomStream Random(Profile->Seed + BandIndex*7919);
        double NativeBandPower = 0., MixedBandPower = 0.;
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
            double NativeDensity = SpectrumDensity(K, Theta, Band, *Profile, 0.);
            double CrossDensity = BandCrossSea > 0.
                ? SpectrumDensity(K, Theta, Band, *Profile, 1.) : NativeDensity;
            if (Profile->bUseSourceBandWindows && BandIndex == 0 && Profile->LargeWave.Amplitude > 0)
            {
                FNavalSpectrumBand Large = Profile->LargeWave;
                Large.PatchLength = Band.PatchLength;
                const double LargeNative = SpectrumDensity(K, Theta, Large, *Profile, 0.);
                NativeDensity += LargeNative;
                CrossDensity += BandCrossSea > 0.
                    ? SpectrumDensity(K, Theta, Large, *Profile, 1.)
                    : LargeNative;
            }
            const double Density = FMath::Lerp(NativeDensity, CrossDensity, BandCrossSea);
            const double Amplitude = FMath::Sqrt(Density) * Profile->HeightScale;
            FVector2f Gaussian;
            if (Profile->bUseSourceBandWindows)
            {
                Gaussian = SourceSpectrumGaussian(SX, SY);
            }
            else
            {
                const double Radius = FMath::Sqrt(-2. * FMath::Loge(FMath::Max(1.e-7, double(Random.FRand()))));
                const double Angle = Tau * Random.FRand();
                Gaussian = FVector2f(Radius * FMath::Cos(Angle), Radius * FMath::Sin(Angle));
            }
            H0[Y*SpectrumResolution+X] = Gaussian * float(Amplitude);
            const double GaussianPower = Gaussian.SizeSquared();
            NativeBandPower += NativeDensity * GaussianPower;
            MixedBandPower += Density * GaussianPower;
        }
        // The finite 256-square FFT lattice is not rotationally invariant.
        // Match each realized band's RMS to its native counterpart using the
        // same Gaussian draws, without changing the crossing distribution.
        float CrossEnergyGain = 1.f;
        if (BandCrossSea > 0. && MixedBandPower > 0.)
        {
            CrossEnergyGain = float(FMath::Sqrt(NativeBandPower/MixedBandPower));
            for (FVector2f& Value : H0) Value *= CrossEnergyGain;
        }
        UE_LOG(LogTemp,Display,TEXT("OCEAN_CROSS_SEA band=%d fraction=%.2f rms_gain=%.5f"),
            BandIndex,BandCrossSea,CrossEnergyGain);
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
        TextureGroup GradientSampler = TEXTUREGROUP_RenderTarget;
        if (bSourceAnisotropy)
            GradientSampler = BandIndex == 2 ? TEXTUREGROUP_Project02 : TEXTUREGROUP_Project01;
        GradientA.Add(CreateField(this, GradientSampler));
        GradientB.Add(CreateField(this, GradientSampler));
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
    SimulationTime=GetWorld()->GetTimeSeconds()*Profile->WaveTimeScale*ReferenceMotionScale(Profile);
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
    // Wake ribbon and bow-foam materials also use the ocean WPO expression;
    // they receive ApplyToMaterial without the ocean-only appearance setup.
    Material->SetVectorParameterValue(TEXT("SourceVariation"),Profile->Variation);
    Material->SetVectorParameterValue(TEXT("SourceVariationExtra"),Profile->VariationExtra);
    Material->SetScalarParameterValue(TEXT("SourceFidelity"),IsReferenceVisualProfile(Profile) ? 1.f : 0.f);
    float MacroWarpStrength = IsReferenceVisualProfile(Profile) ? 0.f : 1.f;
    FParse::Value(FCommandLine::Get(), TEXT("OceanMacroWarp="), MacroWarpStrength);
    Material->SetScalarParameterValue(TEXT("MacroWarpStrength"),FMath::Clamp(MacroWarpStrength,0.f,1.f));
}

void USpectralOceanComponent::ApplyAppearance(UMaterialInstanceDynamic* Material) const
{
    if (!Material || !Profile) return;
    const FString ProfileName = Profile->GetName();
    const bool bSourceProfile = ProfileName.Equals(TEXT("DA_DockWater"), ESearchCase::IgnoreCase)
        || ProfileName.Equals(TEXT("DA_SolomonWater"), ESearchCase::IgnoreCase);
    if (Profile->ReflectionProbe)
    {
        Material->SetTextureParameterValue(TEXT("SourceReflectionProbe"), Profile->ReflectionProbe);
        Material->SetTextureParameterValue(TEXT("SourceEnvironmentProbe"), Profile->ReflectionProbe);
    }
    Material->SetVectorParameterValue(TEXT("SourceVariation"), Profile->Variation);
    Material->SetVectorParameterValue(TEXT("SourceVariationExtra"), Profile->VariationExtra);
    Material->SetVectorParameterValue(TEXT("SourceFoamSurface"), Profile->FoamSurface);
    Material->SetVectorParameterValue(TEXT("SourceFoamSubsurfaceRamps"), Profile->FoamSubsurfaceRamps);
    Material->SetVectorParameterValue(TEXT("SourceFoamSubsurfaceParams"), Profile->FoamSubsurfaceParams);
    Material->SetScalarParameterValue(TEXT("SourceFoamHats"), Profile->FoamHats);
    const bool bHasSourceFoamSH = Profile->FoamSH.Num() == 7;
    Material->SetScalarParameterValue(TEXT("SourceFoamSHEnabled"), bHasSourceFoamSH ? 1.f : 0.f);
    if (bHasSourceFoamSH)
        for (int32 Index = 0; Index < 7; ++Index)
            Material->SetVectorParameterValue(FName(*FString::Printf(TEXT("SourceFoamSH%d"), Index)), Profile->FoamSH[Index]);
    Material->SetVectorParameterValue(TEXT("FoamFilaments"), Profile->FoamFilaments);
    // Material-only detail: preserve the source FFT displacement and physics.
    // The source shader has no independent normal map; reuse its third FFT
    // gradient at a denser footprint so visual scale can be A/B checked.
    float RippleStrength = 0.f;
    float RippleFrequency = bSourceProfile ? 2.f : 1.f;
    FParse::Value(FCommandLine::Get(), TEXT("RippleStrength="), RippleStrength);
    FParse::Value(FCommandLine::Get(), TEXT("RippleFrequency="), RippleFrequency);
    RippleStrength = FMath::Clamp(RippleStrength, 0.f, 1.f);
    RippleFrequency = FMath::Clamp(RippleFrequency, 1.f, 3.f);
    // UE visual adapter: independent 23 m crossed slopes break directional
    // reflection bands without changing FFT displacement or buoyancy.
    float OceanCrossSlope = 0.f;
    FParse::Value(FCommandLine::Get(), TEXT("OceanCrossSlope="), OceanCrossSlope);
    OceanCrossSlope = FMath::Clamp(OceanCrossSlope, 0.f, .4f);
    Material->SetVectorParameterValue(TEXT("WaterDetailStrength"), bSourceProfile
        ? FLinearColor(OceanCrossSlope, OceanCrossSlope * .25f, RippleStrength, RippleFrequency)
        : FLinearColor(.32f, .10f, 0.f, 0.f));
    float MacroWarpStrength = bSourceProfile ? 0.f : 1.f;
    FParse::Value(FCommandLine::Get(), TEXT("OceanMacroWarp="), MacroWarpStrength);
    Material->SetScalarParameterValue(TEXT("MacroWarpStrength"), FMath::Clamp(MacroWarpStrength, 0.f, 1.f));
    float OceanVertexFilter = bSourceProfile ? 1.f : 0.f;
    FParse::Value(FCommandLine::Get(), TEXT("OceanVertexFilter="), OceanVertexFilter);
    Material->SetScalarParameterValue(TEXT("OceanVertexFilter"), FMath::Clamp(OceanVertexFilter, 0.f, 1.f));
    // UE light-unit adapter. The authored sunGlitterIntensity remains unchanged.
    float SourceSolarGlitterGain = 1.f;
    FParse::Value(FCommandLine::Get(), TEXT("SourceSolarGlitterGain="), SourceSolarGlitterGain);
    SourceSolarGlitterGain = FMath::Clamp(SourceSolarGlitterGain, 1.f, 8.f);
    Material->SetScalarParameterValue(TEXT("SolarGlitterGain"), bSourceProfile ? SourceSolarGlitterGain : 4.8f);
    if (bSourceProfile) UE_LOG(LogTemp, Display, TEXT("OCEAN_GLITTER_ADAPTER gain=%.3f authored_intensity=%.4f"),
        SourceSolarGlitterGain, Profile->GlitterIntensity);
    Material->SetScalarParameterValue(TEXT("SourceFidelity"), bSourceProfile ? 1.f : 0.f);
    float SourceOpticsDebug = 0.f;
    FParse::Value(FCommandLine::Get(), TEXT("SourceOpticsDebug="), SourceOpticsDebug);
    Material->SetScalarParameterValue(TEXT("SourceOpticsDebug"), FMath::Clamp(SourceOpticsDebug, 0.f, 15.f));
    float SourceReflectionMipBias = 0.f;
    FParse::Value(FCommandLine::Get(), TEXT("SourceReflectionMipBias="), SourceReflectionMipBias);
    Material->SetScalarParameterValue(TEXT("SourceReflectionMipBias"),
        FMath::Clamp(SourceReflectionMipBias, -3.f, 3.f));
    float OceanFarFresnelIntegration = 0.f;
    float OceanAngularLobe = 0.f;
    FParse::Value(FCommandLine::Get(), TEXT("OceanFarFresnelIntegration="), OceanFarFresnelIntegration);
    FParse::Value(FCommandLine::Get(), TEXT("OceanAngularLobe="), OceanAngularLobe);
    Material->SetScalarParameterValue(TEXT("OceanFarFresnelIntegration"),
        FMath::Clamp(OceanFarFresnelIntegration, 0.f, 1.f));
    Material->SetScalarParameterValue(TEXT("OceanAngularLobe"),
        FMath::Clamp(OceanAngularLobe, 0.f, 1.f));
    float FoamDebug = 0.f, FoamStyle = bSourceProfile ? 0.f : 1.f;
    FParse::Value(FCommandLine::Get(), TEXT("FoamDebug="), FoamDebug);
    FParse::Value(FCommandLine::Get(), TEXT("FoamStyle="), FoamStyle);
    Material->SetScalarParameterValue(TEXT("FoamDebug"), FMath::Clamp(FoamDebug, 0.f, 6.f));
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
    Material->SetVectorParameterValue(TEXT("SourceSubsurfaceSun"), Profile->SourceSubsurfaceSun);
    Material->SetVectorParameterValue(TEXT("SourceSubsurfaceEnv"), Profile->SourceSubsurfaceEnv);
    Material->SetVectorParameterValue(TEXT("SourceSubsurfaceColor"), Profile->SourceSubsurfaceColor);
    float NearTransmission = .08f;
    FParse::Value(FCommandLine::Get(), TEXT("SourceNearTransmission="), NearTransmission);
    Material->SetScalarParameterValue(TEXT("SourceNearTransmission"), FMath::Clamp(NearTransmission, 0.f, .2f));
    float SourceBodyGain = .30f;
    FParse::Value(FCommandLine::Get(), TEXT("SourceBodyGain="), SourceBodyGain);
    Material->SetScalarParameterValue(TEXT("SourceBodyGain"), FMath::Clamp(SourceBodyGain, .05f, 1.f));
    // UE deep-water in-scattering adapter for the unavailable pre-water scene colour.
    float SourceWaterFloorGain = 1.6f;
    FParse::Value(FCommandLine::Get(), TEXT("SourceWaterFloorGain="), SourceWaterFloorGain);
    SourceWaterFloorGain = FMath::Clamp(SourceWaterFloorGain, .5f, 2.5f);
    Material->SetVectorParameterValue(TEXT("DeepWaterFloor"), FLinearColor(
        .015f * SourceWaterFloorGain, .025f * SourceWaterFloorGain,
        .030f * SourceWaterFloorGain, 1.f));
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
    Time *= Profile->WaveTimeScale*ReferenceMotionScale(Profile);
    UpdatePhysicsPhases(Time);
    if (IsReferenceVisualProfile(Profile) && !Profile->Bands.IsEmpty())
    {
        // Native query_displacements_cs_000: unwarped band 0, variation mip 1,
        // four inverse-horizontal iterations, then one height lookup. The CPU
        // evaluates retained Fourier modes in place of sampling the GPU mip.
        const double UnitCm = FMath::Max(1., double(Profile->SpectrumUnitCentimeters));
        const FVector2d Desired(Position.X / UnitCm, Position.Y / UnitCm);
        FVector Camera = FVector::ZeroVector;
        if (UWorld* World = GetWorld())
            if (APlayerController* Controller = World->GetFirstPlayerController())
            {
                FRotator Rotation;
                Controller->GetPlayerViewPoint(Camera, Rotation);
            }
        const double HeightRamp = FMath::Clamp(FMath::Abs(double(Camera.Z)) / 450000. - .1, 0., 1.);
        auto VariationAmplitude = [this, UnitCm, HeightRamp](const FVector2d& Point)
        {
            if (SourceVariationMipRed.IsEmpty()) return 1.;
            const double Scale = double(Profile->Variation.A) * .001 * UnitCm / 1500.;
            const double U = -Point.Y * Scale * SourceVariationMipWidth - .5;
            const double V = Point.X * Scale * SourceVariationMipHeight - .5;
            const int32 X0 = FMath::FloorToInt(U), Y0 = FMath::FloorToInt(V);
            const double FX = U - X0, FY = V - Y0;
            auto Red = [this](int32 X, int32 Y)
            {
                X = (X % SourceVariationMipWidth + SourceVariationMipWidth) % SourceVariationMipWidth;
                Y = (Y % SourceVariationMipHeight + SourceVariationMipHeight) % SourceVariationMipHeight;
                return double(SourceVariationMipRed[Y * SourceVariationMipWidth + X]) / 255.;
            };
            const double Raw = FMath::Lerp(FMath::Lerp(Red(X0,Y0),Red(X0+1,Y0),FX),
                FMath::Lerp(Red(X0,Y0+1),Red(X0+1,Y0+1),FX),FY);
            const double Var = FMath::Clamp(Raw + double(Profile->Variation.R), 0., 1.);
            const double Threshold = FMath::Max(.000001, double(Profile->Variation.B));
            const double Low = Threshold * double(Profile->VariationExtra.G);
            const double T = FMath::Clamp((Var - Low) / FMath::Max(.000001, Threshold - Low), 0., 1.);
            const double Ramp = T * T * (3. - 2. * T);
            const double Power = FMath::Lerp(double(Profile->Variation.G), 1.,
                FMath::Clamp(Ramp + HeightRamp, 0., 1.));
            return FMath::Pow(FMath::Max(Var, 1.e-6), Power);
        };
        auto Displacement = [this](const FVector2d& Point, double& Height)
        {
            const double Period = FMath::Max(1., double(Profile->Bands[0].PatchLength));
            const FVector2d Wrapped(FMath::Fmod(Point.X, Period), FMath::Fmod(Point.Y, Period));
            FVector2d Horizontal = FVector2d::ZeroVector;
            Height = 0.;
            for (int32 Index = 0; Index < PhysicsModes.Num(); ++Index)
            {
                const FMode& Mode = PhysicsModes[Index];
                if (Mode.BandIndex != 0) continue;
                const FPhysicsPhase& Phase = PhysicsPhases[Index];
                float S, C;
                FMath::SinCos(&S, &C, float(double(Mode.K.X) * Wrapped.X
                    + double(Mode.K.Y) * Wrapped.Y));
                const double Choppy = (Phase.Real * S + Phase.Imag * C) * Phase.ChoppyOverK;
                Horizontal.X += Mode.K.X * Choppy;
                Horizontal.Y += Mode.K.Y * Choppy;
                Height += Phase.Real * C - Phase.Imag * S;
            }
            return Horizontal;
        };
        FVector2d Undisplaced = Desired;
        double UnusedHeight = 0.;
        for (int Iteration = 0; Iteration < 4; ++Iteration)
            Undisplaced = Desired - Displacement(Undisplaced, UnusedHeight)
                * VariationAmplitude(Undisplaced);
        double Height = 0.;
        Displacement(Undisplaced, Height);
        return Height * VariationAmplitude(Undisplaced) * UnitCm;
    }
    static const double MacroWarpStrength = []
    {
        float Value = 1.f;
        FParse::Value(FCommandLine::Get(), TEXT("OceanMacroWarp="), Value);
        return double(FMath::Clamp(Value, 0.f, 1.f));
    }();
    const double UnitCentimeters = FMath::Max(1., double(Profile->SpectrumUnitCentimeters));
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
        WrappedPosition(WarpMacroOceanCoordinate(Undisplaced, UnitCentimeters, MacroWarpStrength), Wrapped);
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
    WrappedPosition(WarpMacroOceanCoordinate(Undisplaced, UnitCentimeters, MacroWarpStrength), Wrapped);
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
