// Copyright OSDS contributors. All Rights Reserved.

#include "Misc/AutomationTest.h"

#if WITH_DEV_AUTOMATION_TESTS

#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Tests/VehicleBenchWorld.h"
#include "Tests/VehicleBenches.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "Vehicle/OsdsVehicleSim.h"

namespace
{
	constexpr EAutomationTestFlags TelemetryTestFlags = EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext |
		EAutomationTestFlags::EngineFilter;

	// The Odyssey's overall steering ratio, as Content/Vehicles/CarPresentation.json has it (estimate).
	constexpr double OdysseySteeringRatio = 16.0;

	struct FSample
	{
		double T = 0.0, SpeedMps = 0.0, WheelLeftDeg = 0.0, LatRight = 0.0;
	};

	bool LoadRun(const FString& Name, TArray<FSample>& Out)
	{
		TArray<FString> Lines;
		if (!FFileHelper::LoadFileToStringArray(Lines, *(FPaths::ProjectDir() / TEXT("data/telemetry/comma-odyssey2018") / Name + TEXT(".csv"))))
		{
			return false;
		}
		for (int32 i = 1; i < Lines.Num(); ++i)
		{
			TArray<FString> F;
			Lines[i].ParseIntoArray(F, TEXT(","));
			if (F.Num() >= 4)
			{
				Out.Add({ FCString::Atod(*F[0]), FCString::Atod(*F[1]), FCString::Atod(*F[2]), FCString::Atod(*F[3]) });
			}
		}
		return Out.Num() > 100;
	}

	// Mean over 0.5 s (5 samples at 10 Hz): the recorded side acceleration is noisy.
	TArray<double> Smooth(const TArray<double>& In)
	{
		TArray<double> Out;
		for (int32 i = 0; i < In.Num(); ++i)
		{
			double Sum = 0.0;
			int32 N = 0;
			for (int32 k = FMath::Max(i - 2, 0); k <= FMath::Min(i + 2, In.Num() - 1); ++k, ++N) Sum += In[k];
			Out.Add(Sum / N);
		}
		return Out;
	}
}

