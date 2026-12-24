// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsTyreEffects.h"

#include "Camera/PlayerCameraManager.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "Gameplay/OsdsTyreMarks.h"
#include "HAL/IConsoleManager.h"
#include "Kismet/GameplayStatics.h"
#include "Materials/Material.h"
#include "Misc/App.h"
#include "Presentation/OsdsCarPresentationComponent.h"
#include "ProceduralMeshComponent.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleTelemetry.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTraffic.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"

#include "World/OsdsHitch.h"
#if WITH_EDITOR
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionDepthFade.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionVertexColor.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsTyreEffects, Log, All);

namespace
{
	TAutoConsoleVariable<int32> CVarSpray(TEXT("osds.Fx.TyreSpray"), 1, TEXT("1: tyres throw up water on a wet road and in lakes and streams, and drip after it."));
	TAutoConsoleVariable<int32> CVarSmoke(TEXT("osds.Fx.TyreSmoke"), 1, TEXT("1: spinning, locked and sliding tyres smoke."));
	TAutoConsoleVariable<int32> CVarDust(TEXT("osds.Fx.Dust"), 1, TEXT("1: tyres raise dust on gravel, dirt and dry ground."));
	TAutoConsoleVariable<float> CVarRange(TEXT("osds.Fx.TyreRange"), 120.f, TEXT("Tyre effects reach this far from the camera (m)."));
	TAutoConsoleVariable<int32> CVarCars(TEXT("osds.Fx.TyreCars"), 8, TEXT("The nearest cars that get tyre effects."));
	TAutoConsoleVariable<int32> CVarPuffs(TEXT("osds.Fx.TyrePuffs"), 640, TEXT("The most puffs alive at once (read once, at the start)."));
	// The target is 0.5 ms of a 1080p frame on the RTX 2070 Max-Q; a screen and a quarter of this cheap
	// material should fit (estimate until measured: A/B with the three switches above).
	TAutoConsoleVariable<float> CVarCoverage(TEXT("osds.Fx.TyreCoverage"), 1.25f, TEXT("The most screen area all tyre effects together may cover, in full screens; puffs shrink to fit."));

	/** A tyre that moved farther than this past what its speed explains was placed, not driven. */
	constexpr double JumpCm = 300.0;
	/** Puffs fade out this near the eye, so none fills the windscreen or the cabin (m, estimate). */
	constexpr double NearGoneM = 1.5, NearFullM = 4.0;
	/** Past this a car throws half as many puffs (m). */
	constexpr double HalfRateM = 40.0;

	/** Puffs a second from one tyre: so many for each metre driven, and enough for a standing burnout (estimates). */
	double PuffsPerSecond(OsdsTyreFx::EKind Kind, double SpeedMps)
	{
		switch (Kind)
		{
		case OsdsTyreFx::EKind::Spray: return FMath::Min(SpeedMps / 2.0, 16.0);
		case OsdsTyreFx::EKind::Splash: return FMath::Clamp(SpeedMps * 1.5, 4.0, 18.0);
		case OsdsTyreFx::EKind::Drip: return 10.0;
		case OsdsTyreFx::EKind::Smoke: return 20.0;
		default: return FMath::Clamp(SpeedMps / 2.5, 4.0, 9.0);
		}
	}
}

namespace OsdsTyreFx
{
	double SlideMps(const FOsdsWheelTelemetry& Wheel, double ForwardMps, double TyreRadiusM)
	{
		const double Along = Wheel.AngularSpeedRadPerSecond * TyreRadiusM - ForwardMps;
		const double SlipDeg = FMath::Clamp(static_cast<double>(Wheel.SlipAngleDeg), -80.0, 80.0);
		const double Across = FMath::Abs(ForwardMps) * FMath::Tan(FMath::DegreesToRadians(SlipDeg));
		return FMath::Sqrt(Along * Along + Across * Across);
	}

	double Spray(double Wet, double SpeedMps)
	{
		// A damp road (under about a sixth) gives no film to throw; from 30 km/h a plume begins, by 110 km/h it is
		// full (estimate, after what wet-road driving films show).
		return FMath::SmoothStep(0.15, 0.6, Wet) * FMath::SmoothStep(8.0, 30.0, FMath::Abs(SpeedMps));
	}

	double Smoke(const FOsdsWheelTelemetry& Wheel, double SpeedMps, double SlidingMps, double Wet)
	{
		const double Past = UOsdsTyreMarks::Darkness(Wheel, SpeedMps);
		if (Past <= 0.0) return 0.0;
		// Power burned in the patch: 4 kN at 25 m/s (a locked front wheel from 90 km/h) is 100 kW. Smoke shows from
		// about 15 kW and is full at 90 kW (estimate), sooner on a tread that is already hot (estimate).
		const double ForceN = FMath::Sqrt(FMath::Square(static_cast<double>(Wheel.LongitudinalForceN)) + FMath::Square(static_cast<double>(Wheel.LateralForceN)));
		const double PowerKw = ForceN * SlidingMps / 1000.0;
		const double Heat = 0.5 + 0.5 * FMath::SmoothStep(50.0, 120.0, static_cast<double>(Wheel.TreadC));
		const double Dry = 1.0 - FMath::Clamp(2.0 * Wet, 0.0, 1.0);
		return FMath::Clamp(Past * FMath::SmoothStep(15.0, 90.0, PowerKw) * Heat * Dry, 0.0, 1.0);
	}

