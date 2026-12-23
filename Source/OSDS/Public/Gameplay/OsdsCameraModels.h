// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Math/RandomStream.h"
#include "Gameplay/OsdsVehicleControl.h"

/** Camera views in C / Y order: the seat, the hood, near and far chase, scenic, drone. The game opens in the driver's seat. */
enum class EOsdsView : uint8
{
	Driver = 0,
	Hood = 1,
	Chase = 2,
	FarChase = 3,
	Scenic = 4,
	Drone = 5,
};
constexpr uint8 OsdsViewCount = 6;

/** The driver's lens (godot-final:game/ViewLens.gd): vertical field of view; the
 *  horizontal angle follows the window's aspect ratio. */
enum class EOsdsLens : uint8
{
	Natural,   // 45 deg vertical (74 across 16:9): the default
	Screen,    // true FOV: the angle the physical screen subtends at the eye
	Wide,      // 67 deg: the previous Godot view, for tight streets
};

namespace OsdsLens
{
	constexpr double NaturalVerticalDeg = 45.0;
	constexpr double WideVerticalDeg = 67.0;
	/** Chase and scenic: 50 deg vertical (77 deg across 16:9). Godot used 62,
	 *  which with its speed-growing trail left the car a speck at highway pace. */
	constexpr double ChaseVerticalDeg = 50.0;

	/** Vertical FOV of a lens; Screen uses the screen's physical height and
	 *  the eye distance (cvars osds.Lens.ScreenHeightCm / ViewDistanceCm). */
	OSDS_API double VerticalFovDeg(EOsdsLens Lens, double ScreenHeightCm, double ViewDistanceCm);
	/** Unreal takes a horizontal FOV; convert for the viewport's aspect (width/height). */
	OSDS_API double HorizontalFromVerticalDeg(double VerticalDeg, double AspectRatio);
	OSDS_API const TCHAR* Label(EOsdsLens Lens);

	/** A screen's picture height from its diagonal (inches) and aspect (width/height), cm. */
	OSDS_API double ScreenHeightCm(double DiagonalInches, double AspectRatio);
	/**
	 * The true horizontal field of view: the angle the screen's width subtends at the eye,
	 * 2 atan(width / (2 distance)); 15.6 in 16:9 at 60 cm is 32.1 degrees.
	 */
	OSDS_API double TrueHorizontalFovDeg(double DiagonalInches, double AspectRatio, double ViewDistanceCm);
}

/** Driver eye pose in world space. */
struct FOsdsEyePose
{
	FVector Location = FVector::ZeroVector;   // cm
	FVector Forward = FVector::ForwardVector;
	FVector Up = FVector::UpVector;

	FRotator ToRotator() const;
};

/**
 * Driver head model, ported from godot-final:game/Cockpit.gd head_view(). The eye is not
 * welded to the chassis: a critically damped spring (9 rad/s) moves it against
 * the felt body acceleration (3 cm per g lateral, 2 cm per g longitudinal,
 * clamped), braking dips the gaze 1.5 deg per g, the gaze leads up to 4 deg
 * into the corner from 14 m/s, road roughness adds millimetre vibration, and
 * the view keeps 70 % of the body roll (the horizon is partly held, as a
 * person's vestibular reflex does). HeadMotion 0..1 scales every term except
 * the horizon. A person is never still either: the chest breathes, the neck balances the head and the
 * eyes wander a little over the road (4.2; all estimates), so a steady cruise does not look welded. Gaze lead is normalised by the car's own available rack rather
 * than the NB's 0.10 rad (plan-2026-11-10/15 correction).
 */
class OSDS_API FOsdsHeadModel
{
public:
	static constexpr double HeadOmega = 9.0;
	static constexpr double LateralMPerG = 0.030;
	static constexpr double LongitudinalMPerG = 0.020;
	static constexpr double LateralMaxM = 0.030;
	static constexpr double LongitudinalMaxM = 0.020;
	static constexpr double BrakePitchDeg = 1.5;
	static constexpr double GazeLeadDeg = 6.0;
	/** Up and down over crests and dips: 1.5 cm per g, at most 2 cm (estimates). */
	static constexpr double VerticalMPerG = 0.015;
	static constexpr double VerticalMaxM = 0.020;
	/** The head tips with the lean, 2.5 degrees per g, at most 2 (estimates). */
	static constexpr double TiltDegPerG = 2.5;
	static constexpr double TiltMaxDeg = 2.0;
	/** At rest: breathing 15 times a minute (a resting adult 12-20), postural sway under 0.5 Hz (estimates). */
	static constexpr double BreathHz = 0.25;
	static constexpr double BreathM = 0.0022;
	static constexpr double SwayM = 0.0045;
	static constexpr double WanderDeg = 0.45;
	static constexpr double HorizonFollow = 0.70;
	static constexpr double VibrationM = 0.0022;
	static constexpr double AccelFilterS = 0.06;

