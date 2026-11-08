#pragma once

#include "CoreMinimal.h"
#include "Components/ActorComponent.h"
#include "Engine/DataAsset.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "GameFramework/HUD.h"
#include "GameFramework/GameModeBase.h"
#include "ShipSystems.generated.h"

class UStaticMeshComponent;
class UStaticMesh;
class UBoxComponent;
class UCameraComponent;
class USpringArmComponent;
class UAudioComponent;
class ANavalShip;

USTRUCT(BlueprintType)
struct FNavalMount
{
    GENERATED_BODY()
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FVector Position = FVector::ZeroVector;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float RestYaw = 0.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float TraverseLimit = 145.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) TObjectPtr<UStaticMesh> TurretMesh;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) TObjectPtr<UStaticMesh> BarrelMesh;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) FVector BarrelPivot = FVector(250, 0, 150);
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float BarrelLength = 1500.f;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float BarrelSpacing = 180.f;
};

UCLASS(BlueprintType)
class WARSHIPS_API UShipDefinition : public UDataAsset
{
    GENERATED_BODY()
public:
    UPROPERTY(EditAnywhere, BlueprintReadOnly) FString DisplayName = TEXT("GNEISENAU");
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TObjectPtr<UStaticMesh> HullMesh;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) TArray<FNavalMount> Mounts;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float MaxSpeedKnots = 32.f;
    // GameParams PGSB107_Gneisenau hull mass (kg).
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float WaterDisplacementMassKg = 40198000.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float MovementScale = 2.61f;
    // Ship meshes use 15 m/BW unit; ballistic/map distance uses 30 m/BW unit.
    // With real-size imported meshes, one displayed gameplay metre is 50 UE cm.
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float WorldCentimetersPerMeter = 50.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float EngineResponse = 18.f;
    // Authored response model; native GameParams engine ramp times are not velocity taus.
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float BrakingResponse = 11.7f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float ReverseResponse = 9.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float RudderShift = 14.7f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float TurningRadiusMeters = 830.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float MuzzleSpeedMeters = 820.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float ShellTimeScale = 2.75f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float ShellDrag = .000024f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float ReloadSeconds = 26.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float TurretDegreesPerSecond = 5.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float MaxRangeMeters = 12000.f;
    // Radius of the shell landing ellipse. Both axes grow with target range.
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Gunnery|Dispersion", meta=(ClampMin="0"))
    float MinimumDispersionMeters = 6.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Gunnery|Dispersion", meta=(ClampMin="0"))
    float LateralDispersionAtMaxRangeMeters = 65.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly, Category="Gunnery|Dispersion", meta=(ClampMin="0"))
    float LongitudinalDispersionAtMaxRangeMeters = 90.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float ShellDamage = 3000.f;
    UPROPERTY(EditAnywhere, BlueprintReadOnly) float MaxHealth = 30000.f;
};

UCLASS(ClassGroup=(Naval), meta=(BlueprintSpawnableComponent))
class WARSHIPS_API UShipMotionComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UShipMotionComponent();
    virtual void TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* Function) override;
    void ChangeGear(int Direction);
    void SetRudder(float Value) { RudderInput = Value; }
    void LockRudder(int Direction);
    /** Synchronize the integrator after an explicit orientation teleport. */
    void ResetHeadingAfterTeleport(float Degrees) { Heading = Degrees; YawRate = 0.f; }
    UFUNCTION(BlueprintPure) float GetSpeedKnots() const;
    UFUNCTION(BlueprintPure) float GetOrderedSpeedKnots() const;
    UFUNCTION(BlueprintPure) float GetOrderedRudder() const;
    FString GearName() const;
    UPROPERTY(BlueprintReadOnly) int Gear = 0;
    UPROPERTY(BlueprintReadOnly) float Rudder = 0.f;
    UPROPERTY(BlueprintReadOnly) float RudderInput = 0.f;
    UPROPERTY(BlueprintReadOnly) float LockedRudder = 0.f;
    UPROPERTY(BlueprintReadOnly) FVector Velocity = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) float YawRate = 0.f;
    UPROPERTY(EditAnywhere) bool bStationary = false;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) float HandlingResponseScale = 1.5f;
private:
    struct FWaterSamples
    {
        double Bow = 0.;
        double Stern = 0.;
        double Port = 0.;
        double Starboard = 0.;
    };
    void Step(float Dt, const FWaterSamples& Water);
    float Heading = 0.f;
    float HeaveVelocity = 0.f;
    bool bInitialized = false;
};