	double Dust(EOsdsSurfaceKind Kind, double SpeedMps, double SlidingMps, double Wet)
	{
		double Loose = 0.0;
		switch (Kind)
		{
		case EOsdsSurfaceKind::Gravel:
		case EOsdsSurfaceKind::Dirt: Loose = 1.0; break;
		case EOsdsSurfaceKind::Grass: Loose = 0.25; break; // roots hold most of it (estimate)
		default: return 0.0;
		}
		// EPA AP-42 section 13.2.2, unpaved public roads: dust per mile grows with speed to the 0.5, so dust per
		// second with speed to the 1.5. Full at 25 m/s (estimate). A wheel that slides or spins digs as a fast one does.
		const double Busy = FMath::Max(FMath::Abs(SpeedMps), SlidingMps);
		if (Busy < 2.0) return 0.0;
		// AP-42 counts no dust at all on a day with 0.01 inch of rain or more.
		const double Dry = 1.0 - FMath::SmoothStep(0.02, 0.2, Wet);
		return Loose * Dry * FMath::Min(FMath::Pow(Busy / 25.0, 1.5), 1.0);
	}

	double Splash(double DepthM, double BusyMps)
	{
		if (DepthM <= 0.0) return 0.0;
		// A film already splashes; 15 cm gives all it can. From a walk up, full at 36 km/h. A wheel is about 65 cm high:
		// one wholly under throws nothing up (estimates). Without that a sunk car made a splash metres above its roof.
		const double Under = FMath::SmoothStep(0.65, 1.2, DepthM);
		return (0.35 + 0.65 * FMath::SmoothStep(0.01, 0.15, DepthM)) * (1.0 - Under) * FMath::SmoothStep(0.5, 10.0, BusyMps);
	}

	bool WasPlaced(const FVector& From, const FVector& To, const FVector& VelocityCm, double DeltaS)
	{
		return (To - From).Size() > JumpCm + 2.0 * VelocityCm.Size() * DeltaS;
	}

	void FTyreWater::Step(double DepthM, double TreadM, double DeltaS)
	{
		if (DepthM > 0.0)
		{
			LeftS = DripS;
			LeftM = CarryM;
			return;
		}
		LeftS = FMath::Max(LeftS - DeltaS, 0.0);
		LeftM = LeftS > 0.0 ? FMath::Max(LeftM - TreadM, 0.0) : 0.0;
	}

	FThrown Thrown(const FOsdsWheelTelemetry& Wheel, double SpeedMps, double SlidingMps, double RoadWet, const FTyreWater& Water)
	{
		const bool bSpray = CVarSpray.GetValueOnGameThread() != 0;
		const double Busy = FMath::Max(FMath::Abs(SpeedMps), SlidingMps);
		FThrown Out;
		if (Wheel.WaterDepthM > 0.0)
		{
			// The bed counts as grass: without this a dry day gave dust under water.
			Out.Kind = EKind::Splash;
			Out.Strength = bSpray ? Splash(Wheel.WaterDepthM, Busy) : 0.0;
			const EOsdsSurfaceKind Bed = static_cast<EOsdsSurfaceKind>(Wheel.SurfaceKind);
			if (Bed == EOsdsSurfaceKind::Asphalt || Bed == EOsdsSurfaceKind::Concrete)
			{
				// A puddle: millimetres, but hit fast. What it throws goes with the water met a second: full at 5 mm and 20 m/s (estimate); never
				// less than the wet road's own spray. A film under 1.5 mm is the road's spray alone.
				if (Wheel.WaterDepthM < 0.0015) Out.Kind = EKind::Spray;
				const double Met = Wheel.WaterDepthM < 0.0015 ? 0.0 : FMath::Clamp(Wheel.WaterDepthM * Busy / 0.1, 0.0, 1.0);
				Out.Strength = bSpray ? FMath::Max(Met, Spray(RoadWet, SpeedMps)) : 0.0;
			}
			Out.PerSecond = PuffsPerSecond(Out.Kind, Busy);
			return Out;
		}
		// Water carried out: half a soaked road's spray at first (estimate), less with every metre. While the tread is
		// wet it makes no smoke and binds the dust, as a wet road does.
		const double Carried = Water.CarryShare();
		const double Shed = bSpray && Carried > 0.0 ? 0.5 * Carried * FMath::SmoothStep(1.0, 8.0, Busy) : 0.0;
		const double Wet = FMath::Max(RoadWet, Carried);
		const EOsdsSurfaceKind Ground = static_cast<EOsdsSurfaceKind>(Wheel.SurfaceKind);
		// One kind a tyre: a wet road has no smoke and no dust, loose ground no rubber smoke.
		if (Ground == EOsdsSurfaceKind::Asphalt || Ground == EOsdsSurfaceKind::Concrete)
		{
			const double Road = bSpray ? Spray(RoadWet, SpeedMps) : 0.0;
			const double Rubber = CVarSmoke.GetValueOnGameThread() != 0 ? Smoke(Wheel, SpeedMps, SlidingMps, Wet) : 0.0;
			Out.Kind = Road > Rubber ? EKind::Spray : EKind::Smoke;
			Out.Strength = FMath::Max(Road, Rubber);
		}
		else if (CVarDust.GetValueOnGameThread() != 0)
		{
			Out.Strength = Dust(Ground, SpeedMps, SlidingMps, Wet);
		}
		if (Shed > Out.Strength)
		{
			Out.Kind = EKind::Spray;
			Out.Strength = Shed;
			Out.PerSecond = PuffsPerSecond(Out.Kind, Busy);
			return Out;
		}
		// Thin wisps from a light slide: fewer puffs as well as fainter ones (estimate).
		const double Thin = Out.Kind == EKind::Smoke ? 0.35 + 0.65 * Out.Strength : 1.0;
		Out.PerSecond = Thin * PuffsPerSecond(Out.Kind, SpeedMps);
		return Out;
	}