	FOsdsHeadModel();
	void Reset();

	/** Advance one rendered frame. Body is the pawn transform; WorldVelocityMps
	 *  the pawn's world velocity in m/s (Unreal axes). */
	FOsdsEyePose Update(const FTransform& Body, const FVector& WorldVelocityMps, const FOsdsVehicleSetup& Setup,
		const FOsdsDriveTelemetry& Telemetry, double DeltaTimeS);

	double HeadMotion = 1.0;

	/** Inspection for tests and the HUD. Body axes, metres / degrees / m/s^2. */
	const FVector& GetHeadOffsetM() const { return HeadOffset; }
	const FVector& GetFeltSpecificForce() const { return Felt; }
	double GetBrakePitchDeg() const { return BrakePitch; }
	double GetGazeDeg() const { return Gaze; }
	/** The still driver's own movement: metres, and degrees (pitch, yaw, roll). */
	const FVector& GetIdleM() const { return IdleM; }
	const FVector& GetIdleDeg() const { return IdleDeg; }

private:
	FVector HeadOffset = FVector::ZeroVector;
	FVector HeadVelocity = FVector::ZeroVector;
	FVector Felt = FVector::ZeroVector;
	FVector PreviousVelocity = FVector::ZeroVector;
	FVector LastAcceleration = FVector::ZeroVector;
	double PreviousSimTimeS = 0.0;
	FVector Vibration = FVector::ZeroVector;
	double Travel[4] = {0.0, 0.0, 0.0, 0.0};
	double TravelSlow = 0.0;
	double Roughness = 0.0;
	double Gaze = 0.0;
	double BrakePitch = 0.0;
	double Tilt = 0.0;
	double IdleS = 0.0;
	FVector IdleM = FVector::ZeroVector;
	FVector IdleDeg = FVector::ZeroVector;
	bool bStarted = false;
	FRandomStream Rng;
};

/**
 * Chase and scenic framing. Godot's chase sat at a body-fixed point, so a slide
 * never read on screen. Here the camera rides a yaw-only heading frame swung
 * toward the direction of travel by ChaseSlipShare of the body slip angle
 * beta = atan2(v_lat, |v_long|), clamped to +-35 deg and faded in from 2 to
 * 8 m/s forward, so the car is seen sideways in a drift. Reversing gives no
 * swing, a spin past 90 deg holds the last swing, and one 0.3 s lag smooths it
 * (plan-2026-11-10/15 corrected design (c)). Position offsets match
 * godot-final:game/Drive.gd: chase 5.8 m behind, 1.94 m up, 1.92 m right easing to 0.35 m
 * with speed, looking 3.9 m ahead at 0.70 m; scenic 7.2 m behind, 4.9 m right,
 * 3.45 m up.
 */
class OSDS_API FOsdsChaseFrame
{
public:
	static constexpr double ChaseSlipShare = 0.4;
	static constexpr double MaxBetaRad = 35.0 * UE_DOUBLE_PI / 180.0;
	static constexpr double LagS = 0.3;
	static constexpr double PositionRate = 10.0;

	/** Target swing (rad, positive = camera yaws right) for a body velocity;
	 *  bOutHold true when the car is spinning and the last swing should stay. */
	static double TargetSwingRad(const FVector& BodyVelocityMps, bool& bOutHold);

	void Reset();
	/** Advance and return the desired camera location (cm) and look target (cm)
	 *  before collision; bSnap places it without the position lag. */
	void Update(EOsdsView View, const FTransform& Body, const FVector& BodyVelocityMps, double DeltaTimeS, bool bSnap,
		FVector& OutLocation, FVector& OutLookAt);

	double GetSwingRad() const { return Swing; }
	/** After collision moves the camera, keep the smoothed position there. */
	void OverrideLocation(const FVector& Location) { SmoothedOffset = Location - LastPivot; }

private:
	double Swing = 0.0;
	FVector SmoothedOffset = FVector::ZeroVector;
	FVector LastPivot = FVector::ZeroVector;
	bool bHasLocation = false;
};