UCLASS(ClassGroup=(Naval), meta=(BlueprintSpawnableComponent))
class WARSHIPS_API UShipDamageComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UShipDamageComponent();
    virtual void BeginPlay() override;
    virtual void TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* Function) override;
    float Hit(float Damage, const FVector& WorldPoint);
    UPROPERTY(BlueprintReadOnly) float Health = 30000.f;
    UPROPERTY(BlueprintReadOnly) float Flooding = 0.f;
    UPROPERTY(BlueprintReadOnly) float SinkDepth = 0.f;
    UPROPERTY(BlueprintReadOnly) float ListAngle = 0.f;
    UPROPERTY(BlueprintReadOnly) bool bSinking = false;
};

USTRUCT()
struct FNavalGunState
{
    GENERATED_BODY()
    UPROPERTY() TObjectPtr<USceneComponent> YawPivot;
    UPROPERTY() TObjectPtr<USceneComponent> PitchPivot;
    float ReloadRemaining = 0.f;
    bool bCanBear = false;
    bool bAligned = false;
    bool bTrajectoryValid = false;
    bool bHasPredictedImpact = false;
    bool bImpactOnTerrain = false;
    float FlightSeconds = 0.f;
    float ImpactFlightSeconds = 0.f;
    FVector PredictedImpact = FVector::ZeroVector;
    FVector DisplayedImpact = FVector::ZeroVector;
    FVector LaunchVelocity = FVector::ZeroVector;
    float SolveCountdown = 0.f;
    float ImpactCountdown = 0.f;
};

UCLASS(ClassGroup=(Naval), meta=(BlueprintSpawnableComponent))
class WARSHIPS_API UShipFireControlComponent : public UActorComponent
{
    GENERATED_BODY()
public:
    UShipFireControlComponent();
    virtual void TickComponent(float Dt, ELevelTick TickType, FActorComponentTickFunction* Function) override;
    int FireSalvo(int MaxMounts = MAX_int32, TArray<uint8>* PendingMounts = nullptr);
    void RequestFire(bool bFullSalvo, bool bQueueUntilReady = false);
    void CancelPendingFire();
    bool HasQueuedFire() const { return PendingSalvoMounts.Contains(uint8(1)); }
    void BuildMounts();
    FVector Muzzle(int Mount, int Barrel) const;
    static bool SolveTrajectory(const FVector& DeltaCm, const UShipDefinition& Definition, FVector& Velocity, float& FlightSeconds);
    // X is cross-range radius, Y is along-range radius, in UE centimetres.
    static FVector2D DispersionRadiiCm(const UShipDefinition& Definition, double RangeCm);
    static void Integrate(FVector& Position, FVector& Velocity, float Dt, float Drag, float WorldUnitsPerMeter = 100.f);
    bool PredictImpact(const FVector& Start, const FVector& InitialVelocity, FVector& Impact, float& Seconds, bool& bTerrain) const;
    UPROPERTY(BlueprintReadOnly) FVector AimPoint = FVector::ZeroVector;
    UPROPERTY(BlueprintReadOnly) bool bValidSolution = false;
    bool bAimEnabled = true;
    UPROPERTY(BlueprintReadOnly) float FlightTime = 0.f;
    // Multiplies the authored mount rates without changing the ship data asset.
    UPROPERTY(EditAnywhere, BlueprintReadWrite, Category="Gunnery|Handling", meta=(ClampMin="0.1", ClampMax="4.0"))
    float TurretResponseMultiplier = 1.8f;
    UPROPERTY() TArray<FNavalGunState> Guns;
    bool bFiring = false;
private:
    bool bWasAimEnabled = true;
    FVector LastSolvedAim = FVector::ZeroVector;
    float RippleCountdown = 0.f;
    double FireRequestExpiry = -1.;
    int RequestedMounts = 0;
    int NextMount = 0;
    TArray<uint8> PendingSalvoMounts;
    FVector PendingAimPoint = FVector::ZeroVector;
    FRandomStream DispersionRandom = FRandomStream(1729);
};

UCLASS()
class WARSHIPS_API ANavalProjectile : public AActor
{
    GENERATED_BODY()
public:
    ANavalProjectile();
    virtual void Tick(float Dt) override;
    void Launch(ANavalShip* Source, const FVector& InitialVelocity);
    FVector GetFlightVelocity() const { return Velocity; }
    ANavalShip* GetShooter() const { return Shooter; }
private:
    UPROPERTY() TObjectPtr<ANavalShip> Shooter;
    UPROPERTY() TObjectPtr<UStaticMeshComponent> Tracer;
    FVector Velocity;
    float Age = 0.f;
};

