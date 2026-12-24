// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/CarDefinitionLoader.h"

#include "Dom/JsonValue.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Vehicle/OsdsPlayerCars.h"
#include "Vehicle/OsdsVehicleDynamics.h"

namespace OsdsCarData
{
	static bool Fail(FString& OutError, const FString& Path, const FString& Field, const FString& Reason)
	{
		OutError = FString::Printf(TEXT("%s: %s: %s"), *Path, *Field, *Reason);
		return false;
	}

	static const TSharedPtr<FJsonValue>* FindValue(const FJsonObject& Json, const TCHAR* Key)
	{
		return Json.Values.Find(Key);
	}

	static bool ReadNumberIfPresent(const FJsonObject& Json, const TCHAR* Key, double& OutValue,
		const FString& Path, FString& OutError)
	{
		const TSharedPtr<FJsonValue>* Value = FindValue(Json, Key);
		if (!Value)
		{
			return true;
		}
		if (!Value->IsValid() || (*Value)->Type != EJson::Number)
		{
			return Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Key), TEXT("must be a JSON number"));
		}
		OutValue = (*Value)->AsNumber();
		if (!FMath::IsFinite(OutValue))
		{
			return Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Key), TEXT("must be finite"));
		}
		return true;
	}

	static bool ReadIntegerIfPresent(const FJsonObject& Json, const TCHAR* Key, int32& OutValue,
		const FString& Path, FString& OutError)
	{
		double Number = static_cast<double>(OutValue);
		if (!ReadNumberIfPresent(Json, Key, Number, Path, OutError))
		{
			return false;
		}
		if (!FindValue(Json, Key))
		{
			return true;
		}
		if (Number < 0.0 || Number > static_cast<double>(MAX_int32))
		{
			return Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Key), TEXT("must be a non-negative 32-bit integer"));
		}
		const int32 Integer = static_cast<int32>(Number);
		if (static_cast<double>(Integer) != Number)
		{
			return Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Key), TEXT("must be an integer"));
		}
		OutValue = Integer;
		return true;
	}

	static bool ReadStringIfPresent(const FJsonObject& Json, const TCHAR* Key, FString& OutValue,
		const FString& Path, FString& OutError)
	{
		const TSharedPtr<FJsonValue>* Value = FindValue(Json, Key);
		if (!Value)
		{
			return true;
		}
		if (!Value->IsValid() || (*Value)->Type != EJson::String)
		{
			return Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Key), TEXT("must be a JSON string"));
		}
		OutValue = (*Value)->AsString();
		return true;
	}

	static bool ReadBoolIfPresent(const FJsonObject& Json, const TCHAR* Key, bool& OutValue,
		const FString& Path, FString& OutError)
	{
		const TSharedPtr<FJsonValue>* Value = FindValue(Json, Key);
		if (!Value)
		{
			return true;
		}
		if (!Value->IsValid() || (*Value)->Type != EJson::Boolean)
		{
			return Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Key), TEXT("must be a JSON boolean"));
		}
		OutValue = (*Value)->AsBool();
		return true;
	}

	static bool ReadNumberArrayIfPresent(const FJsonObject& Json, const TCHAR* Key, TArray<double>& OutValues,
		const FString& Path, FString& OutError)
	{
		const TSharedPtr<FJsonValue>* Value = FindValue(Json, Key);
		if (!Value)
		{
			return true;
		}
		if (!Value->IsValid() || (*Value)->Type != EJson::Array)
		{
			return Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Key), TEXT("must be a JSON array"));
		}
		TArray<double> Candidate;
		for (int32 Index = 0; Index < (*Value)->AsArray().Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& Item = (*Value)->AsArray()[Index];
			if (!Item.IsValid() || Item->Type != EJson::Number || !FMath::IsFinite(Item->AsNumber()))
			{
				return Fail(OutError, Path, FString::Printf(TEXT("field '%s[%d]'"), Key, Index), TEXT("must be a finite JSON number"));
			}
			Candidate.Add(Item->AsNumber());
		}
		OutValues = MoveTemp(Candidate);
		return true;
	}

	static bool ReadStringArrayIfPresent(const FJsonObject& Json, const TCHAR* Key, TArray<FString>& OutValues,
		const FString& Path, FString& OutError)
	{
		const TSharedPtr<FJsonValue>* Value = FindValue(Json, Key);
		if (!Value)
		{
			return true;
		}
		if (!Value->IsValid() || (*Value)->Type != EJson::Array)
		{
			return Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Key), TEXT("must be a JSON array"));
		}
		TArray<FString> Candidate;
		for (int32 Index = 0; Index < (*Value)->AsArray().Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& Item = (*Value)->AsArray()[Index];
			if (!Item.IsValid() || Item->Type != EJson::String)
			{
				return Fail(OutError, Path, FString::Printf(TEXT("field '%s[%d]'"), Key, Index), TEXT("must be a JSON string"));
			}
			Candidate.Add(Item->AsString());
		}
		OutValues = MoveTemp(Candidate);
		return true;
	}

	static bool ReadVector3IfPresent(const FJsonObject& Json, const TCHAR* Key, FVector3d& OutValue,
		const FString& Path, FString& OutError)
	{
		TArray<double> Values;
		if (!ReadNumberArrayIfPresent(Json, Key, Values, Path, OutError))
		{
			return false;
		}
		if (!FindValue(Json, Key))
		{
			return true;
		}
		if (Values.Num() != 3)
		{
			return Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Key), TEXT("must contain exactly three values"));
		}
		OutValue = FVector3d(Values[0], Values[1], Values[2]);
		return true;
	}

	static bool ReadTorqueCurveIfPresent(const FJsonObject& Json, TArray<FOsdsTorqueCurvePoint>& OutCurve,
		const FString& Path, FString& OutError)
	{
		const TSharedPtr<FJsonValue>* Value = FindValue(Json, TEXT("torque_curve"));
		if (!Value)
		{
			return true;
		}
		if (!Value->IsValid() || (*Value)->Type != EJson::Array)
		{
			return Fail(OutError, Path, TEXT("field 'torque_curve'"), TEXT("must be an array of [rpm, Nm] pairs"));
		}
		TArray<FOsdsTorqueCurvePoint> Candidate;
		for (int32 Index = 0; Index < (*Value)->AsArray().Num(); ++Index)
		{
			const TSharedPtr<FJsonValue>& Row = (*Value)->AsArray()[Index];
			if (!Row.IsValid() || Row->Type != EJson::Array || Row->AsArray().Num() != 2 ||
				!Row->AsArray()[0].IsValid() || Row->AsArray()[0]->Type != EJson::Number ||
				!Row->AsArray()[1].IsValid() || Row->AsArray()[1]->Type != EJson::Number)
			{
				return Fail(OutError, Path, FString::Printf(TEXT("field 'torque_curve[%d]'"), Index), TEXT("must be a numeric [rpm, Nm] pair"));
			}
			Candidate.Add({Row->AsArray()[0]->AsNumber(), Row->AsArray()[1]->AsNumber()});
		}
		OutCurve = MoveTemp(Candidate);
		return true;
	}

	static bool ReadDamperDynoIfPresent(const FJsonObject& Json,
		TArray<TArray<FOsdsDamperDynoPoint>>& OutTables, const FString& Path, FString& OutError)
	{
		const TSharedPtr<FJsonValue>* Value = FindValue(Json, TEXT("damper_dyno"));
		if (!Value)
		{
			return true;
		}
		if (!Value->IsValid() || (*Value)->Type != EJson::Array)
		{
			return Fail(OutError, Path, TEXT("field 'damper_dyno'"), TEXT("must be an array with front and rear tables"));
		}
		TArray<TArray<FOsdsDamperDynoPoint>> Candidate;
		for (int32 Axle = 0; Axle < (*Value)->AsArray().Num(); ++Axle)
		{
			const TSharedPtr<FJsonValue>& Table = (*Value)->AsArray()[Axle];
			if (!Table.IsValid() || Table->Type != EJson::Array)
			{
				return Fail(OutError, Path, FString::Printf(TEXT("field 'damper_dyno[%d]'"), Axle), TEXT("must be an array of [in/s, compression lbf, rebound lbf] rows"));
			}
			TArray<FOsdsDamperDynoPoint> Points;
			for (int32 PointIndex = 0; PointIndex < Table->AsArray().Num(); ++PointIndex)
			{
				const TSharedPtr<FJsonValue>& Row = Table->AsArray()[PointIndex];
				if (!Row.IsValid() || Row->Type != EJson::Array || Row->AsArray().Num() != 3)
				{
					return Fail(OutError, Path, FString::Printf(TEXT("field 'damper_dyno[%d][%d]'"), Axle, PointIndex), TEXT("must contain three values"));
				}
				for (const TSharedPtr<FJsonValue>& Number : Row->AsArray())
				{
					if (!Number.IsValid() || Number->Type != EJson::Number || !FMath::IsFinite(Number->AsNumber()))
					{
						return Fail(OutError, Path, FString::Printf(TEXT("field 'damper_dyno[%d][%d]'"), Axle, PointIndex), TEXT("must contain finite numbers"));
					}
				}
				Points.Add({Row->AsArray()[0]->AsNumber(), Row->AsArray()[1]->AsNumber(), Row->AsArray()[2]->AsNumber()});
			}
			Candidate.Add(MoveTemp(Points));
		}
		OutTables = MoveTemp(Candidate);
		return true;
	}

	static bool RequireFields(const FJsonObject& Json, const FString& Path, FString& OutError)
	{
		static const TCHAR* Required[] = {
			TEXT("id"), TEXT("name"), TEXT("make"), TEXT("body"), TEXT("seats"),
			TEXT("mass_kg"), TEXT("front_weight"), TEXT("cg_height_m"), TEXT("inertia"),
			TEXT("wheelbase_m"), TEXT("track_front_m"), TEXT("track_rear_m"),
			TEXT("tire_width_m"), TEXT("tire_aspect_ratio"), TEXT("rim_in"),
			TEXT("static_mu"), TEXT("engine"), TEXT("torque_curve"), TEXT("gears"),
			TEXT("reverse_ratio"), TEXT("final_drive"), TEXT("transmission"), TEXT("layout"),
			TEXT("target_0_60_s"), TEXT("target_70_0_ft"), TEXT("target_skidpad_g"), TEXT("sources")
		};
		for (const TCHAR* Field : Required)
		{
			if (!Json.Values.Contains(Field))
			{
				return Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Field), TEXT("is required"));
			}
		}
		return true;
	}

	static bool CheckAxlePair(const TArray<double>& Values, const TCHAR* Field, const FString& Path, FString& OutError)
	{
		return Values.Num() == 2 || Fail(OutError, Path, FString::Printf(TEXT("field '%s'"), Field), TEXT("must contain [front, rear] values"));
	}

	static bool Validate(const FOsdsCarDefinition& Car, const FString& Path, FString& OutError)
	{
		if (Car.Id.IsEmpty() || Car.Name.IsEmpty() || Car.Body.IsEmpty())
		{
			return Fail(OutError, Path, TEXT("identity"), TEXT("id, name, and body must not be empty"));
		}
		if (Car.SeatCount <= 0 || Car.MassKg <= 0.0 || Car.CenterOfGravityHeightM <= 0.0 || Car.WheelbaseM <= 0.0 ||
			Car.FrontTrackM <= 0.0 || Car.RearTrackM <= 0.0 || Car.TireSectionWidthM <= 0.0 ||
			Car.TireAspectRatio <= 0.0 || Car.RimDiameterIn <= 0.0)
		{
			return Fail(OutError, Path, TEXT("physical dimensions"), TEXT("mass, dimensions, tire size, and seat count must be positive"));
		}
		if (Car.FrontWeightFraction <= 0.0 || Car.FrontWeightFraction >= 1.0)
		{
			return Fail(OutError, Path, TEXT("field 'front_weight'"), TEXT("must be a fraction strictly between 0 and 1"));
		}
		if (Car.InertiaKgM2.X <= 0.0 || Car.InertiaKgM2.Y <= 0.0 || Car.InertiaKgM2.Z <= 0.0 ||
			Car.CollisionBoxSizeM.X <= 0.0 || Car.CollisionBoxSizeM.Y <= 0.0 || Car.CollisionBoxSizeM.Z <= 0.0)
		{
			return Fail(OutError, Path, TEXT("inertia/collision_box"), TEXT("all three SI values must be positive"));
		}
		if (Car.PeakLongitudinalFrictionCoefficient <= 0.0 || Car.MinimumFrictionCoefficient < 0.0 ||
			Car.MaximumFrictionCoefficient < Car.MinimumFrictionCoefficient || Car.ReferenceCornerLoadN <= 0.0 ||
			Car.WheelRotationalInertiaKgM2 <= 0.0 || Car.TireRelaxationLengthM <= 0.0)
		{
			return Fail(OutError, Path, TEXT("tire data"), TEXT("friction, reference load, wheel inertia, or relaxation length is outside its valid range"));
		}
		if (Car.RoadLoadRollingCoefficient < 0.0 || Car.RoadLoadRollingCoefficient > 0.05 || Car.RoadLoadNPerMps < 0.0 || Car.RoadLoadNPerMps > 50.0)
		{
			return Fail(OutError, Path, TEXT("road_load_crr/road_load_n_per_mps"), TEXT("must be 0 to 0.05 and 0 to 50 N per m/s"));
		}
		if (Car.DragHeightM < 0.0 || Car.DragHeightM > 2.0 || Car.SideAreaM2 < 0.0 || Car.SideAreaM2 > 15.0 || FMath::Abs(Car.SideCentreXM) > 3.0)
		{
			return Fail(OutError, Path, TEXT("drag_height_m/side_area_m2/side_centre_x_m"), TEXT("must be 0 to 2 m, 0 to 15 m2 and within 3 m of the centre of mass"));
		}
		if (Car.RaceBrakeFrontShare != 0.0 && (Car.RaceBrakeFrontShare < 0.4 || Car.RaceBrakeFrontShare > 0.9))
		{
			return Fail(OutError, Path, TEXT("race_brake_front_share"), TEXT("must be 0.4 to 0.9, or 0 for none"));
		}
		for (const TArray<double>* Pair : { &Car.TireWidthMByAxle, &Car.RaceRollCentreHeightMByAxle, &Car.RaceAntiDiveFractionByAxle, &Car.RaceAntiSquatFractionByAxle })
		{
			if (Pair->Num() != 0 && Pair->Num() != 2)
			{
				return Fail(OutError, Path, TEXT("tire_width_by_axle_m/race_roll_centre_m/race_anti_dive/race_anti_squat"), TEXT("must have two values: front, rear"));
			}
		}
		if (Car.TireWidthMByAxle.Num() == 2 && (Car.TireWidthMByAxle[0] < 0.1 || Car.TireWidthMByAxle[1] < 0.1))
		{
			return Fail(OutError, Path, TEXT("tire_width_by_axle_m"), TEXT("must be 0.1 m or more"));
		}
		if (Car.DrivelineEfficiencyFraction <= 0.0 || Car.DrivelineEfficiencyFraction > 1.0 ||
			Car.ReverseGearRatio <= 0.0 || Car.FinalDriveRatio <= 0.0 || Car.ForwardGearRatios.IsEmpty())
		{
			return Fail(OutError, Path, TEXT("gearbox data"), TEXT("ratios must be positive and efficiency must be in (0, 1]"));
		}
		if (Car.DrivetrainLayout != TEXT("rwd") && Car.DrivetrainLayout != TEXT("fwd") && Car.DrivetrainLayout != TEXT("awd"))
		{
			return Fail(OutError, Path, TEXT("field 'layout'"), TEXT("must be rwd, fwd, or awd"));
		}
		if (Car.EngineKind != TEXT("combustion") && Car.EngineKind != TEXT("electric"))
		{
			return Fail(OutError, Path, TEXT("field 'engine'"), TEXT("must be combustion or electric"));
		}
		if (Car.EngineKind == TEXT("electric") && Car.ElectricMotorPeakTorqueNm <= 0.0 && Car.ElectricMotorPeakPowerW <= 0.0)
		{
			return Fail(OutError, Path, TEXT("motor data"), TEXT("electric cars require positive peak torque or peak power"));
		}
		if (Car.EngineKind == TEXT("combustion") && Car.EngineTorqueCurve.Num() < 2)
		{
			return Fail(OutError, Path, TEXT("field 'torque_curve'"), TEXT("combustion cars require at least two curve points"));
		}
		for (int32 Index = 0; Index < Car.ForwardGearRatios.Num(); ++Index)
		{
			if (Car.ForwardGearRatios[Index] <= 0.0)
			{
				return Fail(OutError, Path, FString::Printf(TEXT("field 'gears[%d]'"), Index), TEXT("must be a positive ratio"));
			}
		}
		for (int32 Index = 0; Index < Car.EngineTorqueCurve.Num(); ++Index)
		{
			const FOsdsTorqueCurvePoint& Point = Car.EngineTorqueCurve[Index];
			if (Point.EngineSpeedRpm < 0.0 || Point.EngineTorqueNm < 0.0 ||
				(Index > 0 && Point.EngineSpeedRpm <= Car.EngineTorqueCurve[Index - 1].EngineSpeedRpm))
			{
				return Fail(OutError, Path, FString::Printf(TEXT("field 'torque_curve[%d]'"), Index), TEXT("rpm must increase and rpm/torque must be non-negative"));
			}
		}
		if (Car.TargetZeroToSixtySeconds <= 0.0 || Car.TargetSeventyToZeroFeet <= 0.0 || Car.TargetSkidpadG <= 0.0)
		{
			return Fail(OutError, Path, TEXT("calibration targets"), TEXT("all three targets must be positive"));
		}

		const TArray<double>* AxlePairs[] = {
			&Car.AxleGripMultiplier, &Car.AxleSlipStiffness, &Car.CoilSpringRateLbfPerInByAxle, &Car.SpringLeverRatioByAxle,
			&Car.WheelSpringRateNPerMByAxle, &Car.AntiRollBarDiameterMByAxle,
			&Car.AntiRollBarTorsionLengthMByAxle, &Car.AntiRollBarArmLengthMByAxle,
			&Car.AntiRollBarLeverRatioByAxle, &Car.AntiRollBarRateNmPerMByAxle,
			&Car.StaticCamberDegByAxle, &Car.CamberGainDegPerMByAxle,
			&Car.DamperReboundCriticalFractionByAxle, &Car.DamperCompressionCriticalFractionByAxle,
			&Car.DamperKneeSpeedMPerSecondByAxle, &Car.DamperKneeSlopeByAxle
		};
		const TCHAR* AxleFieldNames[] = {
			TEXT("axle_grip"), TEXT("axle_slip_stiffness"), TEXT("coil_lb_in"), TEXT("lever_ratio"), TEXT("wheel_rate_n_m"),
			TEXT("bar_diameter_m"), TEXT("bar_torsion_length_m"), TEXT("bar_arm_m"), TEXT("bar_lever_ratio"),
			TEXT("bar_rate_n_m"), TEXT("static_camber_deg"), TEXT("camber_per_m"),
			TEXT("damper_ratio_rebound"), TEXT("damper_ratio_compression"),
			TEXT("damper_knee_mps"), TEXT("damper_knee_slope")
		};
		for (int32 Index = 0; Index < UE_ARRAY_COUNT(AxlePairs); ++Index)
		{
			if (!CheckAxlePair(*AxlePairs[Index], AxleFieldNames[Index], Path, OutError))
			{
				return false;
			}
		}
		if (Car.DamperModeByAxle.Num() != 2 || Car.DamperDynoByAxle.Num() != 2)
		{
			return Fail(OutError, Path, TEXT("damper data"), TEXT("must contain front and rear axle entries"));
		}
		for (int32 Axle = 0; Axle < 2; ++Axle)
		{
			if (Car.DamperModeByAxle[Axle] != TEXT("ratio") && Car.DamperModeByAxle[Axle] != TEXT("dyno"))
			{
				return Fail(OutError, Path, FString::Printf(TEXT("field 'damper[%d]'"), Axle), TEXT("must be ratio or dyno"));
			}
			double PreviousSpeed = -1.0;
			for (int32 PointIndex = 0; PointIndex < Car.DamperDynoByAxle[Axle].Num(); ++PointIndex)
			{
				const FOsdsDamperDynoPoint& Point = Car.DamperDynoByAxle[Axle][PointIndex];
				if (Point.ShaftSpeedInPerSecond < 0.0 || Point.CompressionForceLbf < 0.0 || Point.ReboundForceLbf < 0.0 ||
					Point.ShaftSpeedInPerSecond <= PreviousSpeed)
				{
					return Fail(OutError, Path, FString::Printf(TEXT("field 'damper_dyno[%d][%d]'"), Axle, PointIndex), TEXT("speed must increase and all source values must be non-negative"));
				}
				PreviousSpeed = Point.ShaftSpeedInPerSecond;
			}
			if (Car.DamperModeByAxle[Axle] == TEXT("dyno") && Car.DamperDynoByAxle[Axle].Num() < 2)
			{
				return Fail(OutError, Path, FString::Printf(TEXT("field 'damper_dyno[%d]'"), Axle), TEXT("dyno mode needs at least two points"));
			}
		}
		if (Car.MinimumSuspensionTravelM < 0.0 || Car.MaximumSuspensionTravelM <= Car.MinimumSuspensionTravelM ||
			Car.StaticSuspensionLengthM < Car.MinimumSuspensionTravelM || Car.StaticSuspensionLengthM > Car.MaximumSuspensionTravelM ||
			Car.MaximumTireContactLoadN <= 0.0 || Car.UnsprungMassKgPerCorner < 0.0)
		{
			return Fail(OutError, Path, TEXT("suspension data"), TEXT("travel, contact-load, or unsprung-mass values are inconsistent"));
		}
		if (!Car.SourceAnnotations.IsValid() || Car.SourcesEstimates.IsEmpty())
		{
			return Fail(OutError, Path, TEXT("field 'sources.estimates'"), TEXT("source and estimates annotations are required"));
		}
		if (Car.Id != TEXT("nb1999") && Car.ModelScene.IsEmpty())
		{
			return Fail(OutError, Path, TEXT("field 'model_scene'"), TEXT("a model identifier is required for non-built-in car bodies"));
		}
		return true;
	}
}