	double CoverageScale(double CoveredScreens, double Budget)
	{
		if (Budget <= 0.0) return 0.0;
		return CoveredScreens <= Budget ? 1.0 : FMath::Sqrt(Budget / CoveredScreens);
	}

	double ScreenShare(double SizeM, double DistanceM, double TanHalfFovX, double TanHalfFovY)
	{
		const double D = FMath::Max(DistanceM, 0.1);
		return FMath::Min(SizeM / (2.0 * D * TanHalfFovX), 1.0) * FMath::Min(SizeM / (2.0 * D * TanHalfFovY), 1.0);
	}
}

float UOsdsTyreEffects::FPuff::SizeM() const
{
	// Fast at first, slower as it mixes with the air.
	return FMath::Lerp(StartM, EndM, FMath::Sqrt(FMath::Clamp(AgeS / LifeS, 0.f, 1.f)));
}

float UOsdsTyreEffects::FPuff::Alpha() const
{
	const float T = FMath::Clamp(AgeS / LifeS, 0.f, 1.f);
	return Opacity * FMath::Min(T * 12.f, 1.f) * FMath::Square(1.f - T);
}

void UOsdsTyreEffects::FPuff::Step(float DeltaS, const FVector& WindCm)
{
	AgeS += DeltaS;
	const FVector Over(WindCm.X, WindCm.Y, 0.0);
	const double Keep = FMath::Exp(-DragPerS * DeltaS);
	VelocityCm = Over + (VelocityCm - Over) * Keep;
	AtCm += VelocityCm * DeltaS;
}

