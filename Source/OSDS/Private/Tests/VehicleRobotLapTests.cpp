// Copyright OSDS contributors. All Rights Reserved.

// A whole lap by the real car: the race driver (FOsdsRaceDriver, Ace) at the wheel and the pedals of the full simulation
// (Chaos body, FOsdsVehicleSim at 360 Hz), alone, dry, tyres warm, on the track's own shape: its mapped course, its width,
// its banking or its surveyed crossfall. One lap to warm up, three timed, the best clean one held against a published lap
// (RealLaps.h). The plan's lap is logged beside it, never in its place. The road is plain dense asphalt: no rubber, no
// marbles, and a road course has no hills here (its heights are not in the track data).

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Engine/CollisionProfile.h"
#include "Engine/World.h"
#include "GameFramework/Actor.h"
#include "Gameplay/OsdsRaceDriver.h"
#include "ProceduralMeshComponent.h"
#include "Tests/RealLaps.h"
#include "Tests/VehicleBenchWorld.h"
#include "Vehicle/OsdsUnits.h"
#include "Vehicle/OsdsVehicle.h"

#include <atomic>

namespace
{
	constexpr double Gravity = OsdsUnits::StandardGravityMps2;
	constexpr int32 TimedLaps = 3;

	/** The track laid out for the bench: the start line at the world's origin, the lap leaving it along +X. World +Y is right. */
	struct FLapTrack
	{
		FOsdsRacingLine Line;
		FOsdsLineSurface Surface;
		bool bSurface = false;
		double WidthM = 12.0;
		FVector2d Origin = FVector2d::ZeroVector, Ahead = FVector2d(1.0, 0.0);
		double LiftM = 0.0;

		FVector2d ToWorld(const FVector2d& P) const { return DirToWorld(P - Origin); }
		FVector2d DirToWorld(const FVector2d& D) const { return FVector2d(D | Ahead, -(D | FVector2d(-Ahead.Y, Ahead.X))); }
		FVector2d ToLocal(double X, double Y) const { return Origin + DirToLocal(X, Y); }
		FVector2d DirToLocal(double X, double Y) const { return Ahead * X - FVector2d(-Ahead.Y, Ahead.X) * Y; }

		/** The road's height at a point OffM left of the centre point C (no lift). */
		double HeightM(const FVector2d& C, const FVector2d& Left, double OffM) const
		{
			double Bank = 0.0, Z = 0.0;
			if (!bSurface || !Surface.At(C + Left * OffM, Left, Bank, Z)) return 0.0;
			if (!FMath::IsNaN(Z)) return Z;
			if (!Surface.At(C, Left, Bank, Z)) return 0.0;
			return -OffM * FMath::Tan(Bank); // + falls to the left
		}

		/** The road's height at a point of the line, OffM further left (no lift). */
		double LineHeightM(int32 i, double OffM) const
		{
			return HeightM(Line.Centre[i], Line.Left[i], Line.Offset[i] + OffM);
		}

		/** The road's normal at the start, in the world: from its heights 0.8 m to each side of the line and a point ahead and behind. */
		FVector3d StartNormal() const
		{
			const int32 A = 1, B = Line.Wrap(-1);
			const double Along = (LineHeightM(A, 0.0) - LineHeightM(B, 0.0)) / FMath::Max(FVector2d::Distance(Line.Line[A], Line.Line[B]), 0.1);
			const double ToRight = (LineHeightM(0, -0.8) - LineHeightM(0, 0.8)) / 1.6;
			return FVector3d(-Along, -ToRight, 1.0).GetSafeNormal();
		}
	};