namespace OsdsCarData
{
	/** Physical fields a calibration overlay may set even when the car file leaves them at their default. */
	static bool IsKnownOverlayField(const FString& Key)
	{
		static const TCHAR* const Fields[] = {
			TEXT("mass_kg"), TEXT("front_weight"), TEXT("cg_height_m"), TEXT("inertia"), TEXT("angular_damp"),
			TEXT("static_mu"), TEXT("lateral_grip_scale"), TEXT("load_sensitivity"), TEXT("reference_corner_load_n"), TEXT("axle_grip"), TEXT("axle_slip_stiffness"),
			TEXT("mu_min"), TEXT("mu_max"), TEXT("slip_stiffness"), TEXT("slip_falloff"), TEXT("slip_falloff_from"), TEXT("slip_falloff_to"),
			TEXT("camber_thrust"), TEXT("longitudinal_stiffness"), TEXT("relaxation_m"), TEXT("slip_ratio_peak"), TEXT("slip_ratio_falloff"),
			TEXT("relaxation_load_exponent"), TEXT("wheel_inertia"), TEXT("rolling_resistance"), TEXT("road_load_crr"), TEXT("road_load_n_per_mps"), TEXT("brake_front_nm"), TEXT("brake_rear_nm"),
			TEXT("parking_brake_nm"), TEXT("drag_area_m2"), TEXT("engine_inertia"), TEXT("engine_friction_nm"), TEXT("engine_friction_per_rpm"),
			TEXT("driveline_efficiency"), TEXT("shift_seconds"), TEXT("clutch_stiffness"), TEXT("clutch_capacity_nm"), TEXT("clutch_back_nm"),
			TEXT("launch_rpm"), TEXT("launch_rpm_per_throttle"), TEXT("converter_stall_ratio"), TEXT("converter_coupling_ratio"), TEXT("launch_control_rpm"), TEXT("manual_clutch_stiffness"), TEXT("front_diff_bias"), TEXT("rear_diff_bias"),
			TEXT("center_bias"), TEXT("tc_target_slip"), TEXT("tc_gain"), TEXT("wheel_rate_n_m"), TEXT("bar_rate_n_m"), TEXT("bump_gap_m"),
			TEXT("bump_stiffness"), TEXT("static_camber_deg"), TEXT("camber_per_m"), TEXT("caster_deg"), TEXT("toe_per_wheel_deg"),
			TEXT("unsprung_corner_kg"), TEXT("damper_ratio_rebound"), TEXT("damper_ratio_compression"), TEXT("damper_knee_mps"),
			TEXT("damper_knee_slope"), TEXT("anti_dive"), TEXT("anti_squat"), TEXT("bump_steer_deg_per_m"), TEXT("tmeasy_peak_mu_x"), TEXT("tmeasy_slide_mu_x"), TEXT("tmeasy_peak_mu_y"),
			TEXT("tmeasy_slide_mu_y"), TEXT("tmeasy_stiffness_x"), TEXT("tmeasy_stiffness_y"),
			TEXT("tmeasy_peak_slip_y"), TEXT("tmeasy_peak_slip_y2_ratio") };
		for (const TCHAR* Field : Fields)
		{
			if (Key == Field)
			{
				return true;
			}
		}
		return false;
	}
}

