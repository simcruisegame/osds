// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Components/SceneComponent.h"
#include "GameFramework/Actor.h"
#include "Presentation/OsdsCarWeather.h"
#include "UObject/Interface.h"
#include "OsdsCarPresentationComponent.generated.h"

class UStaticMeshComponent;
class UMaterialInstanceDynamic;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
struct FOsdsBuiltCar;
struct FOsdsDialSpec;
struct FOsdsGlassRain;

/** One road wheel as the physics sees it this frame (vehicle frame, Unreal axes). */
USTRUCT(BlueprintType)
struct OSDS_API FOsdsWheelVisualState
{
	GENERATED_BODY()

	/** Road-wheel steer angle, radians, positive = turning left. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	float SteerAngleRad = 0.f;

	/** Camber, radians, positive = top of the wheel leans outboard. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	float CamberRad = 0.f;

	/**
	 * Roll angle, radians, increasing when the car rolls forward. Providers
	 * should keep it wrapped to one turn (e.g. FMath::Fmod with 2 pi): a float
	 * accumulated over a long drive loses the precision a spinning wheel needs
	 * (after an hour at 100 km/h it would step by about 0.03 rad).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	float SpinAngleRad = 0.f;

	/** Hub travel from static ride, centimetres, positive = wheel up toward the body (bump). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	float SuspensionTravelCm = 0.f;
};

/** Everything the car body shows from the simulation. */
USTRUCT(BlueprintType)
struct OSDS_API FOsdsCarVisualState
{
	GENERATED_BODY()

	/** Front left, front right, rear left, rear right. */
	UPROPERTY(EditAnywhere, Category = "OSDS|Presentation")
	FOsdsWheelVisualState Wheels[4];

	/** Service brake applied: brake lamps lit. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	bool bBrake = false;

	/** Tail and head lamps on. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	bool bLamps = false;

	/** For the instruments: road speed (m/s, as the speedometer reads it) and engine speed. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	float SpeedMps = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	float EngineRpm = 0.f;

	/** For the instruments: the turbo's boost over the air outside (psi, 0 without one) and the gear in use (-1 reverse, 0 neutral). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	float BoostPsi = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	int32 Gear = 0;

	/** The hand wheel's angle (rad, positive left as the wheels' steer), when the car gives it (bHasSteeringWheel). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	float SteeringWheelRad = 0.f;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	bool bHasSteeringWheel = false;

	/** The engine is running (the gauges rest when it is not). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "OSDS|Presentation")
	bool bEngineRunning = true;
};

UINTERFACE(MinimalAPI, BlueprintType)
class UOsdsWheelStateProvider : public UInterface
{
	GENERATED_BODY()
};

/**
 * Implemented by the vehicle pawn (or its movement component): the
 * presentation polls it every frame after physics and poses the wheels,
 * calipers, steering wheel and lamps from it.
 */
class OSDS_API IOsdsWheelStateProvider
{
	GENERATED_BODY()

public:
	/** Fill the current visual state; return false when there is none yet. */
	virtual bool GetCarVisualState(FOsdsCarVisualState& OutState) const = 0;
};

/**
 * The visible car: the downloaded model fitted to the car's data (body,
 * glass, four spinning wheels on steering knuckles with their calipers, a
 * turning steering wheel, lamps), all with OSDS's physically based
 * material roles.
 *
 * Frame: the component's origin is the physics body origin of the Godot
 * car frame converted to Unreal axes (X forward, Y right, Z up, cm); the
 * hubs sit at the car's mount height minus its static suspension length.
 * Attach it to the vehicle body with an identity relative transform.
 */
UCLASS(ClassGroup = (OSDS), meta = (BlueprintSpawnableComponent))
class OSDS_API UOsdsCarPresentationComponent : public USceneComponent
{
	GENERATED_BODY()

public:
	UOsdsCarPresentationComponent();

	/** Build (or reuse) the car's meshes and materials and create the parts. Blocking on the first use of a car. */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Presentation")
	bool InitializeForCar(const FString& InCarId);

	/** Poll this provider every tick (pass nullptr to stop). */
	void SetWheelStateProvider(TScriptInterface<IOsdsWheelStateProvider> Provider);

