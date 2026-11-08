#include "OceanPlanarCapture.h"

#include "Camera/CameraTypes.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "Engine/World.h"
#include "HAL/IConsoleManager.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Math/Float16Color.h"
#include "Math/InverseRotationMatrix.h"
#include "Math/PerspectiveMatrix.h"
#include "Math/RotationMatrix.h"
#include "Math/TranslationMatrix.h"
#include "TextureResource.h"

DEFINE_LOG_CATEGORY_STATIC(LogOceanPlanarCapture, Log, All);

namespace
{
    FVector ReflectVectorAcrossWater(const FVector& V)
    {
        return FVector(V.X, V.Y, -V.Z);
    }

    FLinearColor PackVector(const FVector& V, float W = 0.f)
    {
        return FLinearColor(static_cast<float>(V.X), static_cast<float>(V.Y), static_cast<float>(V.Z), W);
    }
}

UOceanPlanarCaptureComponent::UOceanPlanarCaptureComponent()
{
    PrimaryComponentTick.bCanEverTick = false;
    bCaptureEveryFrame = false;
    bCaptureOnMovement = false;
    bAlwaysPersistRenderingState = false;
    bRenderInMainRenderer = false;
    bMainViewFamily = false;
    bMainViewCamera = false;
    bMainViewResolution = false;
    bIgnoreScreenPercentage = true;
    bUseRayTracingIfEnabled = false;
    PrimitiveRenderMode = ESceneCapturePrimitiveRenderMode::PRM_RenderScenePrimitives;
    CaptureSource = ESceneCaptureSource::SCS_SceneColorHDR;
    CompositeMode = ESceneCaptureCompositeMode::SCCM_Overwrite;
    ProjectionType = ECameraProjectionMode::Perspective;
    bUseCustomProjectionMatrix = true;
    bOverride_CustomNearClippingPlane = true;
    CustomNearClippingPlane = 10.f;
    PostProcessBlendWeight = 0.f;
    LODDistanceFactor = 1.f;
    ProfilingEventName = TEXT("OceanPlanarGeometry");
    ConfigureShowFlags();
}

void UOceanPlanarCaptureComponent::ConfigureShowFlags()
{
    // Retain sky LIGHTING on ships/islands, but no sky/fog pixels: the source probe supplies that background.
    ShowFlags.SetAtmosphere(false);
    ShowFlags.SetCloud(false);
    ShowFlags.SetFog(false);
    ShowFlags.SetVolumetricFog(false);
    ShowFlags.SetScreenSpaceReflections(false);
    ShowFlags.SetPostProcessing(false);
    ShowFlags.SetEyeAdaptation(false);
    ShowFlags.SetBloom(false);
    ShowFlags.SetMotionBlur(false);
    ShowFlags.SetAntiAliasing(false);
    ShowFlags.SetTemporalAA(false);
}

void UOceanPlanarCaptureComponent::SetExcludedPrimitives(TConstArrayView<UPrimitiveComponent*> Primitives)
{
    ClearHiddenComponents();
    bExclusionsConfigured = false;
    for (UPrimitiveComponent* Primitive : Primitives)
    {
        if (IsValid(Primitive))
        {
            HideComponent(Primitive);
            bExclusionsConfigured = true;
        }
    }
    // An unconfigured capture must not render the material that samples its own target.
    if (!bExclusionsConfigured)
    {
        ReflectionView.bValid = false;
    }
}

bool UOceanPlanarCaptureComponent::EnsureTarget(int32 Width, int32 Height)
{
    if (!GetWorld() || !IsRegistered())
    {
        return false;
    }
    if (ReflectionTarget && ReflectionTarget->SizeX == Width && ReflectionTarget->SizeY == Height)
    {
        return true;
    }
    if (!ReflectionTarget)
    {
        ReflectionTarget = NewObject<UTextureRenderTarget2D>(this, NAME_None, RF_Transient);
    }
    ReflectionTarget->ClearColor = FLinearColor(0.f, 0.f, 0.f, 1.f);
    ReflectionTarget->bAutoGenerateMips = true;
    ReflectionTarget->MipsSamplerFilter = TF_Trilinear;
    ReflectionTarget->MipsAddressU = TA_Clamp;
    ReflectionTarget->MipsAddressV = TA_Clamp;
    ReflectionTarget->AddressX = TA_Clamp;
    ReflectionTarget->AddressY = TA_Clamp;
    ReflectionTarget->Filter = TF_Trilinear;
    ReflectionTarget->bForceLinearGamma = true;
    ReflectionTarget->InitCustomFormat(Width, Height, PF_FloatRGBA, true);
    ReflectionTarget->UpdateResourceImmediate(true);
    TextureTarget = ReflectionTarget;
    return true;
}