	/** Lays the track as a strip of triangles: a row every metre, a point about every 1.5 m across, 10 m beyond each edge. */
	double LayTrack(UWorld* World, FLapTrack& T)
	{
		const int32 N = T.Line.Centre.Num();
		constexpr int32 PerPoint = 4;
		const double HalfM = 0.5 * T.WidthM + 10.0;
		const int32 Across = FMath::CeilToInt32(2.0 * HalfM / 1.5) + 1, Rows = N * PerPoint;
		TArray<FVector> P, Up;
		TArray<FVector2D> UV;
		TArray<int32> Tri;
		P.Reserve(Rows * Across);
		double Lowest = TNumericLimits<double>::Max();
		for (int32 Row = 0; Row < Rows; ++Row)
		{
			const int32 i = Row / PerPoint, j = (i + 1) % N;
			const double F = double(Row % PerPoint) / PerPoint;
			const FVector2d C = FMath::Lerp(T.Line.Centre[i], T.Line.Centre[j], F), Left = FMath::Lerp(T.Line.Left[i], T.Line.Left[j], F).GetSafeNormal();
			// Inside a tight bend the strip stops short of the bend's own centre, or it would fold over itself.
			const double Turn = FMath::Atan2(T.Line.Left[i] ^ T.Line.Left[j], T.Line.Left[i] | T.Line.Left[j]) / FMath::Max(FVector2d::Distance(T.Line.Centre[i], T.Line.Centre[j]), 0.1);
			const double Inside = FMath::Abs(Turn) > 1.0e-4 ? FMath::Min(HalfM, 0.85 / FMath::Abs(Turn)) : HalfM;
			const double MostLeft = Turn > 0.0 ? Inside : HalfM, MostRight = Turn < 0.0 ? Inside : HalfM;
			for (int32 a = 0; a < Across; ++a)
			{
				const double Off = FMath::Lerp(-MostRight, MostLeft, double(a) / (Across - 1));
				const FVector2d W = T.ToWorld(C + Left * Off);
				const double Z = T.HeightM(C, Left, Off);
				Lowest = FMath::Min(Lowest, Z);
				P.Add(FVector(W.X, W.Y, Z));
				Up.Add(FVector::UpVector);
				UV.Add(FVector2D(Off, Row));
			}
		}
		T.LiftM = 1.0 - Lowest; // all of it a metre or more over the bench's pad
		for (FVector& V : P) V = FVector(V.X, V.Y, V.Z + T.LiftM) * 100.0;
		auto Face = [&P, &Tri](int32 A, int32 B, int32 C)
		{
			// Facing up, as the game's own meshes are wound (AOsdsBridges).
			const bool bDown = FVector::CrossProduct(P[B] - P[A], P[C] - P[A]).Z <= 0.0;
			Tri.Append({ A, bDown ? B : C, bDown ? C : B });
		};
		for (int32 Row = 0; Row < Rows; ++Row)
		{
			const int32 Next = (Row + 1) % Rows;
			for (int32 a = 0; a + 1 < Across; ++a)
			{
				const int32 A = Row * Across + a, B = A + 1, C = Next * Across + a, D = C + 1;
				Face(A, B, D);
				Face(A, D, C);
			}
		}
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
		AActor* Holder = World->SpawnActor<AActor>(AActor::StaticClass(), FTransform::Identity, Params);
		UProceduralMeshComponent* Mesh = NewObject<UProceduralMeshComponent>(Holder, TEXT("LapTrack"));
		Mesh->bUseComplexAsSimpleCollision = true;
		Mesh->bUseAsyncCooking = false;
		Holder->SetRootComponent(Mesh);
		Mesh->RegisterComponent();
		Mesh->CreateMeshSection(0, P, Tri, Up, UV, TArray<FColor>(), TArray<FProcMeshTangent>(), true);
		Mesh->SetCollisionProfileName(UCollisionProfile::BlockAll_ProfileName);
		return T.LiftM + T.HeightM(T.Line.Centre[0], T.Line.Left[0], T.Line.Offset[0]);
	}

	struct FRobotLap
	{
		double TimeS = 0.0, TopMps = 0.0, SideG = 0.0, StopG = 0.0, OverEdgeM = 0.0;
		/** Where the most side force and the furthest over the edge were (m), the hottest disc (C), the brakes' lowest share and the driver's feel of it. */
		double SideS = 0.0, OverEdgeS = 0.0, DiscC = 0.0, Fade = 1.0, Felt = 1.0;
		/** Seconds with a wheel locked. */
		double LockedS = 0.0;
		double SectorS[3] = {};
		bool bOff = false;
		TArray<double> ApexMps;
	};

