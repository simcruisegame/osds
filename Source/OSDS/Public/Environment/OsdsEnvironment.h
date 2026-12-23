// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Environment/OsdsSolarPosition.h"
#include "Environment/OsdsTimeOfDay.h"
#include "Environment/OsdsWeather.h"
#include "Environment/OsdsColourLook.h"
#include "GameFramework/Actor.h"
#include "OsdsEnvironment.generated.h"

class UDirectionalLightComponent;
class UExponentialHeightFogComponent;
class UMaterialInstanceDynamic;
class UPostProcessComponent;
class UProceduralMeshComponent;
class USkyAtmosphereComponent;
class USkyLightComponent;
class UStaticMeshComponent;
class UVolumetricCloudComponent;

/**
 * The one sky of a OSDS world, built entirely in C++ at runtime:
 * a sun and a moon placed from the real latitude, longitude and UTC time, a
 * physically based atmosphere, volumetric clouds, a height fog for mist, a sky light
 * that captures the rendered sky every frame (time-sliced), and the camera's
 * physical auto-exposure band.
 *
 * Light is in physical units: the sun is the extraterrestrial 127.8 klx scaled by the
 * Earth-Sun distance and attenuated by SkyAtmosphere; the camera exposes in EV100.
 * World frame: +X east, +Y south, +Z up (see FOsdsSolarPosition).
 */
UCLASS(BlueprintType, Blueprintable)
class OSDS_API AOsdsEnvironment : public AActor
{
	GENERATED_BODY()

public:
	AOsdsEnvironment();

	virtual void Tick(float DeltaSeconds) override;
	virtual void OnConstruction(const FTransform& Transform) override;

	/** Moves the observer. ElevationM is the height above sea level of the world origin. */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Environment")
	void SetPlace(double LatitudeDeg, double LongitudeDeg, double ElevationM = 0.0);

	/** Sets the clock (UTC) and stops following the system clock. */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Environment")
	void SetUtcTime(const FDateTime& Utc);

	/** Follows the computer's clock (-OsdsRealTime). */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Environment")
	void FollowSystemClock();

	/**
	 * The default start: today at 10:00 local solar time at the place (a morning sun
	 * in the south-east at any longitude), then the clock runs at TimeScale. A later
	 * SetPlace moves the morning to the new longitude until the clock is set otherwise.
	 */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Environment")
	void StartInDaylight();

	/**
	 * Starts the clock on a choice of Settings > Time of day (OsdsTimeOfDay). My clock and the place's time now keep in
	 * step with the PC; the others start there, at once and again at each new place, and run on at TimeScale. SetUtcTime,
	 * FollowSystemClock and StartInDaylight end it.
	 */
	void SetTimeChoice(int32 Choice);
	/**
	 * Starts the clock on the saved choice of Settings, or at 10:00 with osds.Time.MyClock 0. Both are read again at each
	 * new place, until SetTimeChoice or one of those that end it.
	 */
	void StartFromSettings();
	bool IsFromSettings() const { return bFromSettings; }
	/** The choice the clock runs on; INDEX_NONE when a launch option, a console command or a test set the time, and for the 10:00 start. */
	int32 GetTimeChoice() const { return TimeChoice; }

	/** What the clocks at the place read: the PC's own clock with My clock. Right in a pause too, when nothing ticks. */
	FDateTime GetLocalTime() const;

	/**
	 * The place's offset from UTC as the live weather gives it at AtUtc, better than the boundaries this class knows.
	 * With My clock or a set hour only the first answer at a place counts, so the sun does not jump an hour when you
	 * drive over a time zone's line. Asked is where the weather was asked for: a first answer for another place is refused.
	 */
	void SetLiveUtcOffset(int32 OffsetSeconds, const FDateTime& AtUtc, double AskedLat, double AskedLon);