	/** Pose the car once (also what the tick does with a provider's state). */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Presentation")
	void ApplyVisualState(const FOsdsCarVisualState& State);

	UFUNCTION(BlueprintPure, Category = "OSDS|Presentation")
	FString GetCarId() const { return CarId; }

	UFUNCTION(BlueprintPure, Category = "OSDS|Presentation")
	FString GetLastError() const { return LastError; }

	/** Static-ride hub centre of a wheel (0 FL, 1 FR, 2 RL, 3 RR), component space, cm. */
	FVector GetStaticHubLocation(int32 Wheel) const;

	/** Rim centre and rotation of the steering wheel at rest, component space. */
	FTransform GetSteeringWheelRestTransform() const { return SteeringRest; }
	bool HasSteeringWheel() const { return SteeringWheelMesh != nullptr; }
	/** The roof (the highest point of the body) over the vehicle origin, cm; 0 without a car. */
	double GetRoofCm() const { return RoofCm; }
	double GetSteeringRatio() const { return SteeringRatio; }
	/** The ratio the cockpit wheel turns at: the driver's tuned one when set (Tune car), else the real car's. */
	double GetWheelSteeringRatio() const { return TunedSteeringRatio > 1.0 ? TunedSteeringRatio : SteeringRatio; }
	void SetTunedSteeringRatio(double Ratio) { TunedSteeringRatio = Ratio; }
	/** The steering-wheel angle shown for the current state, radians (+ = anticlockwise as the driver sees it). */
	double GetSteeringWheelAngleRad() const { return SteeringWheelAngle; }
	/** The roll a road wheel is drawn with (its spinner's pitch), radians in (-pi, pi]; 0 without wheels. */
	double GetDrawnSpinRad(int32 Wheel) const;
	/** The steer a front wheel is drawn with (its knuckle's yaw), radians, positive to the left. */
	double GetDrawnSteerRad(int32 Wheel) const;

	/** Driver eye, component space, cm (from the car data). */
	FVector GetDriverEye() const { return DriverEyeCm; }

	/** Head-lamp beam origins (centres of the head-lamp lenses), component space, cm, left then right; empty when the model has none. */
	TArray<FVector> GetHeadLampLocations() const;

	/** The car's presentation profile (null before InitializeForCar succeeds). */
	const struct FOsdsCarPresentationProfile* GetProfile() const;

	/**
	 * Repaints the body (Paint surfaces whose colour is a plain base colour, not a texture
	 * atlas), linear colour; false when the car has no such surface.
	 * bOverPicture: an atlas gives way to the plain colour too (what is drawn in it goes: lamps, number).
	 */
	bool SetPaintColor(const FLinearColor& Linear, bool bOverPicture = false);
	/** Race livery N, when the model has it: its colours (FOsdsBuiltCar::Liveries), and its "-livery<N>" pictures (OsdsCarTextures::LiveryFile), body or number. True when it has: while a worker still reads a picture (OsdsCarTextures) the car shows its own. */
	bool SetLivery(int32 Index);

	/**
	 * For cars that never change after they are placed (parked cars). Call it before InitializeForCar.
	 * Cars of one model and one paint then share one material per surface, instead of one each.
	 * The renderer can draw equal parts of such cars as instances, and Nanite shades one material
	 * bin for them all. A car with shared materials keeps its paint: SetPaintColor does nothing.
	 */
	void UseSharedMaterials(const FLinearColor& Paint);
	bool HasSharedMaterials() const { return bSharedMaterials; }

	/**
	 * For traffic and parked cars: draw with the packed pictures (OsdsCarTextures) and read no file. Call it before
	 * InitializeForCar, and only once OsdsCarTextures::WantCar says Ready.
	 */
	void UseTrafficPictures() { bTrafficPictures = true; }