UOsdsTyreEffects::FPuff UOsdsTyreEffects::Make(OsdsTyreFx::EKind Kind, EOsdsSurfaceKind Ground, double Strength, const FVector& AtCm, const FVector& CarVelocityCm, FRandomStream& Random)
{
	FPuff P;
	const float S = static_cast<float>(FMath::Clamp(Strength, 0.0, 1.0));
	const float SpeedMps = static_cast<float>(CarVelocityCm.Size() / 100.0);
	const double Sx = Random.FRandRange(-1.f, 1.f);
	const double Sy = Random.FRandRange(-1.f, 1.f);
	const double Sz = Random.FRand();
	const FVector Scatter(Sx, Sy, Sz);
	const float Spread = Random.FRandRange(0.8f, 1.2f);
	P.Seed = static_cast<uint8>(Random.RandRange(0, 63));
	// All sizes, speeds and shades below are estimates, judged by eye in the big test.
	switch (Kind)
	{
	case OsdsTyreFx::EKind::Spray:
		P.LifeS = 0.9f * Spread;
		P.StartM = 0.35f;
		P.EndM = 1.2f + 0.04f * SpeedMps;
		P.Opacity = 0.30f * S;
		P.DragPerS = 3.f;
		P.Colour = FLinearColor(0.72f, 0.75f, 0.78f);
		P.VelocityCm = CarVelocityCm * 0.4 + Scatter * 120.0 + FVector(0.0, 0.0, 80.0 + 4.0 * SpeedMps);
		break;
	case OsdsTyreFx::EKind::Smoke:
		// Broadcast footage of lock-ups, burnouts and stock-car spins: a thin wisp off a light slide is gone in a
		// second or two, while a full lock-up or spin leaves a white-grey cloud several metres across that hangs
		// for some seconds and drifts with the wind (estimate, by eye from such footage).
		P.LifeS = (1.6f + 4.4f * S) * Spread;
		P.StartM = 0.3f + 0.2f * S;
		P.EndM = 2.5f + 4.5f * S;
		// The 2026-12-21 Bristol frames: at 0.45 x strength a slide's smoke did not read on pale concrete at all.
		// Real lock-up and spin smoke is plainly white against the track (estimate, by eye from broadcast footage).
		P.Opacity = 0.85f * FMath::Sqrt(S);
		P.DragPerS = 2.0f;
		P.Colour = FLinearColor(0.70f, 0.70f, 0.72f);
		P.VelocityCm = CarVelocityCm * 0.35 + Scatter * 80.0 + FVector(0.0, 0.0, 40.0 + 30.0 * S);
		break;
	case OsdsTyreFx::EKind::Dust:
		P.LifeS = 2.2f * Spread;
		P.StartM = 0.45f;
		P.EndM = 3.0f;
		P.Opacity = 0.38f * S;
		P.DragPerS = 2.5f;
		P.Colour = Ground == EOsdsSurfaceKind::Dirt ? FLinearColor(0.34f, 0.26f, 0.18f)
			: Ground == EOsdsSurfaceKind::Grass ? FLinearColor(0.32f, 0.28f, 0.20f) : FLinearColor(0.42f, 0.38f, 0.32f);
		P.VelocityCm = CarVelocityCm * 0.25 + Scatter * 90.0 + FVector(0.0, 0.0, 60.0);
		break;
	case OsdsTyreFx::EKind::Splash:
		// Heavier and higher than road spray, and wider the deeper and faster it goes.
		P.LifeS = 0.9f * Spread;
		P.StartM = 0.35f;
		P.EndM = 1.0f + 1.2f * S + 0.03f * SpeedMps;
		P.Opacity = 0.42f * S;
		P.DragPerS = 3.f;
		P.Colour = FLinearColor(0.72f, 0.75f, 0.78f);
		P.VelocityCm = CarVelocityCm * 0.4 + Scatter * 160.0 + FVector(0.0, 0.0, 120.0 + 180.0 * S + 5.0 * SpeedMps);
		break;
	case OsdsTyreFx::EKind::Drip:
		// A drop off the tyre and the arch: it goes with the car and falls a third of a metre.
		P.LifeS = 0.3f * Spread;
		P.StartM = 0.04f;
		P.EndM = 0.07f;
		P.Opacity = 0.6f * S;
		P.DragPerS = 0.f;
		P.Colour = FLinearColor(0.72f, 0.75f, 0.78f);
		P.VelocityCm = CarVelocityCm + FVector(Sx * 10.0, Sy * 10.0, -100.0);
		break;
	}
	// Lifted off the road, so it does not start as half a disc in the ground. Smoke higher still: 15 cm up, the
	// material's 45 cm depth fade against the road ate most of each puff in the 2026-12-21 Bristol frames.
	P.AtCm = AtCm + FVector(0.0, 0.0, P.StartM * 35.0 + (Kind == OsdsTyreFx::EKind::Smoke ? 30.0 : Kind == OsdsTyreFx::EKind::Drip ? 38.0 : 0.0));
	return P;
}

const TCHAR* UOsdsTyreEffects::MaterialPath()
{
	return TEXT("/Game/World/Materials/M_OsdsTyrePuff.M_OsdsTyrePuff");
}

UMaterialInterface* UOsdsTyreEffects::GetMaterial()
{
#if WITH_EDITOR
	static TStrongObjectPtr<UMaterial> Cached;
	if (!Cached.IsValid())
	{
		UMaterial* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsTyrePuffPreview"), RF_Transient);
		// A soft cloud lit by sun, sky and lamps as a volume, as the jets' vapour (OsdsJetMaterials).
		Material->BlendMode = BLEND_Translucent;
		Material->SetShadingModel(MSM_DefaultLit);
		Material->TranslucencyLightingMode = TLM_VolumetricNonDirectional;
		Material->TwoSided = true;
		auto Add = [Material](auto* Expression)
		{
			Material->GetExpressionCollection().AddExpression(Expression);
			Expression->Material = Material;
			return Expression;
		};
		auto* Colour = Add(NewObject<UMaterialExpressionVertexColor>(Material));
		auto* Coordinate = Add(NewObject<UMaterialExpressionTextureCoordinate>(Material));
		auto* Shape = Add(NewObject<UMaterialExpressionCustom>(Material));
		Shape->Description = TEXT("OSDS tyre puff");
		// The whole part of the UV is the puff's number (0-7 each way), the fraction its place in the puff. Two
		// octaves of value noise break the round edge, so no two puffs show the same disc.
		Shape->Code = TEXT(
			"float2 Id = floor(UV);\n"
			"float2 P = (UV - Id) * 2.0 - 1.0;\n"
			"float R = length(P);\n"
			"float2 Q = P * 1.7 + Id * float2(17.3, 9.1) + 40.0;\n"
			"float N = 0.0, Amp = 0.65;\n"
			"for (int i = 0; i < 2; ++i)\n"
			"{\n"
			"	float2 C = floor(Q);\n"
			"	float2 F = Q - C;\n"
			"	F = F * F * (3.0 - 2.0 * F);\n"
			"	float2 K = float2(12.9898, 78.233);\n"
			"	float4 H = frac(sin(float4(dot(C, K), dot(C + float2(1, 0), K), dot(C + float2(0, 1), K), dot(C + float2(1, 1), K))) * 43758.5453);\n"
			"	N += Amp * lerp(lerp(H.x, H.y, F.x), lerp(H.z, H.w, F.x), F.y);\n"
			"	Q = Q * 2.1 + 5.7;\n"
			"	Amp *= 0.5;\n"
			"}\n"
			"float Body = 1.0 - smoothstep(0.2, 1.0, R + (N - 0.49) * 0.8);\n"
			"return saturate(A * Body * saturate((1.0 - R) * 5.0));");
		Shape->OutputType = CMOT_Float1;
		Shape->Inputs.Reset();
		Shape->Inputs.SetNum(2);
		Shape->Inputs[0].InputName = TEXT("UV");
		Shape->Inputs[0].Input.Connect(0, Coordinate);
		Shape->Inputs[1].InputName = TEXT("A");
		Shape->Inputs[1].Input.Connect(4, Colour);
		// Soft where it meets the road and the car.
		auto* Fade = Add(NewObject<UMaterialExpressionDepthFade>(Material));
		Fade->InOpacity.Connect(0, Shape);
		Fade->FadeDistanceDefault = 45.0f;
		Material->GetEditorOnlyData()->BaseColor.Connect(0, Colour);
		Material->GetEditorOnlyData()->Opacity.Connect(0, Fade);
		Material->PostEditChange();
		Cached.Reset(Material);
	}
	return Cached.Get();
#else
	static const TStrongObjectPtr<UMaterialInterface> Material(LoadObject<UMaterialInterface>(nullptr, MaterialPath()));
	return Material.Get();
#endif
}