bool UOceanPlanarCaptureComponent::CaptureReflection(const FMinimalViewInfo& MainView,
    float SeaLevelCm, int32 Width, int32 Height, float FarPlaneDistanceCm)
{
    ReflectionView.bValid = false;
    if (!bExclusionsConfigured || MainView.ProjectionMode != ECameraProjectionMode::Perspective ||
        MainView.Location.ContainsNaN() || MainView.Rotation.ContainsNaN() ||
        !FMath::IsFinite(MainView.FOV) || !FMath::IsFinite(SeaLevelCm))
    {
        return false;
    }
    Width = FMath::Clamp(Width, 64, 4096);
    if (Height <= 0)
    {
        const float Aspect = FMath::IsFinite(MainView.AspectRatio) && MainView.AspectRatio > .1f
            ? MainView.AspectRatio : 16.f / 9.f;
        Height = FMath::RoundToInt(Width / Aspect);
    }
    Height = FMath::Clamp(Height, 64, 4096);
    if (!EnsureTarget(Width, Height))
    {
        return false;
    }

    const FRotationMatrix MainRotation(MainView.Rotation);
    const FVector ReflectedForward = ReflectVectorAcrossWater(MainRotation.GetUnitAxis(EAxis::X));
    const FVector ReflectedUp = ReflectVectorAcrossWater(MainRotation.GetUnitAxis(EAxis::Z));
    // A reflection has determinant -1; a component rotation must have determinant +1.
    // MakeFromXZ preserves reflected forward/up and reverses reflected right. Publishing
    // this actual basis makes projected lookup exact without a negative projection/culling hack.
    const FRotator CaptureRotation = FRotationMatrix::MakeFromXZ(ReflectedForward, ReflectedUp).Rotator();
    const FRotationMatrix ActualRotation(CaptureRotation);
    FVector CaptureOrigin = MainView.Location;
    CaptureOrigin.Z = 2.0 * SeaLevelCm - CaptureOrigin.Z;
    SetWorldLocationAndRotation(CaptureOrigin, CaptureRotation);
    SetWorldScale3D(FVector::OneVector);

    FOVAngle = FMath::Clamp(MainView.FOV, 5.f, 150.f);
    Overscan = 0.f;
    const double HalfFOV = FMath::DegreesToRadians(static_cast<double>(FOVAngle)) * .5;
    const double Aspect = static_cast<double>(Width) / Height;
    const double NearPlane = FMath::Max(static_cast<double>(CustomNearClippingPlane), 1.0);
    CustomProjectionMatrix = FReversedZPerspectiveMatrix(HalfFOV, HalfFOV, 1.0, Aspect, NearPlane, NearPlane);

    // This project setting cannot change at runtime; avoid a console lookup on
    // every reflection capture (and its repeated failed-lookup warning).
    static const IConsoleVariable* ClipSupport = IConsoleManager::Get().FindConsoleVariable(TEXT("r.SupportGlobalClipPlane"));
    bEnableClipPlane = ClipSupport && ClipSupport->GetInt() != 0;
    ClipPlaneBase = FVector(0.0, 0.0, SeaLevelCm);
    ClipPlaneNormal = FVector::UpVector;
    if (!bLoggedClipPolicy)
    {
        UE_LOG(LogOceanPlanarCapture, Display, TEXT("OCEAN_PLANAR_ADAPTER clip=%d HDR=linear alpha=inverse-opacity mips=generated; sky and water excluded. %s"),
            bEnableClipPlane ? 1 : 0,
            bEnableClipPlane ? TEXT("Global plane clipping available.") : TEXT("Global clipping unavailable: submerged geometry is not plane-clipped; project configuration is unchanged."));
        bLoggedClipPolicy = true;
    }

    ReflectionView.Origin = CaptureOrigin;
    ReflectionView.Forward = ActualRotation.GetUnitAxis(EAxis::X);
    ReflectionView.Right = ActualRotation.GetUnitAxis(EAxis::Y);
    ReflectionView.Up = ActualRotation.GetUnitAxis(EAxis::Z);
    ReflectionView.ProjectionScale = FVector2D(CustomProjectionMatrix.M[0][0], CustomProjectionMatrix.M[1][1]);
    ReflectionView.SeaLevelCm = SeaLevelCm;
    ReflectionView.Size = FIntPoint(Width, Height);
    ReflectionView.MipCount = FMath::FloorLog2(static_cast<uint32>(FMath::Max(Width, Height))) + 1;
    const float FarDistance = FMath::IsFinite(FarPlaneDistanceCm) ? FMath::Max(FarPlaneDistanceCm, 100.f) : 2000000.f;
    ReflectionView.FarPlaneCenter = CaptureOrigin + ReflectionView.Forward * FarDistance;
    const FMatrix UnrealToProjectionAxes(
        FPlane(0, 0, 1, 0), FPlane(1, 0, 0, 0), FPlane(0, 1, 0, 0), FPlane(0, 0, 0, 1));
    ReflectionView.WorldToClip = FTranslationMatrix(-CaptureOrigin) *
        FInverseRotationMatrix(CaptureRotation) * UnrealToProjectionAxes * CustomProjectionMatrix;
    ReflectionView.bValid = true;
    // Explicit rendering means no transform-triggered second capture and no capture tick recursion.
    CaptureScene();
    return true;
}