	/**
	 * A parked car's cheaper drawing: no tick, nothing past DrawDistanceCm, no part in
	 * Lumen's scene (it neither bounces nor blocks the sky's light), and beyond
	 * GlassNearCm its glass and lenses swap to an opaque copy (dark glossy glass, lenses
	 * in their colour) instead of two translucent passes each, itself gone past
	 * GlassFarCm (a window there is a few pixels of the body's colour).
	 */
	void SetParked(float GlassNearCm = 2500.f, float GlassFarCm = 8000.f, float DrawDistanceCm = 15000.f);
	/** Lines describing how the model was fitted (for logs and the turntable report). */
	const TArray<FString>& GetRigLog() const { return RigLog; }

	virtual void TickComponent(float DeltaTime, ELevelTick TickType, FActorComponentTickFunction* ThisTickFunction) override;

	/**
	 * Mirrors that show the road: a 768 x 320 capture looking back from the driver's eye
	 * (attached to Parent at RelativeEyeCm), refreshed every other frame, which the mirror
	 * glass reflects into (OsdsCarMirror). Off: the glass shows a plain sky-grey.
	 */
	void SetMirrorsLive(bool bLive, USceneComponent* Parent = nullptr, const FVector& RelativeEyeCm = FVector::ZeroVector);

	/**
	 * Tell the car who drives it, each frame: the player's own car gathers rain on its glass (OsdsGlassRain), drawn
	 * only while he looks out from its seat.
	 */
	void SetPlayerView(bool bPlayersCar, bool bFromSeat) { bPlayerDriven = bPlayersCar; bSeatView = bPlayersCar && bFromSeat; }
	/** The rain on the glass and its wipers (tests and the drive check); null before the player drove the car. */
	const FOsdsGlassRain* GetGlassRain() const { return GlassRain.Get(); }
	bool IsGlassRainShown() const { return bGlassRainShown; }
	const FOsdsCarWeather& GetPaintWeather() const { return PaintWeather; }

	/** Sky bounce for the player in the driver's seat. */
	void SetCabinFillLive(bool bLive, USceneComponent* Parent = nullptr, const FVector& RelativeEyeCm = FVector::ZeroVector);

	/** Steering-wheel angle for a pair of front steer angles (mean times the overall ratio). */
	static double SteeringWheelAngleFor(double FrontLeftSteerRad, double FrontRightSteerRad, double Ratio);
	/** Knuckle (steer, camber, travel) and spinner (roll) transforms relative to the static hub. */
	static FTransform KnuckleTransform(const FVector& StaticHubCm, const FOsdsWheelVisualState& Wheel, bool bLeftSide);
	static FRotator SpinRotation(float SpinAngleRad);
	/** Rotation of the steering wheel about its column (local X, away from the driver). */
	static FQuat SteeringWheelTurn(double AngleRad);

private:
	void ClearParts();
	/** The profile's add-on parts (roll bar, wing) from the engine's basic shapes. */
	void AddAddons();
	UStaticMeshComponent* MakeMeshComponent(USceneComponent* Parent, FName Name, class UStaticMesh* Mesh, const FTransform& Relative,
		const TArray<int32>& SectionMaterials);
	/** bOwn: this car's own material even with shared materials (a surface the car draws on: a dial's face). */
	UMaterialInstanceDynamic* MaterialFor(int32 MaterialIndex, bool bOwn = false);

	UPROPERTY(VisibleAnywhere, Category = "OSDS|Presentation")
	FString CarId;

	UPROPERTY(Transient)
	TArray<TObjectPtr<USceneComponent>> Parts;

	UPROPERTY(Transient)
	TArray<TObjectPtr<USceneComponent>> Knuckles;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> Spinners;

	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> SteeringWheelMesh;

	UPROPERTY(Transient)
	TMap<int32, TObjectPtr<UMaterialInstanceDynamic>> Materials;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> RearLamps;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> FrontLamps;

	UPROPERTY()
	TScriptInterface<IOsdsWheelStateProvider> StateProvider;