bool FOsdsCarDefinitionLoader::LoadById(const FString& CarId,
	FOsdsCarDefinition& OutCar, FString& OutError)
{
	OutError.Reset();
	bool bContainsInvalidCharacter = false;
	for (const TCHAR Character : CarId)
	{
		if (!(FChar::IsAlnum(Character) || Character == TEXT('_') || Character == TEXT('-')))
		{
			bContainsInvalidCharacter = true;
			break;
		}
	}
	if (CarId.IsEmpty() || bContainsInvalidCharacter)
	{
		return OsdsCarData::Fail(OutError, TEXT("data/cars"), TEXT("car id"), TEXT("may contain only letters, digits, underscores, and hyphens"));
	}
	const FString CarPath = FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("cars"), CarId + TEXT(".json"));
	if (!FPaths::FileExists(CarPath) && OsdsPlayerCars::Exists(CarId))
	{
		// A player car: it loads only after the safe-load check, and no calibration overlay applies to it.
		const FOsdsPlayerCarCheck Check = OsdsPlayerCars::Check(CarId, false);
		if (!Check.Passed())
		{
			return OsdsCarData::Fail(OutError, OsdsPlayerCars::CarFilePath(CarId), TEXT("player car"), FString::Join(Check.Problems, TEXT("; ")));
		}
		if (!LoadFromFile(OsdsPlayerCars::CarFilePath(CarId), OutCar, OutError))
		{
			return false;
		}
		OutCar.bPlayerCar = true;
		return true;
	}
	if (!LoadFromFile(CarPath, OutCar, OutError))
	{
		return false;
	}
	if (OutCar.Id != CarId)
	{
		return OsdsCarData::Fail(OutError, CarPath, TEXT("field 'id'"),
			FString::Printf(TEXT("does not match requested id '%s'"), *CarId));
	}

	// Unreal calibration overlay: Content/Vehicle/Calibration/<id>.json replaces
	// named fields of the canonical car file (estimated fields only, each with
	// its reason in "_note"). OSDS_CALIBRATION_DIR points experiments at
	// another folder instead (development builds only: a shipped car's physics
	// does not change with the environment).
	FString OverlayDirectory;