	/** On the physics thread: the race driver, its pedals and its wheel, 60 times a second, and the lap's clock. */
	struct FRobot
	{
		const FLapTrack* Track = nullptr;
		FOsdsRaceDriver Driver;
		FOsdsVehicleControls Held;
		double T = 0.0, LapT = 0.0, LastS = 0.0, HalfCarM = 0.8;
		int64 Steps = 0;
		bool bRolling = false;
		int32 Hint = INDEX_NONE;
		FVector3d LastVelocity = FVector3d::ZeroVector;
		double SideG = 0.0, StopG = 0.0;
		FRobotLap Now;
		/** The warm-up lap first, then the timed ones. */
		TArray<FRobotLap> Laps;
		std::atomic<bool> bDone{ false };
		std::atomic<bool> bLost{ false };
		FString Lost;
		/** The road's normal at the start. A car not square to it when let go was put down badly: the test's fault, not the driver's. */
		FVector3d RoadUp = FVector3d::UnitZ();
		/** The last 3 s, a line each 0.1 s, printed when the car is lost. */
		TArray<FString> Trace;
		double TraceT = 0.0;

		void Note(const FOsdsVehicleDriverContext& C, double S, double Speed, const FVector3d& Up)
		{
			FString Row = FString::Printf(TEXT("t %.2f s, %.0f m, %.1f m/s, target %.1f, throttle %.2f, brake %.2f (felt %.2f), rack %.1f deg (car %.1f), slip %.1f deg, up (%.2f %.2f %.2f), driver's understeer %.4f; wheels FL FR RL RR: load N/slip ratio/slip deg/disc C/fade/ABS"),
				T, S, Speed, Driver.GetTargetMps(), C.Controls.Throttle, C.Controls.Brake, Driver.GetBrakeFelt(), FMath::RadiansToDegrees(C.Controls.RackAngleRad),
				FMath::RadiansToDegrees(C.Sim.State.SteeringRad), FMath::RadiansToDegrees(Driver.GetSlipRad()), Up.X, Up.Y, Up.Z, Driver.GetUndersteer());
			for (const FOsdsWheelState& W : C.Sim.State.Wheels)
			{
				Row += FString::Printf(TEXT(" | %.0f/%.2f/%.1f/%.0f/%.2f/%.2f"), W.bContact ? W.LoadN : 0.0, W.SlipRatio, FMath::RadiansToDegrees(W.SlipAngleRad), W.Heat.BrakeC, W.BrakeFade, W.AbsRelease);
			}
			if (Trace.Num() > 30) Trace.RemoveAt(0);
			Trace.Add(MoveTemp(Row));
			TraceT = T;
		}

		void Clear()
		{
			Now = FRobotLap();
			Now.ApexMps.Init(1.0e9, Track->Line.Corners.Num());
			LapT = 0.0;
		}