	TSharedPtr<FOsdsBuiltCar> Built;
	bool bSharedMaterials = false;
	bool bTrafficPictures = false;
	/** The livery a worker still reads; TickComponent puts it on. */
	int32 WaitingLivery = INDEX_NONE;
	FLinearColor SharedPaint = FLinearColor::White;
	FVector StaticHubs[4];
	double RoofCm = 0.0;
	FTransform SteeringRest = FTransform::Identity;
	FVector DriverEyeCm = FVector::ZeroVector;
	double SteeringRatio = 15.0;
	double TunedSteeringRatio = 0.0;
	double SteeringWheelAngle = 0.0;
	/** World time of the last rim update (-1: none yet), for the hand-rate limit. */
	double SteeringWheelTime = -1.0;
	int32 LampLevel = -1;

	/** The dashboard clock's material, when the profile has one; its minutes follow the place's local time. */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> ClockMaterial;
	/** The digital cluster's screen, with live readouts drawn by its material. */
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> ScreenMaterial;
	double ScreenRpm = 0.0;
	int32 ScreenSpeed = 0;
	bool bScreenSpeedMetric = false;

	UPROPERTY(Transient)
	TArray<TObjectPtr<UMaterialInstanceDynamic>> MirrorMaterials;
	UPROPERTY(Transient)
	TObjectPtr<USceneCaptureComponent2D> MirrorCapture;
	/** 0: no capture yet; 1: the first one is queued; 2: it has rendered and the glass shows it. */
	uint32 MirrorCaptures = 0u;
	UPROPERTY(Transient)
	TObjectPtr<class UPointLightComponent> CabinFill;
	void UpdateCabinFill(const class AOsdsEnvironment& Environment);
	UPROPERTY(Transient)
	TObjectPtr<UTextureRenderTarget2D> MirrorTarget;
	/** The body's glass, and the wet layer over it while it shows. */
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> BodyGlass;
	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> GlassRainMaterial;
	TSharedPtr<FOsdsGlassRain> GlassRain;
	bool bPlayerDriven = false;
	bool bSeatView = false;
	bool bGlassRainShown = false;
	void UpdateGlassRain(float DeltaTime);
	void ShowGlassRain(bool bShow);
	/** Water and dust on the paint; the player's car keeps its own, the others go by the road's water. */
	FOsdsCarWeather PaintWeather;
	FLinearColor ShownPaintWeather = FLinearColor(0.f, 1.f, 0.f, 0.f);
	float PaintWeatherCheck = 0.f;
	bool bOwnPaintWeather = false;
	void UpdatePaintWeather(float DeltaTime);
	uint32 MirrorFrame = 0;
	int32 ClockMinutes = -1;
	float EnvironmentCheck = 0.f;
	FString LastError;
	TArray<FString> RigLog;

	/** The live dial faces (one render target each) and the values their needles show. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UTextureRenderTarget2D>> DialTargets;
	TArray<double> DialShown;
	/** Each dial's needle mesh (turned about its dial's axis every frame) and its rest transform. */
	UPROPERTY(Transient)
	TArray<TObjectPtr<UStaticMeshComponent>> Needles;
	TArray<FTransform> NeedleRest;
	FOsdsCarVisualState LastState;
	void UpdateDials(float DeltaTime);
	/** The face (ticks, numerals, red zone, captions), drawn once: the needle is its own mesh. */
	void DrawDialFace(int32 Index);

public:
	/** A dial's needle angle for a value: clockwise from 12 o'clock, radians. */
	static double NeedleAngleRad(const FOsdsDialSpec& Dial, double Value);

public:
	/** The value a dial's needle shows now (tests and the pre-flight check), NaN when the car has no such dial. */
	double GetDialValue(const FString& Quantity) const;
	/** Rounded speed and unit sent to a screen that names its unit. NaN when absent. */
	double GetScreenSpeed(FString& OutUnit) const;
	int32 GetDialCount() const { return DialTargets.Num(); }
	/** The value a dial should show for a car state (in the unit its quantity names, or 0..1 of the scale). */
	static double DialTarget(const FString& Quantity, const FOsdsCarVisualState& State);
};

/** A car body on its own (turntable, showroom, parked cars): a presentation component as root. */
UCLASS()
class OSDS_API AOsdsCarPresentationActor : public AActor
{
	GENERATED_BODY()

public:
	AOsdsCarPresentationActor();

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "OSDS|Presentation")
	TObjectPtr<UOsdsCarPresentationComponent> Presentation;
};