bool UOsdsTyreEffects::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UOsdsTyreEffects::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UOsdsTyreEffects, STATGROUP_Tickables);
}

void UOsdsTyreEffects::Deinitialize()
{
	if (AOsdsWorldStreamer* Stream = Streamer.Get()) Stream->OnRebased.Remove(RebaseHandle);
	Mesh = nullptr;
	Sources.Reset();
	Puffs.Reset();
	Super::Deinitialize();
}

AActor* UOsdsTyreEffects::FSource::Actor() const
{
	if (AOsdsVehicle* Car = Vehicle.Get()) return Car;
	return Traffic.Get();
}

bool UOsdsTyreEffects::EnsureMesh()
{
	if (Mesh) return true;
	AOsdsWorldStreamer* Stream = Streamer.Get();
	if (bNoMaterial || !Stream || !Stream->GetRootComponent()) return false;
	UMaterialInterface* Material = GetMaterial();
	if (!Material)
	{
		bNoMaterial = true;
		UE_LOG(LogOsdsTyreEffects, Warning, TEXT("No tyre puff material (%s): no spray, smoke or dust"), MaterialPath());
		return false;
	}
	Capacity = FMath::Clamp(CVarPuffs.GetValueOnGameThread(), 16, 4096);
	Mesh = NewObject<UProceduralMeshComponent>(Stream, TEXT("TyreEffects"));
	Mesh->SetUsingAbsoluteLocation(true);
	Mesh->SetUsingAbsoluteRotation(true);
	Mesh->SetUsingAbsoluteScale(true);
	Mesh->SetupAttachment(Stream->GetRootComponent());
	Mesh->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Mesh->SetCastShadow(false);
	Mesh->SetVisibleInRayTracing(false);
	Mesh->RegisterComponent();
	Positions.Init(FVector::ZeroVector, Capacity * 4);
	Normals.Init(FVector::UpVector, Capacity * 4);
	Uv.Init(FVector2D::ZeroVector, Capacity * 4);
	Colours.Init(FLinearColor(0.f, 0.f, 0.f, 0.f), Capacity * 4);
	TArray<int32> Triangles;
	Triangles.Reserve(Capacity * 6);
	for (int32 i = 0; i < Capacity; ++i)
	{
		const int32 V = i * 4;
		Triangles.Append({ V, V + 1, V + 2, V, V + 2, V + 3 });
	}
	Mesh->CreateMeshSection_LinearColor(0, Positions, Triangles, Normals, Uv, Colours, TArray<FProcMeshTangent>(), false, false);
	Mesh->SetMaterial(0, Material);
	Mesh->SetVisibility(false);
	return true;
}