/**
 * A real 2018 Odyssey's recorded steering wheel and speed, driven through our Odyssey on flat
 * ground: side acceleration (speed x yaw rate) and speed against the recording. The only fitted
 * number is the steering wheel's centre offset, read from the run's own straight stretches.
 * Pass bands set before the first run (estimates): side acceleration within 0.6 m/s2 RMS and a
 * gain of 0.7 to 1.3, speed within 1 m/s RMS.
 */
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsVehicleTelemetryOdysseyTest, "OSDS.Vehicle.Telemetry.Odyssey", TelemetryTestFlags)
bool FOsdsVehicleTelemetryOdysseyTest::RunTest(const FString& Parameters)
{
	for (const TCHAR* Run : { TEXT("bends_20mps"), TEXT("bend_20mps"), TEXT("town_15mps"), TEXT("road_27mps") })
	{
		TArray<FSample> Samples;
		if (!TestTrue(FString::Printf(TEXT("%s: recording loads"), Run), LoadRun(Run, Samples)))
		{
			return false;
		}
		FOsdsCarDefinition Car;
		if (!OsdsLoadBenchCar(*this, TEXT("odyssey18"), Car))
		{
			return false;
		}
		double Offset = 0.0;
		int32 Straight = 0;
		for (const FSample& S : Samples)
		{
			if (FMath::Abs(S.LatRight) < 0.15) { Offset += S.WheelLeftDeg; ++Straight; }
		}
		Offset = Straight > 0 ? Offset / Straight : 0.0;

		// Run up in a straight line to the first speed, then replay. Filled on the physics thread
		// (single-threaded bench, so reading it between ticks is safe).
		struct FReplay
		{
			double Start = -1.0, SpeedI = 0.0;
			TArray<double> Lat, Speed;
		};
		TSharedRef<FReplay> Replay = MakeShared<FReplay>();
		auto Driver = [Replay, Samples, Offset](FOsdsVehicleDriverContext& C)
		{
			const FVector3d Forward = C.Body.Rotation.RotateVector(FVector3d::UnitX());
			const double Speed = C.Body.LinearVelocityMps.Dot(Forward);
			if (Replay->Start < 0.0 && C.SimTimeS > 1.0 && Speed >= Samples[0].SpeedMps) Replay->Start = C.SimTimeS;
			const bool bReplaying = Replay->Start >= 0.0;
			const double T = bReplaying ? C.SimTimeS - Replay->Start : 0.0;
			const int32 I = FMath::Clamp(FMath::FloorToInt(T * 10.0), 0, Samples.Num() - 2);
			const double A = FMath::Clamp(T * 10.0 - I, 0.0, 1.0);
			const double Target = FMath::Lerp(Samples[I].SpeedMps, Samples[I + 1].SpeedMps, A);
			const double Wanted = bReplaying ? Target + (Samples[I + 1].SpeedMps - Samples[I].SpeedMps) * 3.0 : Target + 2.0;
			if (bReplaying) Replay->SpeedI = FMath::Clamp(Replay->SpeedI + (Target - Speed) * C.DeltaTimeS * 0.12, -0.3, 0.75);
			C.Controls.Throttle = C.SimTimeS > 1.0 ? FMath::Clamp((Wanted - Speed) * 0.3 + Replay->SpeedI, 0.0, 1.0) : 0.0;
			C.Controls.Brake = bReplaying ? FMath::Clamp((Speed - Wanted - 0.5) * 0.15, 0.0, 0.5) : 0.0;
			C.Controls.bDirectRack = true;
			const double WheelRightDeg = bReplaying ? -(FMath::Lerp(Samples[I].WheelLeftDeg, Samples[I + 1].WheelLeftDeg, A) - Offset) : 0.0;
			C.Controls.RackAngleRad = FMath::DegreesToRadians(WheelRightDeg / OdysseySteeringRatio);
			// One row per recorded sample.
			if (bReplaying && Replay->Lat.Num() < Samples.Num() && T >= Samples[Replay->Lat.Num()].T)
			{
				Replay->Lat.Add(Speed * C.Body.AngularVelocityRadPerSecond.Z);
				Replay->Speed.Add(Speed);
			}
		};
		FOsdsVehicleBenchWorld Bench(OsdsShippingFixedStepS, 3000.0, true);
		if (!TestNotNull(TEXT("vehicle"), Bench.SpawnVehicle(Car, FVector3d(-1500.0, 0.0, 0.05), Driver)))
		{
			return false;
		}
		Bench.RunUntil([Replay, &Samples]() { return Replay->Lat.Num() >= Samples.Num(); }, 90.0);
		if (!TestEqual(FString::Printf(TEXT("%s: the whole run replayed"), Run), Replay->Lat.Num(), Samples.Num()))
		{
			return false;
		}
		TArray<double> RealLat;
		for (const FSample& S : Samples) RealLat.Add(S.LatRight);
		const TArray<double> Real = Smooth(RealLat), Sim = Smooth(Replay->Lat);
		double LatSq = 0.0, SpeedSq = 0.0, Cross = 0.0, RealSq = 0.0;
		for (int32 i = 0; i < Samples.Num(); ++i)
		{
			LatSq += FMath::Square(Sim[i] - Real[i]);
			SpeedSq += FMath::Square(Replay->Speed[i] - Samples[i].SpeedMps);
			Cross += Sim[i] * Real[i];
			RealSq += Real[i] * Real[i];
		}
		const double LatRms = FMath::Sqrt(LatSq / Samples.Num());
		const double SpeedRms = FMath::Sqrt(SpeedSq / Samples.Num());
		const double Gain = Cross / FMath::Max(RealSq, 1.0e-9);
		const FString Line = FString::Printf(TEXT("TELEMETRY odyssey18 %s: side accel RMS error %.3f m/s2, gain %.3f, speed RMS error %.2f m/s, wheel offset %.2f deg"),
			Run, LatRms, Gain, SpeedRms, Offset);
		UE_LOG(LogTemp, Display, TEXT("%s"), *Line);
		AddInfo(Line);
		TestTrue(FString::Printf(TEXT("%s: side acceleration RMS %.3f m/s2 at most 0.6"), Run, LatRms), LatRms <= 0.6);
		TestTrue(FString::Printf(TEXT("%s: side acceleration gain %.3f in 0.7 to 1.3"), Run, Gain), Gain >= 0.7 && Gain <= 1.3);
		TestTrue(FString::Printf(TEXT("%s: speed RMS %.2f m/s at most 1"), Run, SpeedRms), SpeedRms <= 1.0);
	}
	return true;
}

#endif