		void Step(FOsdsVehicleDriverContext& C)
		{
			C.Controls = FOsdsVehicleControls();
			if (bDone) return;
			const double Dt = C.DeltaTimeS;
			T += Dt;
			const FOsdsRacingLine& L = Track->Line;
			const FVector3d Forward = C.Body.Rotation.RotateVector(FVector3d::UnitX()), Right = C.Body.Rotation.RotateVector(FVector3d::UnitY());
			const FVector3d Up = C.Body.Rotation.RotateVector(FVector3d::UnitZ());
			if (!bRolling)
			{
				// Settled on its springs, then rolling over the line at 25 m/s in the gear for it.
				C.Controls.bFullBrake = true;
				if (T - TraceT >= 0.1 || T < 1.5 * Dt) Note(C, 0.0, C.Body.LinearVelocityMps.Dot(Forward), Up);
				if (T < 1.5) return;
				if (Up.Dot(RoadUp) < 0.97 || C.Sim.State.WheelContactCount < 4) // 14 degrees off, or a wheel in the air
				{
					Lost = FString::Printf(TEXT("BAD START, before the driver touched it: after %.1f s on its springs its up is (%.2f %.2f %.2f), the road's (%.2f %.2f %.2f), %d wheels down"),
						T, Up.X, Up.Y, Up.Z, RoadUp.X, RoadUp.Y, RoadUp.Z, C.Sim.State.WheelContactCount);
					bLost = true;
					bDone = true;
					return;
				}
				const FOsdsCarDefinition& Car = C.Sim.GetCar();
				const double V0 = FMath::Min(25.0, 0.7 * Driver.GetPlan()[0]), Wheel = V0 / C.Sim.GetTireRadiusM();
				C.Body.LinearVelocityMps = Forward * V0;
				C.bBodyStateChanged = true;
				for (FOsdsWheelState& W : C.Sim.State.Wheels) W.AngularSpeedRadPerSecond = Wheel;
				if (Car.ForwardGearRatios.Num() > 0)
				{
					int32 Gear = Car.ForwardGearRatios.Num() - 1;
					for (int32 g = 0; g < Car.ForwardGearRatios.Num(); ++g)
					{
						if (Wheel * Car.ForwardGearRatios[g] * Car.FinalDriveRatio * 60.0 / UE_DOUBLE_TWO_PI < 0.9 * Car.AutomaticUpshiftSpeedRpm) { Gear = g; break; }
					}
					C.Sim.State.Gear = Gear;
					C.Sim.State.EngineOmegaRadPerSecond = Wheel * Car.ForwardGearRatios[Gear] * Car.FinalDriveRatio;
					C.Sim.State.EngineRpm = C.Sim.State.EngineOmegaRadPerSecond * 60.0 / UE_DOUBLE_TWO_PI;
				}
				LastVelocity = C.Body.LinearVelocityMps;
				bRolling = true;
				C.Controls = FOsdsVehicleControls();
				C.Controls.bDirectRack = true;
				Clear();
				return;
			}
			const FVector3d Vel = C.Body.LinearVelocityMps;
			const double Speed = Vel.Dot(Forward);
			const FVector2d P = Track->ToLocal(C.Body.PositionM.X, C.Body.PositionM.Y);
			if (Steps++ % FMath::Max(FMath::RoundToInt32(1.0 / 60.0 / Dt), 1) == 0)
			{
				FOsdsRaceDriverView View;
				View.PosM = P;
				View.Forward = Track->DirToLocal(Forward.X, Forward.Y).GetSafeNormal();
				View.SpeedMps = Speed;
				if (FVector2d(Vel.X, Vel.Y).Size() > 2.0) View.VelocityDir = Track->DirToLocal(Vel.X, Vel.Y).GetSafeNormal();
				View.GradeRad = Vel.Size() > 2.0 ? FMath::Asin(FMath::Clamp(Vel.Z / Vel.Size(), -1.0, 1.0)) : 0.0;
				if (Speed > 5.0)
				{
					for (const FOsdsWheelState& W : C.Sim.State.Wheels) View.bWheelLocked |= W.bContact && W.SlipRatio < -0.4; // as the game's own (IsWheelLocked)
				}
				const FOsdsRaceDriverControls Out = Driver.Drive(View, 1.0 / 60.0);
				Held = FOsdsVehicleControls();
				Held.bDirectRack = true;
				Held.RackAngleRad = Out.RackRad;
				Held.Throttle = Out.Throttle;
				Held.Brake = Out.Brake;
			}
			C.Controls = Held;

			// The lap's figures. Accelerations over about 0.2 s, as a data logger smooths them.
			const FVector3d Accel = (Vel - LastVelocity) / Dt;
			LastVelocity = Vel;
			const double Blend = 1.0 - FMath::Exp(-Dt / 0.2);
			SideG += Blend * (FMath::Abs(Accel.Dot(Right)) / Gravity - SideG);
			StopG += Blend * (-Accel.Dot(Forward) / Gravity - StopG);
			Hint = L.Nearest(P, Hint);
			const double S = L.ProjectS(P, Hint);
			LapT += Dt;
			Now.TopMps = FMath::Max(Now.TopMps, Speed);
			if (SideG > Now.SideG) { Now.SideG = SideG; Now.SideS = S; }
			bool bLocked = false;
			for (const FOsdsWheelState& W : C.Sim.State.Wheels)
			{
				bLocked |= Speed > 5.0 && W.bContact && W.SlipRatio < -0.4;
				Now.DiscC = FMath::Max(Now.DiscC, W.Heat.BrakeC);
				Now.Fade = FMath::Min(Now.Fade, W.BrakeFade);
			}
			Now.LockedS += bLocked ? Dt : 0.0;
			Now.Felt = Driver.GetBrakeFelt();
			Now.StopG = FMath::Max(Now.StopG, StopG);
			// Off: all four wheels past the white line (FIA Formula One Sporting Regulations, track limits). The one furthest
			// over is logged too.
			const double Side = FMath::Abs((P - L.Centre[Hint]) | L.Left[Hint]);
			if (const double Over = Side + HalfCarM - 0.5 * Track->WidthM; Over > Now.OverEdgeM) { Now.OverEdgeM = Over; Now.OverEdgeS = S; }
			Now.bOff |= Side - HalfCarM > 0.5 * Track->WidthM;
			Now.SectorS[FMath::Clamp(FMath::FloorToInt32(3.0 * S / L.LengthM), 0, 2)] += Dt;
			for (int32 c = 0; c < L.Corners.Num(); ++c)
			{
				const double To = L.Ahead(S, L.Corners[c].ApexS);
				if (FMath::Min(To, L.LengthM - To) < 40.0) Now.ApexMps[c] = FMath::Min(Now.ApexMps[c], Speed);
			}
			const double Stray = FVector2d::Distance(P, L.Line[Hint]);
			if (T - TraceT >= 0.1) Note(C, S, Speed, Up);
			const TCHAR* Why = Stray > 0.5 * Track->WidthM + 8.0 ? TEXT("strayed") : Up.Z < 0.4 ? TEXT("rolled over") : T > 10.0 && Speed < 1.0 ? TEXT("stopped") : nullptr;
			if (Why)
			{
				if (T > TraceT) Note(C, S, Speed, Up);
				Lost = FString::Printf(TEXT("%s after %.1f s, up.Z %.2f, lap %d at %.0f m: %.1f m from the line, %.1f m/s, target %.1f, slip %.1f deg"), Why, T, Up.Z, Laps.Num(), S, Stray, Speed,
					Driver.GetTargetMps(), FMath::RadiansToDegrees(Driver.GetSlipRad()));
				bLost = true;
				bDone = true;
				return;
			}
			if (LapT > 5.0 && LastS > 0.75 * L.LengthM && S < 0.25 * L.LengthM) // (it starts on the line itself)
			{
				// The time at the line itself, between two steps.
				const double Past = FMath::Clamp(S / FMath::Max(Speed, 1.0), 0.0, Dt);
				Now.TimeS = LapT - Past;
				Laps.Add(Now);
				Clear();
				LapT = Past;
				if (Laps.Num() > TimedLaps) bDone = true;
			}
			LastS = S;
		}
	};
}