void UOsdsTyreEffects::ScanCars()
{
	UWorld* World = GetWorld();
	if (!Streamer.IsValid())
	{
		TActorIterator<AOsdsWorldStreamer> It(World);
		if (It)
		{
			Streamer = *It;
			RebaseHandle = It->OnRebased.AddWeakLambda(this, [this](const FVector& OffsetCm)
			{
				for (FPuff& P : Puffs) P.AtCm += OffsetCm;
				for (FSource& Source : Sources)
				{
					Source.CarAt += OffsetCm;
					for (FTrace& T : Source.Wheels) T.At += OffsetCm;
				}
			});
		}
	}
	Sources.RemoveAllSwap([](const FSource& Source) { return !Source.Actor(); });
	TSet<const AActor*> Known;
	for (const FSource& Source : Sources) Known.Add(Source.Actor());
	for (TActorIterator<AOsdsVehicle> It(World); It; ++It)
	{
		if (!Known.Contains(*It)) Sources.AddDefaulted_GetRef().Vehicle = *It;
	}
	for (TActorIterator<AOsdsTrafficCar> It(World); It; ++It)
	{
		if (!Known.Contains(*It)) Sources.AddDefaulted_GetRef().Traffic = *It;
	}
}

void UOsdsTyreEffects::Feed(FTrace& Trace, const FVector& At, const FVector& VelocityCm, OsdsTyreFx::EKind Kind, EOsdsSurfaceKind Ground, double Strength, double PerSecond, double DeltaS)
{
	const FVector From = Trace.At;
	const bool bJumped = !Trace.bHas || OsdsTyreFx::WasPlaced(From, At, VelocityCm, DeltaS);
	Trace.At = At;
	Trace.bHas = true;
	if (bJumped || Strength < 0.03)
	{
		Trace.Owed = 0.0;
		return;
	}
	Trace.Owed = FMath::Min(Trace.Owed + PerSecond * DeltaS, 6.0);
	const int32 Count = FMath::FloorToInt32(Trace.Owed);
	Trace.Owed -= Count;
	for (int32 i = 0; i < Count && Puffs.Num() < Capacity; ++i)
	{
		const double Share = (i + Random.FRand()) / Count;
		Puffs.Add(Make(Kind, Ground, Strength, FMath::Lerp(From, At, Share), VelocityCm, Random));
	}
}

void UOsdsTyreEffects::FeedCar(FSource& Source, const AOsdsVehicle& Vehicle, double Wet, double Rate, double DeltaS)
{
	using namespace OsdsTyreFx;
	const FOsdsVehicleTelemetry Telemetry = Vehicle.GetVehicleTelemetry();
	const double Speed = FMath::Abs(Telemetry.ForwardSpeedMps);
	const double RadiusM = Vehicle.GetRealCar().TireFreeRadiusM();
	const FVector VelocityCm = Vehicle.GetActorQuat().RotateVector(FVector(Telemetry.BodyVelocityLocalMps) * 100.0);
	// Put back on the road: it left its water behind. Asked of the car, not the tyre: a reset sets it down from the
	// air, where a tyre has no contact to compare.
	const FVector CarAt = Vehicle.GetActorLocation();
	if (WasPlaced(Source.CarAt, CarAt, VelocityCm, DeltaS))
	{
		for (FTrace& T : Source.Wheels) T.Water = {};
	}
	Source.CarAt = CarAt;
	for (int32 w = 0; w < FMath::Min(Telemetry.Wheels.Num(), 4); ++w)
	{
		const FOsdsWheelTelemetry& Wheel = Telemetry.Wheels[w];
		FTrace& Trace = Source.Wheels[w];
		// The depth comes with the wheel's own ground ray: a dry wheel costs these two comparisons and no query.
		if (Wheel.WaterDepthM > 0.0 || Trace.Water.IsWet())
		{
			const double Tread = Wheel.bContact ? FMath::Max(Speed, FMath::Abs(Wheel.AngularSpeedRadPerSecond) * RadiusM) * DeltaS : 0.0;
			Trace.Water.Step(Wheel.WaterDepthM, Tread, DeltaS);
		}
		if (!Wheel.bContact)
		{
			Trace.bHas = false;
			continue;
		}
		const EOsdsSurfaceKind Ground = static_cast<EOsdsSurfaceKind>(Wheel.SurfaceKind);
		const double Slide = SlideMps(Wheel, Telemetry.ForwardSpeedMps, RadiusM);
		const FThrown Out = Thrown(Wheel, Speed, Slide, Wet, Trace.Water);
		const int32 Before = Puffs.Num();
		// In a lake the splash starts at the water's surface, not on the bed.
		const FVector At = FVector(Wheel.ContactPointCm) + FVector(0.0, 0.0, 100.0 * Wheel.WaterDepthM);
		Feed(Trace, At, VelocityCm, Out.Kind, Ground, Out.Strength, Rate * Out.PerSecond, DeltaS);
		if (Out.Kind == EKind::Smoke) (Vehicle.IsPlayerControlled() ? SmokeFromPlayer : SmokeFromOthers) += Puffs.Num() - Before;
		if (Trace.Water.IsWet() && Wheel.WaterDepthM <= 0.0 && CVarSpray.GetValueOnGameThread() != 0)
		{
			const double Share = Trace.Water.DripShare();
			Trace.DripsOwed = FMath::Min(Trace.DripsOwed + Rate * Share * PuffsPerSecond(EKind::Drip, Speed) * DeltaS, 3.0);
			for (; Trace.DripsOwed >= 1.0 && Puffs.Num() < Capacity; Trace.DripsOwed -= 1.0)
			{
				Puffs.Add(Make(EKind::Drip, Ground, Share, At, VelocityCm, Random));
			}
		}
	}
}