bool UOceanPlanarCaptureComponent::ProjectWorldToUV(const FVector& WorldPosition, FVector2D& OutUV) const
{
    OutUV = FVector2D(-1.0, -1.0);
    if (!ReflectionView.bValid)
    {
        return false;
    }
    const FVector Delta = WorldPosition - ReflectionView.Origin;
    const double Depth = FVector::DotProduct(Delta, ReflectionView.Forward);
    if (Depth <= UE_SMALL_NUMBER)
    {
        return false;
    }
    OutUV.X = .5 + .5 * FVector::DotProduct(Delta, ReflectionView.Right) * ReflectionView.ProjectionScale.X / Depth;
    OutUV.Y = .5 - .5 * FVector::DotProduct(Delta, ReflectionView.Up) * ReflectionView.ProjectionScale.Y / Depth;
    return OutUV.X >= 0.0 && OutUV.X <= 1.0 && OutUV.Y >= 0.0 && OutUV.Y <= 1.0;
}

void UOceanPlanarCaptureComponent::ApplyToMaterial(UMaterialInstanceDynamic* Material) const
{
    if (!Material)
    {
        return;
    }
    if (ReflectionTarget)
    {
        Material->SetTextureParameterValue(TEXT("PlanarReflectionRT"), ReflectionTarget);
    }
    Material->SetVectorParameterValue(TEXT("PlanarCaptureOrigin"), PackVector(ReflectionView.Origin));
    Material->SetVectorParameterValue(TEXT("PlanarCaptureForward"), PackVector(ReflectionView.Forward));
    Material->SetVectorParameterValue(TEXT("PlanarCaptureRight"), PackVector(ReflectionView.Right, ReflectionView.ProjectionScale.X));
    Material->SetVectorParameterValue(TEXT("PlanarCaptureUp"), PackVector(ReflectionView.Up, ReflectionView.ProjectionScale.Y));
    Material->SetVectorParameterValue(TEXT("PlanarCaptureFarPlane"), PackVector(ReflectionView.FarPlaneCenter));
    const float W = static_cast<float>(FMath::Max(1, ReflectionView.Size.X));
    const float H = static_cast<float>(FMath::Max(1, ReflectionView.Size.Y));
    Material->SetVectorParameterValue(TEXT("PlanarCaptureSize"), FLinearColor(W, H, 1.f / W, 1.f / H));
    Material->SetVectorParameterValue(TEXT("PlanarCaptureParams"), FLinearColor(
        ReflectionView.bValid ? 1.f : 0.f, static_cast<float>(ReflectionView.MipCount), ReflectionView.SeaLevelCm, bEnableClipPlane ? 1.f : 0.f));
}