	/** 10:00 local mean solar time on the local date of Now at a longitude, in UTC. */
	static FDateTime MorningUtc(double LongitudeDeg, const FDateTime& NowUtc, double LocalSolarHour = 10.0);

	/** Applies observed or chosen weather: cloud cover, haze and fog, precipitation. */
	UFUNCTION(BlueprintCallable, Category = "OSDS|Environment")
	void SetWeather(const FOsdsWeatherConditions& Conditions);

	UFUNCTION(BlueprintPure, Category = "OSDS|Environment")
	FDateTime GetUtcTime() const { return UtcTime; }

	UFUNCTION(BlueprintPure, Category = "OSDS|Environment")
	const FOsdsWeatherConditions& GetWeather() const { return Weather; }

	/** Road surface water 0 (dry) to 1 (soaked), for road materials and tyre grip. */
	UFUNCTION(BlueprintPure, Category = "OSDS|Environment")
	float GetRoadWetness() const { return RoadWetnessOverride >= 0.0f ? FMath::Min(RoadWetnessOverride, 1.0f) : RoadWetness; }

	/** osds.Weather.RainSky: rain comes with its overcast sky (FOsdsWeather::WithRainSky). */
	static bool RainBringsClouds();

	/** A test's road water 0..1 for everything that asks: the materials, the grip, the spray. Negative follows the weather. */
	void SetRoadWetnessOverride(float Water) { RoadWetnessOverride = Water; }

	/** Unit vector toward the sun in the world frame. */
	UFUNCTION(BlueprintPure, Category = "OSDS|Environment")
	FVector GetSunDirection() const { return SunDirection; }

	/** The camera's reference exposure: EV100 of an 18 % grey horizontal card under this sky. */
	UFUNCTION(BlueprintPure, Category = "OSDS|Environment")
	float GetReferenceEV100() const { return ReferenceEV100; }

	/**
	 * The sky alone is dark enough for lamps to matter (reference EV under 6), so MegaLights draws them all for one fixed
	 * cost. Lamps do not count: under an oval's floodlights the eye is at EV 6.5, where the most lamps would else cost the most.
	 */
	bool IsSkyDarkForLamps() const;

	/** How far the closed cloud deck (FOsdsHaze::IsClosedDeck) has taken over the sky, 0 to 1. 0 with osds.Look.Haze 0. */
	float GetClosedDeck() const { return DeckShare; }
	/** The cloud cover the sky shows now: it eases to the weather's (at once with osds.Look.Haze 0). */
	float DrawnCloudCover() const;
	/** Draw the present weather at once instead of easing to it (console, lab and tests). */
	void SettleAir();

	/** Illuminance on a horizontal surface from the sun, sky and moon. */
	double GetNaturalGroundIlluminanceLux() const;

	const FOsdsSkyPosition& GetSunPosition() const { return SunPosition; }
	const FOsdsSkyPosition& GetMoonPosition() const { return MoonPosition; }

	/** One line with place, time, sun, moon, exposure and weather for logs and captures. */
	FString Describe() const;

	/** Recomputes sun, moon, sky and exposure now. */
	void UpdateSky();

	/**
	 * Light that is not the sky's on the ground the viewer looks at, lux
	 * (the player's own head lamps on the road ahead). It joins the sun, sky
	 * and moon in the reference exposure, so at night the camera adapts to
	 * the lit road the way a driver's eye or a dash camera does instead of
	 * staying open for starlight. 0 = none.
	 */
	void SetArtificialIlluminanceLux(double Lux);

	/**
	 * The city's sky glow at the horizon on a clear night, cd/m2 (0 in the country; the world
	 * streamer sets it from the street lights it has built). Shown after civil twilight.
	 */
	void SetSkyGlowLuminance(double Nits);
	double GetSkyGlowLuminance() const { return SkyGlowNits; }
	double GetArtificialIlluminanceLux() const { return ArtificialLux; }