void UOsdsTyreEffects::FeedTraffic(FSource& Source, const AOsdsTrafficCar& Car, double Wet, double Rate, double DeltaS)
{
	using namespace OsdsTyreFx;
	if (!Car.Presentation) return;
	// Traffic rolls without slip: spray in the wet, dust on unpaved roads, never smoke.
	const AOsdsWorldTile* Tile = Streamer->GetTile(Car.Tile);
	const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
	const bool bUnpaved = Build && Build->Roads.Ribbons.IsValidIndex(Car.Ribbon) && Build->Roads.Ribbons[Car.Ribbon].bUnpaved;
	const EOsdsSurfaceKind Ground = bUnpaved ? EOsdsSurfaceKind::Gravel : EOsdsSurfaceKind::Asphalt;
	const EKind Kind = bUnpaved ? EKind::Dust : EKind::Spray;
	double Strength = 0.0;
	if (bUnpaved && CVarDust.GetValueOnGameThread() != 0) Strength = Dust(Ground, Car.Speed, 0.0, Wet);
	if (!bUnpaved && CVarSpray.GetValueOnGameThread() != 0) Strength = Spray(Wet, Car.Speed);
	const FTransform& Frame = Car.Presentation->GetComponentTransform();
	const FVector VelocityCm = Car.GetActorForwardVector() * (Car.Speed * 100.0);
	for (int32 w = 0; w < 4; ++w)
	{
		const FVector Contact = Car.Presentation->GetStaticHubLocation(w) - FVector(0.0, 0.0, Car.TyreRadiusCm);
		Feed(Source.Wheels[w], Frame.TransformPosition(Contact), VelocityCm, Kind, Ground, Strength, Rate * PuffsPerSecond(Kind, Car.Speed), DeltaS);
	}
}

void UOsdsTyreEffects::Tick(float DeltaTime)
{
	OSDS_HITCH_SCOPE("tick: tyre effects");
	Super::Tick(DeltaTime);
	if (!FApp::CanEverRender() || DeltaTime <= 0.f) return;
	SinceCarScan += DeltaTime;
	if (SinceCarScan >= 1.0)
	{
		SinceCarScan = 0.0;
		ScanCars();
	}
	// The material is made before the first puff: making one in the middle of a drive froze it (OsdsTyreMarks).
	if (!Streamer.IsValid() || !EnsureMesh()) return;
	const APlayerCameraManager* Camera = UGameplayStatics::GetPlayerCameraManager(GetWorld(), 0);
	if (!Camera) return;
	if (CVarSpray.GetValueOnGameThread() == 0 && CVarSmoke.GetValueOnGameThread() == 0 && CVarDust.GetValueOnGameThread() == 0)
	{
		Puffs.Reset();
		if (Mesh->IsVisible()) Mesh->SetVisibility(false);
		return;
	}

	const FVector Eye = Camera->GetCameraLocation();
	double Wet = 0.0;
	FVector WindCm = FVector::ZeroVector;
	if (const UOsdsEnvironmentSubsystem* Environments = UOsdsEnvironmentSubsystem::Get(GetWorld()))
	{
		if (const AOsdsEnvironment* Environment = Environments->GetEnvironment())
		{
			Wet = Environment->GetRoadWetness();
			// As the cars feel it (AOsdsVehicle): 0.7 of the 10 m wind, blowing away from where it comes from.
			const FOsdsWeatherConditions& Weather = Environment->GetWeather();
			const double Toward = FMath::DegreesToRadians(Weather.WindFromDeg + 180.0);
			WindCm = FVector(FMath::Sin(Toward), -FMath::Cos(Toward), 0.0) * (70.0 * Weather.WindSpeedMs);
		}
	}

	for (int32 i = Puffs.Num() - 1; i >= 0; --i)
	{
		Puffs[i].Step(DeltaTime, WindCm);
		if (Puffs[i].AgeS >= Puffs[i].LifeS) Puffs.RemoveAtSwap(i, EAllowShrinking::No);
	}

	// The nearest cars first, so they get their puffs when the pool is nearly full.
	for (FSource& Source : Sources)
	{
		const AActor* Actor = Source.Actor();
		Source.DistanceCm = Actor ? FVector::Dist(Actor->GetActorLocation(), Eye) : UE_DOUBLE_BIG_NUMBER;
	}
	Sources.Sort([](const FSource& A, const FSource& B) { return A.DistanceCm < B.DistanceCm; });
	const double RangeCm = 100.0 * CVarRange.GetValueOnGameThread();
	const int32 MaxCars = CVarCars.GetValueOnGameThread();
	for (int32 c = 0; c < Sources.Num(); ++c)
	{
		FSource& Source = Sources[c];
		if (c >= MaxCars || Source.DistanceCm > RangeCm)
		{
			for (FTrace& T : Source.Wheels)
			{
				T.bHas = false;
				T.Water = {};
			}
			continue;
		}
		const double Rate = Source.DistanceCm > HalfRateM * 100.0 ? 0.5 : 1.0;
		if (const AOsdsVehicle* Vehicle = Source.Vehicle.Get()) FeedCar(Source, *Vehicle, Wet, Rate, DeltaTime);
		else if (const AOsdsTrafficCar* Car = Source.Traffic.Get()) FeedTraffic(Source, *Car, Wet, Rate, DeltaTime);
	}

	SinceSmokeLog += DeltaTime;
	if (SinceSmokeLog >= 2.0)
	{
		if (SmokeFromPlayer + SmokeFromOthers > 0)
		{
			UE_LOG(LogOsdsTyreEffects, Display, TEXT("Tyre smoke: %d puffs from the player's car, %d from the others in the last %.1f s; %d puffs alive"), SmokeFromPlayer, SmokeFromOthers, SinceSmokeLog, Puffs.Num());
		}
		SmokeFromPlayer = SmokeFromOthers = 0;
		SinceSmokeLog = 0.0;
	}

	const double TanX = FMath::Tan(FMath::DegreesToRadians(0.5 * FMath::Clamp(static_cast<double>(Camera->GetFOVAngle()), 10.0, 160.0)));
	Draw(Eye, Camera->GetCameraRotation().Vector(), TanX, TanX * 9.0 / 16.0);
}