#if !UE_BUILD_SHIPPING
	OverlayDirectory = FPlatformMisc::GetEnvironmentVariable(TEXT("OSDS_CALIBRATION_DIR"));
#endif
	if (OverlayDirectory.IsEmpty())
	{
		OverlayDirectory = FPaths::Combine(FPaths::ProjectContentDir(), TEXT("Vehicle"), TEXT("Calibration"));
	}
	const FString OverlayPath = FPaths::Combine(OverlayDirectory, CarId + TEXT(".json"));
	if (!FPaths::FileExists(OverlayPath))
	{
		return true;
	}
	FString OverlayText;
	TSharedPtr<FJsonObject> Overlay;
	if (!FFileHelper::LoadFileToString(OverlayText, *OverlayPath) ||
		!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(OverlayText), Overlay) || !Overlay.IsValid())
	{
		return OsdsCarData::Fail(OutError, OverlayPath, TEXT("JSON"), TEXT("calibration overlay could not be read"));
	}
	TSharedRef<FJsonObject> Merged = MakeShared<FJsonObject>(*OutCar.OriginalDocument);
	TArray<FString> Changes;
	for (const auto& Field : Overlay->Values)
	{
		const FString Key(*Field.Key);
		if (Key.StartsWith(TEXT("_")))
		{
			continue;
		}
		if (!Merged->HasField(Key) && !OsdsCarData::IsKnownOverlayField(Key))
		{
			return OsdsCarData::Fail(OutError, OverlayPath, FString::Printf(TEXT("field '%s'"), *Key), TEXT("is not a car field"));
		}
		FString Before = TEXT("default");
		if (const TSharedPtr<FJsonValue> Existing = Merged->TryGetField(Key))
		{
			Before = Existing->Type == EJson::Number ? FString::SanitizeFloat(Existing->AsNumber()) : TEXT("(value)");
		}
		const FString After = Field.Value->Type == EJson::Number ? FString::SanitizeFloat(Field.Value->AsNumber()) : TEXT("(value)");
		Changes.Add(FString::Printf(TEXT("%s %s -> %s"), *Key, *Before, *After));
		Merged->SetField(Key, Field.Value);
	}
	FString MergedText;
	FJsonSerializer::Serialize(Merged, TJsonWriterFactory<>::Create(&MergedText));
	const FString BaseText = OutCar.OriginalJson;
	if (!ParseJson(MergedText, CarPath + TEXT(" + ") + OverlayPath, OutCar, OutError))
	{
		return false;
	}
	OutCar.OriginalJson = BaseText;
	OutCar.CalibrationOverlayPath = OverlayPath;
	OutCar.CalibrationOverlayChanges = FString::Join(Changes, TEXT("; "));
	Overlay->TryGetStringField(TEXT("_note"), OutCar.CalibrationOverlayNote);
	return true;
}