	/** Look development: a cloud material scalar or one of the named atmosphere/exposure knobs (see OSDS.Env.Look). */
	void SetLookParameter(FName Name, float Value);

	/**
	 * Turns off any other sun, sky, cloud, fog or sky light in the world, or only in OnlyLevel
	 * (a streamed level or World Partition cell that has just been added).
	 */
	void TakeOverLevelLighting(const ULevel* OnlyLevel = nullptr);

	// Place and time

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Place")
	double LatitudeDeg = 25.78;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Place")
	double LongitudeDeg = -80.13;

	/** Height of the world origin above sea level; lowers the atmosphere's ground to match. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Place")
	double ElevationM = 0.0;

	/** Degrees the map's north is turned from -Y toward +X (0 for the Web Mercator map). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Place")
	double NorthYawDeg = 0.0;

	/** Follow the system clock; otherwise UtcTime advances by TimeScale per second. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Time")
	bool bFollowSystemClock = true;

	/** Started by StartInDaylight and not set otherwise since: a new place gets its own morning. */
	UPROPERTY(VisibleAnywhere, Category = "Time")
	bool bDaylightStart = false;

	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Time")
	float TimeScale = 1.0f;

	/** Seconds of sky time between full sky updates (the sky light re-captures continuously). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Time")
	float SkyUpdateSeconds = 2.0f;

	// Camera

	/** EV the auto exposure may open up below the reference (dark streets, under trees). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float ExposureOpenStops = 3.0f;

	/** The same limit in daylight (reference EV100 above 11, fading in from 8). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float DaylightOpenStops = 1.9f;

	/**
	 * The daylight limit while the player sits in the driver's seat. Inside an open cabin under
	 * trees the meter saw the shaded cabin and forest and opened 3 EV, so the sunlit black dash
	 * and wheel came out light grey-tan; the eye keeps them black (lightness constancy).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float DriverDaylightOpenStops = 0.75f;

	/**
	 * The night limit in the driver's seat. With 3 EV the meter swung 2.5 EV as each street lamp
	 * crossed the windscreen, and the cabin and road pulsed with it (estimate, by eye in Chicago).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float DriverNightOpenStops = 1.5f;

	/**
	 * The outside daylight limit under a low sun (below 15 degrees, fading out by 40). Sunlit patches
	 * then stand far above the shade the meter reads, and at 1.9 EV they went white (estimate, by eye
	 * on the Tail of the Dragon at 19:00 local).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float LowSunOpenStops = 1.3f;

	/** HighlightContrast under a low sun (the same fade): holds those patches' tone (estimate). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float LowSunHighlightContrast = 0.65f;

	/** The player's camera is in the driver's seat (set by the driven car every frame). */
	void SetDriverView(bool bInSeat) { if (bInSeat != bDriverView) { bDriverView = bInSeat; ApplyExposure(); } }