void UOsdsTyreEffects::Draw(const FVector& Eye, const FVector& Forward, double TanHalfFovX, double TanHalfFovY)
{
	if (Puffs.IsEmpty())
	{
		if (Mesh->IsVisible()) Mesh->SetVisibility(false);
		return;
	}
	if (!bAnnounced)
	{
		bAnnounced = true;
		UE_LOG(LogOsdsTyreEffects, Display, TEXT("First tyre effect (spray, smoke or dust) drawn"));
	}
	// Far to near, and how much of the screen they cover together (those behind the eye only show in the mirrors).
	Order.Reset();
	double Covered = 0.0;
	for (int32 i = 0; i < Puffs.Num(); ++i)
	{
		const FVector To = Puffs[i].AtCm - Eye;
		const double DistM = To.Size() / 100.0;
		Order.Emplace(DistM, i);
		if ((To | Forward) > 0.0 && DistM > NearGoneM) Covered += OsdsTyreFx::ScreenShare(Puffs[i].SizeM(), DistM, TanHalfFovX, TanHalfFovY);
	}
	Order.Sort([](const TPair<double, int32>& A, const TPair<double, int32>& B) { return A.Key > B.Key; });
	const double Shrink = OsdsTyreFx::CoverageScale(Covered, CVarCoverage.GetValueOnGameThread());

	int32 V = 0;
	for (const TPair<double, int32>& Entry : Order)
	{
		const FPuff& P = Puffs[Entry.Value];
		const FVector At = P.AtCm - Eye;
		const double Near = FMath::SmoothStep(NearGoneM, NearFullM, Entry.Key);
		const double Half = Near > 0.0 ? 50.0 * P.SizeM() * Shrink : 0.0;
		// Turned to the eye's place, not its view: a mirror beside the eye then sees the same full face.
		const FVector Back = -At.GetSafeNormal(UE_SMALL_NUMBER, FVector::ForwardVector);
		const FVector Side = FVector::CrossProduct(FVector::UpVector, Back).GetSafeNormal(UE_SMALL_NUMBER, FVector::RightVector);
		const FVector Right = Side * Half;
		const FVector Up = FVector::CrossProduct(Back, Side) * Half;
		Positions[V] = At - Right - Up;
		Positions[V + 1] = At + Right - Up;
		Positions[V + 2] = At + Right + Up;
		Positions[V + 3] = At - Right + Up;
		// Kept a hair inside the whole numbers: the whole part names the puff.
		const FVector2D Id(P.Seed & 7, P.Seed >> 3);
		Uv[V] = Id + FVector2D(0.01, 0.01);
		Uv[V + 1] = Id + FVector2D(0.99, 0.01);
		Uv[V + 2] = Id + FVector2D(0.99, 0.99);
		Uv[V + 3] = Id + FVector2D(0.01, 0.99);
		FLinearColor C = P.Colour;
		C.A = P.Alpha() * static_cast<float>(Near);
		for (int32 k = 0; k < 4; ++k)
		{
			Normals[V + k] = Back;
			Colours[V + k] = C;
		}
		V += 4;
	}
	// The unused quads lie collapsed at the eye.
	for (; V < Positions.Num(); ++V) Positions[V] = FVector::ZeroVector;
	Mesh->SetWorldLocation(Eye);
	Mesh->UpdateMeshSection_LinearColor(0, Positions, Normals, Uv, Colours, TArray<FProcMeshTangent>(), false);
	if (!Mesh->IsVisible()) Mesh->SetVisibility(true);
}