bool UOceanPlanarCaptureComponent::ValidateProjection(FString& OutDetails) const
{
    if (!ReflectionView.bValid)
    {
        OutDetails = TEXT("capture has no valid view");
        return false;
    }
    const FOceanPlanarReflectionView& V = ReflectionView;
    const double Handedness = FVector::DotProduct(FVector::CrossProduct(V.Forward, V.Right), V.Up);
    double MaxError = 0.0;
    bool bPassed = FMath::Abs(Handedness - 1.0) < 1.e-6;
    for (const FVector2D Expected : { FVector2D(.5, .5), FVector2D(.25, .5), FVector2D(.75, .5), FVector2D(.5, .25), FVector2D(.5, .75) })
    {
        const double Distance = 10000.0;
        const FVector Point = V.Origin + V.Forward * Distance +
            V.Right * ((Expected.X - .5) * 2.0 * Distance / V.ProjectionScale.X) -
            V.Up * ((Expected.Y - .5) * 2.0 * Distance / V.ProjectionScale.Y);
        FVector2D UV;
        bPassed &= ProjectWorldToUV(Point, UV);
        const FVector4 Clip = V.WorldToClip.TransformFVector4(FVector4(Point, 1.0));
        const FVector2D MatrixUV(.5 + .5 * Clip.X / Clip.W, .5 - .5 * Clip.Y / Clip.W);
        MaxError = FMath::Max(MaxError, FMath::Max((UV - Expected).Size(), (MatrixUV - Expected).Size()));
    }
    bPassed &= MaxError < 1.e-6;
    OutDetails = FString::Printf(TEXT("handedness=%.9f maximumUVError=%.12f size=%dx%d mips=%d"),
        Handedness, MaxError, V.Size.X, V.Size.Y, V.MipCount);
    return bPassed;
}

bool UOceanPlanarCaptureComponent::ValidateCoverage(FString& OutDetails, bool bRequireMixedCoverage) const
{
    if (!ReflectionTarget || !ReflectionView.bValid)
    {
        OutDetails = TEXT("capture has no target or valid view");
        return false;
    }
    FTextureRenderTargetResource* Resource = ReflectionTarget->GameThread_GetRenderTargetResource();
    TArray<FFloat16Color> Pixels;
    if (!Resource || !Resource->ReadFloat16Pixels(Pixels, FReadSurfaceDataFlags(RCM_MinMax)) || Pixels.IsEmpty())
    {
        OutDetails = TEXT("HDR target readback failed");
        return false;
    }
    float MinAlpha = 1.f, MaxAlpha = 0.f, MaxHDR = 0.f;
    int32 Covered = 0, Background = 0, Invalid = 0;
    for (const FFloat16Color& P : Pixels)
    {
        const float A = P.A.GetFloat(), R = P.R.GetFloat(), G = P.G.GetFloat(), B = P.B.GetFloat();
        if (!FMath::IsFinite(A) || !FMath::IsFinite(R) || !FMath::IsFinite(G) || !FMath::IsFinite(B) || A < -.001f || A > 1.001f)
        {
            ++Invalid;
            continue;
        }
        MinAlpha = FMath::Min(MinAlpha, A);
        MaxAlpha = FMath::Max(MaxAlpha, A);
        MaxHDR = FMath::Max(MaxHDR, FMath::Max3(R, G, B));
        Covered += A < .99f ? 1 : 0;
        Background += A > .999f ? 1 : 0;
    }
    const bool bPassed = Invalid == 0 && (!bRequireMixedCoverage || (Covered > 0 && Background > 0));
    OutDetails = FString::Printf(TEXT("pixels=%d invAlpha=[%.6f,%.6f] covered=%d background=%d invalid=%d maxHDR=%.6f clip=%d"),
        Pixels.Num(), MinAlpha, MaxAlpha, Covered, Background, Invalid, MaxHDR, bEnableClipPlane ? 1 : 0);
    return bPassed;
}