	/** Darkest part of the picture the exposure meter ignores (percent of pixels). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float ExposureLowPercent = 10.0f;

	/**
	 * EV above the reference the camera may close down to. Negative: real cameras on sunny
	 * Ocean Drive exposed 1.1-1.6 EV below a grey-card reading (Commons EXIF), never above it.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float ExposureCloseStops = -0.5f;

	/**
	 * Exposure compensation. The lighting lab's +0.7 matched the brightness of phone photographs
	 * of Ocean Drive, but phones hold the sky with HDR tone mapping and ours turned it milky
	 * white; +0.2 with stronger highlight compression (DefaultEngine.ini LocalExposure) keeps
	 * the street bright and the sky the deep blue of the reference frame (Panoramax 4b6d216b).
	 * +0.35 since 2026-12-06 with the firmer local exposure below: over six realism poses +0.2
	 * scored 47.7 and +0.5 scored 48.6 against 46.1 before (base), but +0.5 washed out the Lummus
	 * promenade, so the midpoint (estimate between two measured points).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float ExposureCompensation = 0.35f;

	/**
	 * Daylight only (reference EV100 above 11, fading in from 8, so night is untouched): a third
	 * of a stop darker. Against the Lummus Park photograph at its hour the frame was 13 % too
	 * bright on average with the shadows lifted (luma mean 127 vs 115, p10 66 vs 40, p99 210 vs
	 * 200); at -0.3 it reads mean 113, p99 200 (the owner found the game too bright, 2026-11-12).
	 * -0.1 since 2026-12-01 (+0.2 EV): over the 17 scored realism poses the game's mean luma was
	 * about 16 of 255 below the photographs' (Lummus alone had set -0.3).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float DaylightCompensation = -0.1f;

	/**
	 * Local exposure highlight contrast in clear daylight (1 = none, lower compresses the bright end
	 * as a phone's HDR does). It eases to 0.9 under overcast. 0.55 squashed sunlit walls and
	 * concrete toward the sky's grey, the flat look against photographs; 0.8 (with shadow
	 * contrast 0.7) raised the realism mean on lummus, detroit, nyc and plains from 44.95 to 45.65
	 * and kept the frame's p95 at 179 of 255 instead of 172 (look lane sweeps, 2026-12-06).
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float HighlightContrast = 0.8f;

	/**
	 * Darkest part of the picture the meter ignores in the driver's seat (percent). The dark cabin
	 * fills about half the frame; a camera on the dash meters the road and sky through the glass.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float DriverLowPercent = 10.0f;

	/** The colour look of the place (FOsdsColourLook, data/look/looks.json), set by SetPlace. */
	const FOsdsColourLook& GetColourLook() const { return ColourLook; }

	/** Colour saturation of the camera rendering in daylight (1 = neutral); night desaturation multiplies it. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float CameraSaturation = 1.0f;

	/** The camera's white point, K; 0 = auto, from the sun and cloud (CameraWhiteBalanceK). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Exposure")
	float WhiteBalanceK = 0.0f;

	/** Ground albedo the atmosphere's planet surface uses for bounce and below the horizon. */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Atmosphere")
	FLinearColor GroundAlbedo = FLinearColor(0.12f, 0.12f, 0.11f);

	/**
	 * Aerosol scale height, km: sea salt sits low in the marine boundary layer (about 0.5-1 km).
	 * 0.45 since 2026-12-06: at 0.7 the Mie haze greyed the whole sky dome (Ocean Drive sky
	 * pixels about RGB 116,134,149 vs a clear blue in the photographs); 0.3 scored best at
	 * Lummus but lost the cirrus-pale sky of the plains photo, 0.45 sits between (estimate).
	 * The optical depth itself still comes from the weather data or the visibility.
	 */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Atmosphere")
	float AerosolScaleHeightKm = 0.45f;

	/** Fraction of aerosol extinction that is scattering (maritime about 0.97, urban 0.85). */
	UPROPERTY(EditAnywhere, BlueprintReadWrite, Category = "Atmosphere")
	float AerosolSingleScatteringAlbedo = 0.93f;

	// Components

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<USceneComponent> Root;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UDirectionalLightComponent> Sun;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UDirectionalLightComponent> MoonLight;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<USkyAtmosphereComponent> Atmosphere;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<USkyLightComponent> SkyLight;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UVolumetricCloudComponent> Clouds;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UExponentialHeightFogComponent> HeightFog;