bool FOsdsCarDefinitionLoader::LoadFromFile(const FString& FilePath,
	FOsdsCarDefinition& OutCar, FString& OutError)
{
	FString JsonText;
	if (!FFileHelper::LoadFileToString(JsonText, *FilePath))
	{
		return OsdsCarData::Fail(OutError, FilePath, TEXT("file"), TEXT("could not be read"));
	}
	return ParseJson(JsonText, FilePath, OutCar, OutError);
}

bool FOsdsCarDefinitionLoader::ParseJson(const FString& JsonText, const FString& SourcePath,
	FOsdsCarDefinition& OutCar, FString& OutError)
{
	OutError.Reset();
	const FString Path = SourcePath.IsEmpty() ? TEXT("<memory>") : SourcePath;
	TSharedPtr<FJsonObject> Root;
	const TSharedRef<TJsonReader<>> Reader = TJsonReaderFactory<>::Create(JsonText);
	if (!FJsonSerializer::Deserialize(Reader, Root) || !Root.IsValid())
	{
		return OsdsCarData::Fail(OutError, Path, TEXT("JSON"), Reader->GetErrorMessage());
	}
	if (!OsdsCarData::RequireFields(*Root, Path, OutError))
	{
		return false;
	}

	FOsdsCarDefinition Candidate;
#define OSDS_READ_NUMBER(JsonKey, Member) \
	if (!OsdsCarData::ReadNumberIfPresent(*Root, TEXT(JsonKey), Candidate.Member, Path, OutError)) return false
#define OSDS_READ_INTEGER(JsonKey, Member) \
	if (!OsdsCarData::ReadIntegerIfPresent(*Root, TEXT(JsonKey), Candidate.Member, Path, OutError)) return false
#define OSDS_READ_STRING(JsonKey, Member) \
	if (!OsdsCarData::ReadStringIfPresent(*Root, TEXT(JsonKey), Candidate.Member, Path, OutError)) return false
#define OSDS_READ_BOOL(JsonKey, Member) \
	if (!OsdsCarData::ReadBoolIfPresent(*Root, TEXT(JsonKey), Candidate.Member, Path, OutError)) return false
#define OSDS_READ_ARRAY(JsonKey, Member) \
	if (!OsdsCarData::ReadNumberArrayIfPresent(*Root, TEXT(JsonKey), Candidate.Member, Path, OutError)) return false

	OSDS_READ_STRING("id", Id);
	OSDS_READ_STRING("name", Name);
	OSDS_READ_STRING("make", Make);
	OSDS_READ_STRING("body", Body);
	OSDS_READ_STRING("model_scene", ModelScene);
	OSDS_READ_BOOL("drivable", bDrivable);
	OSDS_READ_INTEGER("picker_order", PickerOrder);
	OSDS_READ_INTEGER("seats", SeatCount);
	if (!OsdsCarData::ReadVector3IfPresent(*Root, TEXT("driver_eye"), Candidate.DriverEyeM, Path, OutError) ||
		!OsdsCarData::ReadVector3IfPresent(*Root, TEXT("inertia"), Candidate.InertiaKgM2, Path, OutError) ||
		!OsdsCarData::ReadVector3IfPresent(*Root, TEXT("collision_box"), Candidate.CollisionBoxSizeM, Path, OutError))
	{
		return false;
	}

	OSDS_READ_NUMBER("mass_kg", MassKg);
	OSDS_READ_NUMBER("front_weight", FrontWeightFraction);
	OSDS_READ_NUMBER("cg_height_m", CenterOfGravityHeightM);
	OSDS_READ_NUMBER("collision_box_y", CollisionShapeCenterYM);
	OSDS_READ_NUMBER("angular_damp", AngularDampingPerSecond);
	OSDS_READ_NUMBER("wheelbase_m", WheelbaseM);
	OSDS_READ_NUMBER("track_front_m", FrontTrackM);
	OSDS_READ_NUMBER("track_rear_m", RearTrackM);
	OSDS_READ_NUMBER("mount_height_m", SuspensionMountHeightM);
	OSDS_READ_NUMBER("hub_drop_m", VisualHubDropM);
	OSDS_READ_NUMBER("tire_width_m", TireSectionWidthM);
	OSDS_READ_NUMBER("tyre_tread_mm", TyreTreadMm);
	OSDS_READ_ARRAY("tire_width_by_axle_m", TireWidthMByAxle);
	OSDS_READ_NUMBER("tire_aspect_ratio", TireAspectRatio);
	OSDS_READ_NUMBER("rim_in", RimDiameterIn);
	OSDS_READ_NUMBER("static_mu", PeakLongitudinalFrictionCoefficient);
	OSDS_READ_NUMBER("lateral_grip_scale", LateralGripScale);
	OSDS_READ_NUMBER("load_sensitivity", TireLoadSensitivityFraction);
	OSDS_READ_NUMBER("reference_corner_load_n", ReferenceCornerLoadN);
	OSDS_READ_ARRAY("axle_grip", AxleGripMultiplier);
	OSDS_READ_ARRAY("axle_slip_stiffness", AxleSlipStiffness);
	OSDS_READ_NUMBER("mu_min", MinimumFrictionCoefficient);
	OSDS_READ_NUMBER("mu_max", MaximumFrictionCoefficient);
	OSDS_READ_NUMBER("slip_stiffness", SlipAngleStiffnessPerRad);
	OSDS_READ_NUMBER("slip_falloff", SlipAngleFalloffFraction);
	OSDS_READ_NUMBER("slip_falloff_from", SlipAngleFalloffStartRad);
	OSDS_READ_NUMBER("slip_falloff_to", SlipAngleFalloffEndRad);
	OSDS_READ_NUMBER("camber_thrust", CamberThrustCoefficientPerRad);
	OSDS_READ_NUMBER("longitudinal_stiffness", LongitudinalSlipStiffness);
	OSDS_READ_NUMBER("relaxation_m", TireRelaxationLengthM);
	OSDS_READ_NUMBER("slip_ratio_peak", PeakSlipRatio);
	OSDS_READ_NUMBER("slip_ratio_falloff", SlipRatioFalloffFraction);
	OSDS_READ_NUMBER("relaxation_load_exponent", RelaxationLoadExponent);
	OSDS_READ_STRING("tyre_model", TyreModel);
	OSDS_READ_NUMBER("tmeasy_peak_mu_x", TmeasyPeakMuX);
	OSDS_READ_NUMBER("tmeasy_slide_mu_x", TmeasySlideMuX);
	OSDS_READ_NUMBER("tmeasy_peak_mu_y", TmeasyPeakMuY);
	OSDS_READ_NUMBER("tmeasy_slide_mu_y", TmeasySlideMuY);
	OSDS_READ_NUMBER("tmeasy_stiffness_x", TmeasyStiffnessX);
	OSDS_READ_NUMBER("tmeasy_stiffness_y", TmeasyStiffnessY);
	OSDS_READ_NUMBER("tmeasy_peak_slip_x", TmeasyPeakSlipX);
	OSDS_READ_NUMBER("tmeasy_peak_slip_y", TmeasyPeakSlipY);
	OSDS_READ_NUMBER("tmeasy_peak_slip_y2_ratio", TmeasyPeakSlipY2Ratio);
	OSDS_READ_NUMBER("tmeasy_slide_slip_x", TmeasySlideSlipX);
	OSDS_READ_NUMBER("steering_stiffness_nm_per_deg", SteeringStiffnessNmPerDeg);
	OSDS_READ_NUMBER("tmeasy_slide_slip_y", TmeasySlideSlipY);
	OSDS_READ_BOOL("abs_enabled", bAbsEnabled);
	OSDS_READ_NUMBER("wheel_inertia", WheelRotationalInertiaKgM2);
	OSDS_READ_NUMBER("rolling_resistance", RollingResistanceCoefficient);
	OSDS_READ_NUMBER("road_load_crr", RoadLoadRollingCoefficient);
	OSDS_READ_NUMBER("road_load_n_per_mps", RoadLoadNPerMps);
	OSDS_READ_NUMBER("parking_rack_deg", ParkingRackAngleDeg);
	OSDS_READ_NUMBER("steering_turns_lock_to_lock", SteeringLockTurns);
	OSDS_READ_NUMBER("road_reference_deg", RoadReferenceSteerAngleDeg);
	OSDS_READ_NUMBER("ackermann_blend", AckermannBlendFraction);
	OSDS_READ_NUMBER("assist_lateral_g", SteeringAssistLateralG);
	OSDS_READ_NUMBER("limit_slip_surplus_deg", SteeringSlipLimitSurplusDeg);
	OSDS_READ_NUMBER("brake_front_nm", FrontBrakeTorqueNm);
	OSDS_READ_NUMBER("brake_rear_nm", RearBrakeTorqueNm);
	OSDS_READ_NUMBER("race_brake_front_share", RaceBrakeFrontShare);
	OSDS_READ_NUMBER("brake_rear_knee", RearBrakeKneeFraction);
	OSDS_READ_NUMBER("brake_rear_slope", RearBrakeSlopeAboveKnee);
	OSDS_READ_NUMBER("parking_brake_nm", ParkingBrakeTorqueNm);
	OSDS_READ_STRING("parking_brake_type", ParkingBrakeType);
	OSDS_READ_NUMBER("exhaust_pops", ExhaustPopAmount);
	OSDS_READ_ARRAY("tyre_pressure_psi", TyrePressurePsiByAxle);
	Candidate.TyrePressureRefPsiByAxle = Candidate.TyrePressurePsiByAxle;
	OSDS_READ_NUMBER("tyre_best_temp_c", TyreBestTempC);
	OSDS_READ_NUMBER("tyre_window_half_c", TyreWindowHalfC);
	OSDS_READ_NUMBER("tyre_cold_window_c", TyreColdWindowC);
	OSDS_READ_NUMBER("tyre_hot_window_c", TyreHotWindowC);
	OSDS_READ_NUMBER("tyre_blanket_c", TyreBlanketC);
	OSDS_READ_NUMBER("tyre_tread_energy_mj", TyreTreadEnergyMJ);
	OSDS_READ_NUMBER("tyre_worn_grip_loss", TyreWornGripLoss);
	OSDS_READ_NUMBER("fuel_start_kg", FuelStartKg);
	OSDS_READ_NUMBER("fuel_in_mass_kg", FuelInMassKg);
	OSDS_READ_NUMBER("fuel_tank_x_m", FuelTankXM);
	OSDS_READ_NUMBER("isfc_g_kwh", IsfcGPerKWh);
	OSDS_READ_NUMBER("fuel_flow_limit_kg_h", FuelFlowLimitKgPerH);
	OSDS_READ_NUMBER("brake_cold_full_c", BrakeColdFullC);
	OSDS_READ_NUMBER("brake_cold_scale", BrakeColdScale);
	OSDS_READ_ARRAY("aero_ride_height_m", AeroRideHeightM);
	OSDS_READ_ARRAY("aero_ride_height_exponent", AeroRideHeightExponent);
	OSDS_READ_NUMBER("aero_stall_height_m", AeroStallHeightM);
	OSDS_READ_NUMBER("aero_stall_loss", AeroStallLoss);
	OSDS_READ_ARRAY("camber_offset_deg_per_wheel", CamberOffsetDegPerWheel);
	OSDS_READ_ARRAY("spring_perch_offset_m_per_wheel", SpringPerchOffsetMPerWheel);
	OSDS_READ_ARRAY("tyre_radius_offset_m_per_wheel", TyreRadiusOffsetMPerWheel);
	{
		const TSharedPtr<FJsonObject>* Oval = nullptr;
		if (Root->TryGetObjectField(TEXT("oval_setup"), Oval) && Oval && Oval->IsValid())
		{
			if (!OsdsCarData::ReadNumberArrayIfPresent(**Oval, TEXT("camber_offset_deg_per_wheel"), Candidate.OvalCamberOffsetDegPerWheel, Path, OutError)) return false;
			if (!OsdsCarData::ReadNumberArrayIfPresent(**Oval, TEXT("spring_perch_offset_m_per_wheel"), Candidate.OvalSpringPerchOffsetMPerWheel, Path, OutError)) return false;
			if (!OsdsCarData::ReadNumberArrayIfPresent(**Oval, TEXT("tyre_radius_offset_m_per_wheel"), Candidate.OvalTyreRadiusOffsetMPerWheel, Path, OutError)) return false;
		}
	}
	OSDS_READ_NUMBER("tyre_vertical_stiffness_n_m", TireVerticalStiffnessNPerM);
	OSDS_READ_NUMBER("front_brake_disc_kg", FrontBrakeDiscKg);
	OSDS_READ_NUMBER("rear_brake_disc_kg", RearBrakeDiscKg);
	OSDS_READ_NUMBER("brake_disc_heat_j_per_kg_k", BrakeDiscHeatJPerKgK);
	OSDS_READ_NUMBER("front_brake_disc_area_m2", FrontBrakeDiscAreaM2);
	OSDS_READ_NUMBER("rear_brake_disc_area_m2", RearBrakeDiscAreaM2);
	OSDS_READ_NUMBER("brake_fade_start_c", BrakeFadeStartC);
	OSDS_READ_NUMBER("brake_fade_end_c", BrakeFadeEndC);
	OSDS_READ_NUMBER("brake_fade_floor", BrakeFadeFloor);
	OSDS_READ_NUMBER("drag_area_m2", DragAreaM2);
	OSDS_READ_ARRAY("downforce_area_m2", DownforceAreaM2ByAxle);

	OSDS_READ_STRING("engine", EngineKind);
	if (!OsdsCarData::ReadTorqueCurveIfPresent(*Root, Candidate.EngineTorqueCurve, Path, OutError)) return false;
	OSDS_READ_NUMBER("torque_past_curve_nm", TorquePastCurveNm);
	OSDS_READ_NUMBER("idle_rpm", IdleSpeedRpm);
	OSDS_READ_NUMBER("idle_omega", RestartEngineSpeedRadPerSecond);
	OSDS_READ_NUMBER("governor_rpm", GovernorSpeedRpm);
	OSDS_READ_NUMBER("fuel_cut_rpm", FuelCutSpeedRpm);
	OSDS_READ_NUMBER("max_gear_rpm", MaximumGearSpeedRpm);
	OSDS_READ_NUMBER("engine_inertia", EngineRotationalInertiaKgM2);
	OSDS_READ_NUMBER("engine_friction_nm", EngineFrictionTorqueNm);
	OSDS_READ_NUMBER("engine_friction_per_rpm", EngineFrictionTorqueNmPerRpm);
	OSDS_READ_NUMBER("engine_pumping_nm", EnginePumpingTorqueNm);
	OSDS_READ_NUMBER("engine_pumping_per_rpm", EnginePumpingTorqueNmPerRpm);
	OSDS_READ_NUMBER("throttle_progression", ThrottleProgression);
	OSDS_READ_NUMBER("min_omega_auto", MinimumAutomaticEngineSpeedRadPerSecond);
	OSDS_READ_NUMBER("max_omega", MaximumEngineSpeedRadPerSecond);
	OSDS_READ_NUMBER("stall_omega", StallEngineSpeedRadPerSecond);
	OSDS_READ_NUMBER("motor_peak_torque_nm", ElectricMotorPeakTorqueNm);
	OSDS_READ_NUMBER("motor_peak_power_w", ElectricMotorPeakPowerW);
	OSDS_READ_NUMBER("motor_max_rpm", ElectricMotorMaximumSpeedRpm);
	OSDS_READ_NUMBER("regen_torque_nm", ElectricRegenerativeTorqueNm);
	OSDS_READ_ARRAY("gears", ForwardGearRatios);
	OSDS_READ_NUMBER("reverse_ratio", ReverseGearRatio);
	OSDS_READ_NUMBER("final_drive", FinalDriveRatio);
	OSDS_READ_NUMBER("driveline_efficiency", DrivelineEfficiencyFraction);
	OSDS_READ_NUMBER("shift_seconds", GearShiftDurationS);
	OSDS_READ_BOOL("shift_under_power", bShiftUnderPower);
	OSDS_READ_NUMBER("upshift_rpm", AutomaticUpshiftSpeedRpm);
	OSDS_READ_NUMBER("upshift_min_omega", AutomaticUpshiftMinimumEngineSpeedRadPerSecond);
	OSDS_READ_NUMBER("downshift_rpm", AutomaticDownshiftSpeedRpm);
	OSDS_READ_NUMBER("upshift_rpm_light", AutomaticLightUpshiftSpeedRpm);
	OSDS_READ_NUMBER("downshift_rpm_light", AutomaticLightDownshiftSpeedRpm);
	OSDS_READ_NUMBER("kickdown_rpm", AutomaticKickdownSpeedRpm);
	OSDS_READ_NUMBER("clutch_stiffness", ClutchCouplingNmPerRadPerSecond);
	OSDS_READ_NUMBER("clutch_capacity_nm", ClutchCapacityNm);
	OSDS_READ_NUMBER("clutch_back_nm", ClutchBackTorqueNm);
	OSDS_READ_NUMBER("launch_rpm", LaunchSpeedRpm);
	OSDS_READ_NUMBER("launch_rpm_per_throttle", LaunchSpeedRpmPerThrottleFraction);
	OSDS_READ_NUMBER("converter_stall_ratio", TorqueConverterStallRatio);
	OSDS_READ_NUMBER("converter_coupling_ratio", TorqueConverterCouplingSpeedRatio);
	OSDS_READ_NUMBER("launch_control_rpm", LaunchControlRpm);
	OSDS_READ_NUMBER("manual_clutch_stiffness", ManualClutchCouplingNmPerRadPerSecond);
	OSDS_READ_STRING("transmission", TransmissionKind);
	{
		FString Aspiration;
		if (Root->TryGetStringField(TEXT("aspiration"), Aspiration)) Candidate.bTurbocharged = Aspiration == TEXT("turbo");
	}
	{
		// "turbo": {"boost_psi", "onset_rpm", "full_boost_rpm", "lag_s", "off_boost_fraction"}.
		const TSharedPtr<FJsonObject>* Turbo = nullptr;
		if (Root->TryGetObjectField(TEXT("turbo"), Turbo) && Turbo && Turbo->IsValid())
		{
			const FJsonObject& T = **Turbo;
			T.TryGetNumberField(TEXT("boost_psi"), Candidate.TurboBoostPsi);
			T.TryGetNumberField(TEXT("onset_rpm"), Candidate.TurboOnsetRpm);
			T.TryGetNumberField(TEXT("full_boost_rpm"), Candidate.TurboFullBoostRpm);
			T.TryGetNumberField(TEXT("lag_s"), Candidate.TurboLagS);
			T.TryGetNumberField(TEXT("off_boost_fraction"), Candidate.TurboOffBoostFraction);
			if (Candidate.TurboBoostPsi < 0.0 || Candidate.TurboBoostPsi > 45.0 || Candidate.TurboFullBoostRpm <= Candidate.TurboOnsetRpm
				|| Candidate.TurboLagS < 0.05 || Candidate.TurboLagS > 5.0 || Candidate.TurboOffBoostFraction < 0.2 || Candidate.TurboOffBoostFraction > 1.0)
			{
				OutError = FString::Printf(TEXT("%s: 'turbo' needs boost_psi 0-45, onset_rpm < full_boost_rpm, lag_s 0.05-5, off_boost_fraction 0.2-1"), *Path);
				return false;
			}
			if (Candidate.TurboBoostPsi > 0.0) Candidate.bTurbocharged = true;
		}
	}
	OSDS_READ_STRING("layout", DrivetrainLayout);
	OSDS_READ_NUMBER("awd_front_share", AwdFrontTorqueShareFraction);
	OSDS_READ_NUMBER("front_diff_bias", FrontDifferentialBiasRatio);
	OSDS_READ_NUMBER("rear_diff_bias", RearDifferentialBiasRatio);
	OSDS_READ_NUMBER("rear_diff_coast_bias", RearDifferentialCoastBiasRatio);
	OSDS_READ_NUMBER("rear_diff_active_lock_nm", RearDifferentialActiveLockNm);
	OSDS_READ_NUMBER("center_bias", CenterDifferentialBiasRatio);
	OSDS_READ_BOOL("traction_control", bTractionControlEnabled);
	OSDS_READ_BOOL("launch_foot", bLaunchFoot);
	OSDS_READ_BOOL("brake_diff_lock", bBrakeDifferentialLock);
	OSDS_READ_NUMBER("tc_target_slip", TractionControlTargetSlipRatio);
	OSDS_READ_NUMBER("tc_gain", TractionControlIntegralGainPerSecond);
	OSDS_READ_BOOL("stability_control", bStabilityControlEnabled);
	OSDS_READ_NUMBER("esc_understeer_deg_per_g", StabilityControlUndersteerDegPerG);

	OSDS_READ_ARRAY("coil_lb_in", CoilSpringRateLbfPerInByAxle);
	OSDS_READ_ARRAY("lever_ratio", SpringLeverRatioByAxle);
	OSDS_READ_ARRAY("wheel_rate_n_m", WheelSpringRateNPerMByAxle);
	OSDS_READ_ARRAY("bar_diameter_m", AntiRollBarDiameterMByAxle);
	OSDS_READ_ARRAY("bar_torsion_length_m", AntiRollBarTorsionLengthMByAxle);
	OSDS_READ_ARRAY("bar_arm_m", AntiRollBarArmLengthMByAxle);
	OSDS_READ_ARRAY("bar_lever_ratio", AntiRollBarLeverRatioByAxle);
	OSDS_READ_ARRAY("bar_rate_n_m", AntiRollBarRateNmPerMByAxle);
	OSDS_READ_NUMBER("static_length_m", StaticSuspensionLengthM);
	OSDS_READ_NUMBER("min_travel_m", MinimumSuspensionTravelM);
	OSDS_READ_NUMBER("max_travel_m", MaximumSuspensionTravelM);
	OSDS_READ_NUMBER("bump_gap_m", BumpStopGapM);
	OSDS_READ_NUMBER("bump_stiffness", BumpStopStiffnessNPerM2);
	OSDS_READ_NUMBER("max_contact_load_n", MaximumTireContactLoadN);
	OSDS_READ_ARRAY("static_camber_deg", StaticCamberDegByAxle);
	OSDS_READ_ARRAY("camber_per_m", CamberGainDegPerMByAxle);
	OSDS_READ_ARRAY("roll_centre_m", RollCentreHeightMByAxle);
	OSDS_READ_ARRAY("anti_dive", AntiDiveFractionByAxle);
	OSDS_READ_ARRAY("anti_squat", AntiSquatFractionByAxle);
	OSDS_READ_ARRAY("race_roll_centre_m", RaceRollCentreHeightMByAxle);
	OSDS_READ_ARRAY("race_anti_dive", RaceAntiDiveFractionByAxle);
	OSDS_READ_ARRAY("race_anti_squat", RaceAntiSquatFractionByAxle);
	OSDS_READ_BOOL("solid_rear_axle", bSolidRearAxle);
	OSDS_READ_NUMBER("drag_height_m", DragHeightM);
	OSDS_READ_NUMBER("side_area_m2", SideAreaM2);
	OSDS_READ_NUMBER("side_centre_x_m", SideCentreXM);
	OSDS_READ_ARRAY("bump_steer_deg_per_m", BumpSteerDegPerMByAxle);
	OSDS_READ_NUMBER("caster_deg", CasterAngleDeg);
	OSDS_READ_NUMBER("toe_per_wheel_deg", ToeAngleDegPerWheel);
	OSDS_READ_NUMBER("unsprung_corner_kg", UnsprungMassKgPerCorner);
	if (!OsdsCarData::ReadStringArrayIfPresent(*Root, TEXT("damper"), Candidate.DamperModeByAxle, Path, OutError) ||
		!OsdsCarData::ReadDamperDynoIfPresent(*Root, Candidate.DamperDynoByAxle, Path, OutError))
	{
		return false;
	}
	OSDS_READ_ARRAY("damper_ratio_rebound", DamperReboundCriticalFractionByAxle);
	OSDS_READ_ARRAY("damper_ratio_compression", DamperCompressionCriticalFractionByAxle);
	OSDS_READ_ARRAY("damper_knee_mps", DamperKneeSpeedMPerSecondByAxle);
	OSDS_READ_ARRAY("damper_knee_slope", DamperKneeSlopeByAxle);
	OSDS_READ_NUMBER("target_0_60_s", TargetZeroToSixtySeconds);
	OSDS_READ_BOOL("targets_measured", bTargetsMeasured);
	OSDS_READ_BOOL("target_0_60_rollout", bTargetZeroToSixtyWithRollout);
	OSDS_READ_BOOL("target_0_60_throttle_feed", bTargetZeroToSixtyThrottleFeed);
	OSDS_READ_NUMBER("target_70_0_ft", TargetSeventyToZeroFeet);
	OSDS_READ_NUMBER("target_skidpad_g", TargetSkidpadG);
	OSDS_READ_STRING("calibration_open", CalibrationOpen);

#undef OSDS_READ_NUMBER
#undef OSDS_READ_INTEGER
#undef OSDS_READ_STRING
#undef OSDS_READ_BOOL
#undef OSDS_READ_ARRAY

	if (const TSharedPtr<FJsonValue>* Sources = Root->Values.Find(TEXT("sources")))
	{
		if (!Sources->IsValid() || (*Sources)->Type != EJson::Object)
		{
			return OsdsCarData::Fail(OutError, Path, TEXT("field 'sources'"), TEXT("must be a JSON object"));
		}
		Candidate.SourceAnnotations = (*Sources)->AsObject();
		if (const TSharedPtr<FJsonValue>* Estimates = Candidate.SourceAnnotations->Values.Find(TEXT("estimates")))
		{
			if (!Estimates->IsValid() || (*Estimates)->Type != EJson::String)
			{
				return OsdsCarData::Fail(OutError, Path, TEXT("field 'sources.estimates'"), TEXT("must be a JSON string"));
			}
			Candidate.SourcesEstimates = (*Estimates)->AsString();
		}
	}
	if (const TSharedPtr<FJsonValue>* ModelRig = Root->Values.Find(TEXT("model_rig")))
	{
		if (!ModelRig->IsValid() || (*ModelRig)->Type != EJson::Object)
		{
			return OsdsCarData::Fail(OutError, Path, TEXT("field 'model_rig'"), TEXT("must be a JSON object"));
		}
		Candidate.ModelRigOptions = (*ModelRig)->AsObject();
		if (!OsdsCarData::ReadBoolIfPresent(*Candidate.ModelRigOptions, TEXT("fit"), Candidate.bModelRigFit, Path, OutError) ||
			!OsdsCarData::ReadBoolIfPresent(*Candidate.ModelRigOptions, TEXT("flip"), Candidate.bModelRigFlip, Path, OutError))
		{
			return false;
		}
	}
	Candidate.OriginalJson = JsonText;
	Candidate.OriginalDocument = Root;

	if (!OsdsCarData::Validate(Candidate, Path, OutError))
	{
		return false;
	}
	OsdsDynamics::UseRaceBrakes(Candidate);
	OutCar = MoveTemp(Candidate);
	return true;
}

TArray<FString> FOsdsCarDefinitionLoader::FindAvailableIds()
{
	const FString CarsDirectory = FPaths::Combine(FPaths::ProjectDir(), TEXT("data"), TEXT("cars"));
	TArray<FString> FileNames;
	IFileManager::Get().FindFiles(FileNames, *(CarsDirectory / TEXT("*.json")), true, false);
	for (FString& FileName : FileNames)
	{
		FileName = FPaths::GetBaseFilename(FileName);
	}
	FileNames.Sort();
	return FileNames;
}

TArray<FString> FOsdsCarDefinitionLoader::FindPlayerCarIds()
{
	TArray<FString> Ids;
	for (const FString& Id : OsdsPlayerCars::FindIds())
	{
		if (OsdsPlayerCars::Exists(Id))
		{
			Ids.Add(Id);
		}
	}
	return Ids;
}