/**
 * The drone view: a camera that flies behind and above the car (5 m behind at rest, 6 m at
 * 30 m/s and over, 2.2 m up, looking 4 m ahead of the car at 0.8 m). Game design, not realism:
 * the numbers are a choice (estimate), set to keep the car and the road ahead in the frame.
 * - Yaw follows the car's heading through a critically damped spring (no overshoot), so a
 *   turn swings the view smoothly and never past the car's own heading.
 * - The position hangs on a spring: the car's acceleration in the yaw frame pushes the camera
 *   the other way (braking moves it toward the car, a left turn moves it right), at most MaxSprungM.
 * - The picture banks into a turn by the lateral g, at most MaxBankDeg.
 * Motion (0 to 1, the setting osds.Camera.DroneMotion) scales the sprung offset and the bank;
 * 0 gives a fixed, level camera that only follows the yaw.
 */
class OSDS_API FOsdsDroneFrame
{
public:
	static constexpr double BackRestM = 5.0;
	static constexpr double BackFastM = 6.0;
	static constexpr double FastMps = 30.0;
	static constexpr double UpM = 2.2;
	static constexpr double LookAheadM = 4.0;
	static constexpr double LookUpM = 0.8;
	static constexpr double YawOmega = 4.0;          // rad/s, the yaw spring (critically damped)
	static constexpr double SprungOmega = 5.0;       // rad/s, the position spring (critically damped)
	static constexpr double SprungPerMps2 = 0.06;    // m of offset for 1 m/s^2
	static constexpr double MaxSprungM = 0.6;
	static constexpr double BankPerG = 8.0;          // deg of bank for 1 g lateral
	static constexpr double MaxBankDeg = 4.0;
	static constexpr double BankOmega = 4.0;
	static constexpr double MaxStepS = 1.0 / 240.0;

	void Reset() { bStarted = false; }
	/**
	 * Advance by DeltaTimeS and return the camera location and look target (cm) before collision,
	 * and the bank (deg, positive = right side down). WorldVelocityMps is the car's world velocity.
	 */
	void Update(const FTransform& Body, const FVector& WorldVelocityMps, double DeltaTimeS, double Motion, bool bSnap,
		FVector& OutLocation, FVector& OutLookAt, double& OutBankDeg);

	double GetYawRad() const { return YawRad; }
	FVector2D GetSprungM() const { return FVector2D(SprungX, SprungY); }
	double GetBankDeg() const { return BankDeg; }

private:
	double YawRad = 0.0, YawRate = 0.0;
	double SprungX = 0.0, SprungY = 0.0, SprungVX = 0.0, SprungVY = 0.0;
	double BankDeg = 0.0, BankRate = 0.0;
	FVector LastVelocity = FVector::ZeroVector;
	bool bStarted = false;
};

namespace OsdsCameraGround
{
	/**
	 * How high a camera must be to stand on the land (cm). A short probe from just above the camera finds nothing when a
	 * hillside is higher than the probe, and the camera stays inside the hill. GroundAtEye and GroundAtCar: the land's
	 * height there, null where no tile is built. A car that is itself under the land (a tunnel, an underpass) keeps its camera with it.
	 */
	OSDS_API double EyeZ(double EyeZCm, const double* GroundAtEye, double CarZCm, const double* GroundAtCar, double ClearCm);
}

/** First-order filtered g readout for the HUD's g-meter (body axes, g). */
class OSDS_API FOsdsGMeter
{
public:
	void Reset() { bStarted = false; Value = FVector2D::ZeroVector; }
	/** Returns (longitudinal, lateral) g, positive = accelerating / turning right. */
	/** SimTimeS: the physics time of WorldVelocityMps (0 = unknown: use the frame time). */
	FVector2D Update(const FTransform& Body, const FVector& WorldVelocityMps, double DeltaTimeS, double SimTimeS = 0.0);
	const FVector2D& Get() const { return Value; }

private:
	FVector PreviousVelocity = FVector::ZeroVector;
	FVector LastAcceleration = FVector::ZeroVector;
	double PreviousSimTimeS = 0.0;
	FVector2D Value = FVector2D::ZeroVector;
	bool bStarted = false;
};