	UPROPERTY(VisibleAnywhere, BlueprintReadOnly, Category = "Components")
	TObjectPtr<UPostProcessComponent> Camera;

protected:
	virtual void BeginPlay() override;

private:
	void UpdateRain(float DeltaSeconds);
	void ApplyAtmosphere();
	void ApplyFog();
	/** The air as drawn: it follows a change of weather over about three quarters of a minute, so nothing jumps. */
	bool EaseAir(float DeltaSeconds);
	void SnapAir();
	/** Every frame: the easing, the fog's height, the drifting deck, and the switch turned by hand. */
	void TickAir(float DeltaSeconds);
	void ApplyDeck();
	/** The lowest ground around the car, one probe at a time: morning mist lies there. */
	void ProbeValley(const FVector& Here, float DeltaSeconds);
	/** Whether the overcast sky can be drawn; makes it (hidden) if it was not there yet. */
	bool HasDeckSky();
	void MakeDeck();
	double WantMist() const;
	double Humidity() const;
	float DrawnCover = 0.12f;
	float DrawnVisibilityKm = 40.0f;
	float DeckShare = 0.0f;
	float DrawnHumidity = 60.0f;
	float DrawnOpticalDepth = 0.0f;
	float DrawnRain = 0.0f;
	float DrawnMist = 0.0f;
	double MistShareNow = 0.0;
	bool bAirWaits = false;
	float SecondsSinceAir = 0.0f;
	int32 HazeWas = -1;
	double FogBaseCm = 0.0;
	double ValleyCm = 0.0;
	double ValleyWantCm = 0.0;
	bool bAirHasGround = false;
	double ValleyNextCm = TNumericLimits<double>::Max();
	int32 ValleyProbe = 0;
	float SecondsSinceProbe = 0.0f;
	FVector2D DeckDriftKm = FVector2D::ZeroVector;
	double SkyGlowNits = 0.0;
	void ApplyClouds();
	void ApplyExposure();
	/** The camera-look pass (osds.Look.Cine): bloom, vignette, grain, depth of field, split tone, sun rays, far haze. */
	void ApplyCameraLook(float Day);
	bool bDriverView = false;
	/** The meter's mask from the seat (3.2 item 1): the windscreen and side glass, not the dash. */
	UPROPERTY(Transient)
	TObjectPtr<class UTexture2D> WindscreenMeterMask;
	FOsdsColourLook ColourLook;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> CloudMaterial;

	UPROPERTY(Transient)
	TObjectPtr<UProceduralMeshComponent> RainMesh;

	/** The overcast sky (OsdsOvercast), made at the start and hidden under any other sky. */
	UPROPERTY(Transient)
	TObjectPtr<UStaticMeshComponent> DeckDome;

	UPROPERTY(Transient)
	TObjectPtr<UMaterialInstanceDynamic> DeckMaterial;

	FVector RainTravel = FVector::ZeroVector;
	TArray<FVector> RainVertices;
	TArray<FColor> RainColors;

	/** The instant a clock that keeps in step with the PC shows now. */
	FDateTime ReadClock() const;
	/** The season the drive's clock has, read at each place: the trees there are built in it too. */
	void ReadSeason();
	void ReadSettings();
	/** Starts TimeChoice, or the 10:00 start, at the place. */
	void StartClock();
	int32 TimeChoice = INDEX_NONE;
	bool bFromSettings = false;
	/** The chosen season's month at this place; 0: today's. */
	int32 ClockMonth = 0;
	bool bSeasonRead = false;
	OsdsTimeOfDay::FZone Zone;
	bool bLiveZone = false;

	FDateTime UtcTime;
	FOsdsWeatherConditions Weather;
	FOsdsSkyPosition SunPosition;
	FOsdsSkyPosition MoonPosition;
	FVector SunDirection = FVector::UpVector;
	FVector MoonDirection = FVector::UpVector;
	float ReferenceEV100 = 15.0f;
	double ArtificialLux = 0.0;
	double NaturalGroundLuxFromMoon = 0.0;
	/** Rain that was falling when the player came has soaked the road already (osds.Weather.RainSoaked). */
	void SoakIfArriving();
	float RoadWetness = 0.0f;
	float RoadWetnessOverride = -1.0f;
	double SecondsAtPlace = 0.0;
	float SecondsSinceSkyUpdate = 0.0f;
	double SimulatedSeconds = 0.0;
};