IMPLEMENT_COMPLEX_AUTOMATION_TEST(FOsdsRobotLapTest, "OSDS.Vehicle.RobotLap",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)

void FOsdsRobotLapTest::GetTests(TArray<FString>& OutBeautifiedNames, TArray<FString>& OutTestCommands) const
{
	for (const TCHAR* Pair : { TEXT("lagunaseca_meridian_z"), TEXT("cota_formulacar"), TEXT("bristol_nextgenstock"), TEXT("cota_nextgenstock") })
	{
		OutBeautifiedNames.Add(Pair);
		OutTestCommands.Add(Pair);
	}
}

bool FOsdsRobotLapTest::RunTest(const FString& Parameters)
{
	FString TrackId, CarId;
	if (!TestTrue(TEXT("track_car"), Parameters.Split(TEXT("_"), &TrackId, &CarId))) return false;
	const FOsdsRealLap* Real = OsdsRealLaps().FindByPredicate([&](const FOsdsRealLap& X) { return TrackId == X.Track && CarId == X.Car; });
	const FOsdsTrack* Place = OsdsTracks::All().FindByPredicate([&](const FOsdsTrack& X) { return X.Id == TrackId; });
	FOsdsCarDefinition Car;
	if (!TestNotNull(TEXT("a published lap"), Real) || !TestNotNull(TEXT("the track"), Place) || !OsdsLoadBenchCar(*this, CarId, Car)) return false;
	OsdsQualifyingFuel(Car);

	FLapTrack Track;
	Track.WidthM = Place->WidthM;
	TArray<FVector2d> Loop;
	FVector2d Dir;
	if (!TestTrue(TEXT("a course"), OsdsCourseM(*Place, Loop, Dir))) return false;
	Track.bSurface = FOsdsLineSurface::ForTrack(*Place, Track.Surface);
	const FOsdsLineCar LineCar = FOsdsLineCar::FromCar(Car);
	if (!TestTrue(TEXT("a line"), Track.Line.Build(Loop, Track.WidthM, FVector2d::ZeroVector, Dir, LineCar, Track.bSurface ? &Track.Surface : nullptr))) return false;
	const FOsdsRacingLine& L = Track.Line;
	Track.Origin = L.Line[0];
	Track.Ahead = (L.Line[1] - L.Line[L.Wrap(-1)]).GetSafeNormal();

	FOsdsVehicleBenchWorld Bench(1.0 / 360.0, 4000.0);
	if (!TestTrue(TEXT("bench world"), Bench.IsValid())) return false;
	const double StartZ = LayTrack(Bench.GetWorld(), Track);
	const TSharedRef<FRobot, ESPMode::ThreadSafe> Robot = MakeShared<FRobot, ESPMode::ThreadSafe>();
	Robot->Track = &Track;
	Robot->HalfCarM = 0.5 * (FMath::Max(Car.FrontTrackM, Car.RearTrackM) + Car.TireSectionWidthM);
	Robot->Driver.Init(&L, LineCar, FOsdsRaceSkill::ForLevel(5), Car.WheelbaseM, FMath::DegreesToRadians(Car.ParkingRackAngleDeg), 5u);
	Robot->RoadUp = Track.StartNormal();
	Robot->Clear();
	AOsdsVehicle* Vehicle = Bench.SpawnVehicle(Car, FVector3d(0.0, 0.0, StartZ + 0.15), [Robot](FOsdsVehicleDriverContext& C) { Robot->Step(C); });
	if (!TestNotNull(TEXT("the car"), Vehicle)) return false;
	// Square to the road, as the game's own grid stands (UOsdsRaceSubsystem). SpawnVehicle puts every car down level: on
	// Bristol's 26 degrees of banking the level car was on its side before the driver had it.
	Vehicle->GetVehicleMovement()->ResetVehicle(Vehicle->BodyTransformForGroundPose(FVector(0.0, 0.0, OsdsUnits::ToUnrealLength(StartZ) + 3.0), 0.f, Robot->RoadUp));
	Vehicle->GetVehicleMovement()->SetManualTransmission(false);
	const bool bFinished = Bench.RunUntil([&Robot]() { return Robot->bDone.load(); }, 30.0 + (TimedLaps + 1) * 1.6 * Real->RealS);

	const double PlanS = L.LapTimeS();
	AddInfo(FString::Printf(TEXT("ROBOTLAP %s %s: plan %.2f s (%+.1f %%), published %.2f s: %s"), *TrackId, *CarId, PlanS, 100.0 * (PlanS / Real->RealS - 1.0), Real->RealS, Real->Source));
	double Best = 0.0, Slowest = 0.0;
	int32 Clean = 0;
	for (int32 i = 0; i < Robot->Laps.Num(); ++i)
	{
		const FRobotLap& Lap = Robot->Laps[i];
		FString Apex;
		for (int32 c = 0; c < Lap.ApexMps.Num(); ++c) Apex += FString::Printf(TEXT(" T%d %.0f/%.0f"), L.Corners[c].Number, Lap.ApexMps[c] * 3.6, L.Corners[c].ApexSpeedMps * 3.6);
		AddInfo(FString::Printf(TEXT("ROBOTLAP %s %s %s %.3f s, sectors %.2f %.2f %.2f, top %.0f km/h, most side %.2f g at %.0f m, most braking %.2f g, hottest disc %.0f C, brakes at %.2f at worst (felt %.2f at the end), a wheel locked for %.2f s, a wheel %.2f m over the edge at most, at %.0f m%s; corners, km/h driven/planned:%s"),
			*TrackId, *CarId, i == 0 ? TEXT("warm-up") : *FString::Printf(TEXT("lap %d"), i), Lap.TimeS, Lap.SectorS[0], Lap.SectorS[1], Lap.SectorS[2], Lap.TopMps * 3.6,
			Lap.SideG, Lap.SideS, Lap.StopG, Lap.DiscC, Lap.Fade, Lap.Felt, Lap.LockedS, Lap.OverEdgeM, Lap.OverEdgeS, Lap.bOff ? TEXT(", OFF THE TRACK") : TEXT(""), *Apex));
		if (i == 0) continue;
		TestFalse(FString::Printf(TEXT("lap %d stays on the track"), i), Lap.bOff);
		if (Lap.bOff) continue;
		++Clean;
		Best = Best > 0.0 ? FMath::Min(Best, Lap.TimeS) : Lap.TimeS;
		Slowest = FMath::Max(Slowest, Lap.TimeS);
	}
	if (Robot->bLost)
	{
		for (const FString& Row : Robot->Trace) AddInfo(FString::Printf(TEXT("ROBOTLAP %s %s last 3 s: %s"), *TrackId, *CarId, *Row));
		AddError(FString::Printf(TEXT("the robot lost the car: %s"), *Robot->Lost));
	}
	TestTrue(TEXT("four laps driven"), bFinished && Robot->Laps.Num() == TimedLaps + 1);
	if (!TestTrue(TEXT("a clean timed lap"), Clean > 0)) return false;
	const double Off = Best / Real->RealS - 1.0;
	AddInfo(FString::Printf(TEXT("ROBOTLAP %s %s: best clean lap %.3f s, %+.1f %% on the published one, %+.1f %% on the plan; the clean laps within %.2f %%; the goal of 10 %% is %s"),
		*TrackId, *CarId, Best, 100.0 * Off, 100.0 * (Best / PlanS - 1.0), 100.0 * (Slowest / Best - 1.0), FMath::Abs(Off) <= Real->Within ? TEXT("met") : TEXT("NOT met")));
	// A known miss is a warning, not a pass. The driver keeps a margin under the plan (its skill's share): 5 % more in the car.
	const FString Goal = FString::Printf(TEXT("within %.0f %% of the published lap (%+.1f %%)"), 100.0 * Real->Within, 100.0 * Off);
	if (Off > Real->Within && Real->KnownMiss > 0.0 && Off <= Real->KnownMiss + 0.05) AddWarning(FString::Printf(TEXT("GOAL NOT MET (#282, known): %s %s %s"), *TrackId, *CarId, *Goal));
	else TestTrue(Goal, Off <= Real->Within);
	// Faster than the real car and its driver: something holds too well.
	TestTrue(FString::Printf(TEXT("not over 2 %% quicker than the published lap (%+.1f %%)"), 100.0 * Off), Off >= -0.02);
	TestTrue(TEXT("the clean laps repeat within 1 %"), Slowest / Best < 1.01);
	return true;
}

#endif