UCLASS()
class WARSHIPS_API ANavalShip : public APawn
{
    GENERATED_BODY()
public:
    ANavalShip();
    virtual void BeginPlay() override;
    virtual void Tick(float Dt) override;
    virtual FVector GetVelocity() const override;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) TObjectPtr<UShipDefinition> Definition;
    UPROPERTY(EditAnywhere, BlueprintReadWrite) bool bEnemy = false;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly) TObjectPtr<UBoxComponent> HullCollision;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly) TObjectPtr<UStaticMeshComponent> HullVisual;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly) TObjectPtr<UShipMotionComponent> Motion;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly) TObjectPtr<UShipFireControlComponent> FireControl;
    UPROPERTY(VisibleAnywhere, BlueprintReadOnly) TObjectPtr<UShipDamageComponent> Damage;
    UPROPERTY(VisibleAnywhere) TObjectPtr<USpringArmComponent> CameraArm;
    UPROPERTY(VisibleAnywhere) TObjectPtr<UCameraComponent> Camera;
    UPROPERTY() TObjectPtr<UAudioComponent> EngineAudio;
    UPROPERTY() TArray<TObjectPtr<UStaticMeshComponent>> DetailMeshes;
    float LastDamage = 0.f;
    double LastHitTime = -10.;
    int TotalHits = 0;
    float TotalDamage = 0.f;
private:
    float WakeTimer = 0.f;
};

UCLASS()
class WARSHIPS_API ANavalPlayerController : public APlayerController
{
    GENERATED_BODY()
public:
    virtual void BeginPlay() override;
    virtual void SetupInputComponent() override;
    virtual void PlayerTick(float Dt) override;
    UPROPERTY() TObjectPtr<ANavalShip> LockedTarget;
    bool bBinocular = false;
    bool bFreeLook = false;
    bool bBridge = false;
    bool bTacticalMode = true;
    bool bNavigationActive = false;
    bool bNavigationBraking = false;
    bool bTacticalAimSet = false;
    FVector NavigationPoint = FVector::ZeroVector;
    FVector TacticalAimPoint = FVector::ZeroVector;
    FVector AimPoint;
    float GetScopeMagnification() const;
private:
    void ToggleControlMode();
    void TacticalGearUp();
    void TacticalGearDown();
    void TacticalFire();
    void TacticalCameraYaw(float Value);
    void TacticalPanForward(float Value);
    void TacticalPanRight(float Value);
    void TacticalCenter();
    void TacticalNavigate();
    void TacticalAim();
    void PitchModifierStart();
    void PitchModifierEnd();
    bool CursorWorldPoint(FVector& Point, ANavalShip*& HitShip) const;
    void UpdateNavigation(float Dt, ANavalShip& Ship);
    void UpdateTacticalCamera(float Dt, ANavalShip& Ship);
    void ApplyControlMode();
    void GearUp();
    void GearDown();
    void Rudder(float Value);
    void LockPort();
    void LockStarboard();
    void MouseX(float Value);
    void MouseY(float Value);
    void Zoom(float Value);
    void FireStart();
    void FireEnd();
    void ToggleBinocular();
    void GunAimStart();
    void GunAimEnd();
    void ScopeAimStart();
    void UpdateScopeMode();
    void FreeLookStart();
    void FreeLookEnd();
    void ToggleBridge();
    void SelectTarget();
    void ResetTrial();
    void QuitTrial();
    float ViewYaw = 35.f;
    float ViewPitch = -40.f;
    float SavedPitch = -40.f;
    float CameraDistance = 90000.f;
    float TacticalDistance = 160000.f;
    float TacticalPitch = -40.f;
    float TacticalYaw = 35.f;
    float TacticalYawInput = 0.f;
    float TacticalForwardInput = 0.f;
    float TacticalRightInput = 0.f;
    FVector TacticalPan = FVector::ZeroVector;
    bool bPitchModifier = false;
    bool bGunAimRMB = false;
    bool bScopeAimLatched = false;
    bool bBinocularLatched = false;
    float HeldAimYaw = 0.f;
    float HeldAimPitch = -40.f;
    float LeadSolveCountdown = 0.f;
    float TargetFlightSeconds = 0.f;
    int ScopeZoomIndex = 1;
    double LastFirePressTime = -10.;
    FVector HeldTrackingPosition = FVector::ZeroVector;
    float HeldTrackingYaw = 0.f;
    float HeldTrackingDistance = 0.f;
    TWeakObjectPtr<ANavalShip> HeldTrackingTarget;
    FVector RestoredAimPoint = FVector::ZeroVector;
    int AimRestoreFrames = 0;
};

UCLASS()
class WARSHIPS_API ANavalTrialHUD : public AHUD
{
    GENERATED_BODY()
public:
    virtual void DrawHUD() override;
};

UCLASS()
class WARSHIPS_API ANavalTrialGameMode : public AGameModeBase
{
    GENERATED_BODY()
public:
    ANavalTrialGameMode();
    virtual void StartPlay() override;
    virtual APawn* SpawnDefaultPawnFor_Implementation(AController* NewPlayer, AActor* StartSpot) override;
};
