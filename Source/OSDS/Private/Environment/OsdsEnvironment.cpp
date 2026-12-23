// Copyright OSDS contributors. All Rights Reserved.

#include "Environment/OsdsEnvironment.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsHitch.h"
#include "World/OsdsWorldStreamer.h"
#include "Engine/Texture2D.h"

#include "Components/DirectionalLightComponent.h"
#include "Components/ExponentialHeightFogComponent.h"
#include "Components/PostProcessComponent.h"
#include "Components/SkyAtmosphereComponent.h"
#include "Components/SkyLightComponent.h"
#include "Camera/PlayerCameraManager.h"
#include "Components/StaticMeshComponent.h"
#include "Components/VolumetricCloudComponent.h"
#include "Engine/StaticMesh.h"
#include "Engine/Level.h"
#include "EngineUtils.h"
#include "Environment/OsdsDaylightModel.h"
#include "Environment/OsdsHaze.h"
#include "Environment/OsdsSeatExposure.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Materials/MaterialInterface.h"
#include "HAL/IConsoleManager.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "World/OsdsHitch.h"

DEFINE_LOG_CATEGORY_STATIC(LogOsdsEnvironment, Log, All);

static TAutoConsoleVariable<int32> CVarRainSky(
	TEXT("osds.Weather.RainSky"), 1,
	TEXT("1: rain brings an overcast, dimmer sky. 0: rain falls from whatever sky the weather names."));

static TAutoConsoleVariable<int32> CVarRainSoaked(
	TEXT("osds.Weather.RainSoaked"), 1,
	TEXT("1: where it already rains when the player arrives, the road starts soaked. 0: every road starts dry and takes minutes to get wet."));

namespace
{
	/** Visibility below which the remaining extinction is drawn as a ground fog layer rather than haze. */
	constexpr double HazeFloorVisibilityKm = 8.0;
	/** Scale height of mist and fog near the ground, metres. */
	constexpr double GroundFogScaleHeightM = 150.0;
	/** Angular diameter of the sun and moon, degrees. */
	constexpr float SunAngularDiameterDeg = 0.533f;
	constexpr float MoonAngularDiameterDeg = 0.518f;
	/** Angstrom exponent of the aerosol: marine about 0.5, continental 1.3. */
	constexpr float AerosolAngstrom = 0.7f;

	FLinearColor AerosolSpectralShape(float Angstrom = AerosolAngstrom)
	{
		// Relative extinction at the red, green and blue primaries (about 610, 550, 465 nm).
		return FLinearColor(FMath::Pow(550.0f / 610.0f, Angstrom), 1.0f, FMath::Pow(550.0f / 465.0f, Angstrom));
	}

	void ReaimLight(USceneComponent* Light, const FRotator& Want)
	{
		const double OffRad = Light->GetComponentQuat().AngularDistance(Want.Quaternion());
		if (OffRad > FMath::DegreesToRadians(0.1)) Light->SetWorldRotation(Want);
	}

	FRotator LightRotationToward(const FVector& DirectionToBody)
	{
		// A directional light shines along its forward (+X) axis, away from the body.
		return FRotationMatrix::MakeFromX(-DirectionToBody).Rotator();
	}
}

AOsdsEnvironment::AOsdsEnvironment()
{
	PrimaryActorTick.bCanEverTick = true;
	PrimaryActorTick.TickGroup = TG_PrePhysics;
	SetActorEnableCollision(false);

	Root = CreateDefaultSubobject<USceneComponent>(TEXT("Root"));
	Root->SetMobility(EComponentMobility::Movable);
	RootComponent = Root;

	Sun = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("Sun"));
	Sun->SetupAttachment(Root);
	Sun->SetMobility(EComponentMobility::Movable);
	Sun->SetAtmosphereSunLight(true);
	Sun->SetAtmosphereSunLightIndex(0);
	Sun->SetLightSourceAngle(SunAngularDiameterDeg);
	Sun->bUseTemperature = false;
	Sun->SetLightColor(FLinearColor::White);
	Sun->SetCastShadows(true);
	Sun->bCastCloudShadows = true;
	Sun->CloudShadowStrength = 1.0f;
	Sun->CloudShadowOnSurfaceStrength = 1.0f;
	// 20 km: the haze hides cloud shadows beyond it from the street, and the High preset's 192-texel map
	// then has 100 m texels (DefaultScalability.ini).
	Sun->CloudShadowExtent = 20.0f;
	Sun->CloudShadowMapResolutionScale = 1.0f;
	Sun->bCastShadowsOnClouds = true;
	Sun->bCastShadowsOnAtmosphere = true;
	Sun->bPerPixelAtmosphereTransmittance = true;
	Sun->SetIntensity(static_cast<float>(FOsdsDaylightModel::ExtraterrestrialSunLux()));
	// Short screen-space contact shadows: the virtual shadow map misses the last centimetres
	// where a tyre meets the road, a kerb meets the gutter or a bench foot meets the paving, so
	// things looked pasted on. 2 % of the screen is a few centimetres near the car.
	Sun->ContactShadowLength = 0.02f;
	Sun->ContactShadowLengthInWS = false;
	Sun->ContactShadowCastingIntensity = 1.0f;
	Sun->ContactShadowNonCastingIntensity = 0.0f;

	MoonLight = CreateDefaultSubobject<UDirectionalLightComponent>(TEXT("Moon"));
	MoonLight->SetupAttachment(Root);
	MoonLight->SetMobility(EComponentMobility::Movable);
	MoonLight->SetAtmosphereSunLight(true);
	MoonLight->SetAtmosphereSunLightIndex(1);
	MoonLight->SetLightSourceAngle(MoonAngularDiameterDeg);
	// Moonlight is physically a little redder than sunlight, but at night the eye shifts toward blue
	// (Purkinje); the atmosphere still reddens it near the horizon. Slightly cool here, as seen.
	MoonLight->SetLightColor(FLinearColor(0.86f, 0.93f, 1.0f));
	MoonLight->SetCastShadows(false);
	MoonLight->bCastCloudShadows = true;
	MoonLight->SetIntensity(0.0f);
	MoonLight->ForwardShadingPriority = 0;

	Atmosphere = CreateDefaultSubobject<USkyAtmosphereComponent>(TEXT("Atmosphere"));
	Atmosphere->SetupAttachment(Root);
	Atmosphere->TransformMode = ESkyAtmosphereTransformMode::PlanetTopAtComponentTransform;

	Clouds = CreateDefaultSubobject<UVolumetricCloudComponent>(TEXT("Clouds"));
	Clouds->SetupAttachment(Root);

	HeightFog = CreateDefaultSubobject<UExponentialHeightFogComponent>(TEXT("HeightFog"));
	HeightFog->SetupAttachment(Root);
	HeightFog->SetFogDensity(0.0f);
	HeightFog->SetFogInscatteringColor(FLinearColor::Black);
	HeightFog->SetDirectionalInscatteringColor(FLinearColor::Black);
	HeightFog->SetVolumetricFog(true);
	HeightFog->SetVolumetricFogScatteringDistribution(0.6f);
	HeightFog->SetVolumetricFogAlbedo(FColor::White);
	HeightFog->SetVolumetricFogDistance(3000.0f * 100.0f);

	SkyLight = CreateDefaultSubobject<USkyLightComponent>(TEXT("SkyLight"));
	SkyLight->SetupAttachment(Root);
	SkyLight->SetMobility(EComponentMobility::Movable);
	SkyLight->bRealTimeCapture = true;
	SkyLight->SourceType = SLS_CapturedScene;
	// Below the horizon the capture sees the atmosphere's lit planet surface (GroundAlbedo).
	SkyLight->bLowerHemisphereIsBlack = false;
	SkyLight->CubemapResolution = 128;
	SkyLight->bCloudAmbientOcclusion = true;
	SkyLight->CloudAmbientOcclusionExtent = 50.0f;
	SkyLight->SetIntensity(1.0f);

	Camera = CreateDefaultSubobject<UPostProcessComponent>(TEXT("Camera"));
	Camera->SetupAttachment(Root);
	Camera->bUnbound = true;
	Camera->Priority = -1.0f; // a level or camera volume can still override the look

	Zone = OsdsTimeOfDay::ZoneAt(LatitudeDeg, LongitudeDeg);
	UtcTime = FDateTime::UtcNow();
}

void AOsdsEnvironment::OnConstruction(const FTransform& Transform)
{
	Super::OnConstruction(Transform);
	UpdateSky();
}

void AOsdsEnvironment::BeginPlay()
{
	Super::BeginPlay();
	if (Clouds && !CloudMaterial)
	{
		if (UMaterialInterface* Base = Clouds->GetMaterial())
		{
			CloudMaterial = UMaterialInstanceDynamic::Create(Base, this);
			Clouds->SetMaterial(CloudMaterial);
		}
	}
	if (bFollowSystemClock)
	{
		UtcTime = ReadClock();
	}
	HasDeckSky(); // makes the hidden rain sky now: made at the first rain it would stop the drive
	ApplyAtmosphere();
	ApplyClouds();
	UpdateSky();
}

void AOsdsEnvironment::Tick(float DeltaSeconds)
{
	OSDS_HITCH_SCOPE("tick: sky and light");
	Super::Tick(DeltaSeconds);

	if (bFollowSystemClock)
	{
		UtcTime = ReadClock();
	}
	else if (TimeScale != 0.0f)
	{
		SimulatedSeconds += static_cast<double>(DeltaSeconds) * TimeScale;
		if (FMath::Abs(SimulatedSeconds) >= 0.25)
		{
			UtcTime += FTimespan::FromSeconds(SimulatedSeconds);
			SimulatedSeconds = 0.0;
		}
	}

	SecondsAtPlace += DeltaSeconds;
	RoadWetness = FOsdsWeather::StepRoadWetness(RoadWetness, Weather.bRaining, DeltaSeconds * FMath::Max(FMath::Abs(TimeScale), 1.0f));
	UpdateRain(DeltaSeconds);
	TickAir(DeltaSeconds);

	// Sky time moves slowly; a fast clock (TimeScale) updates every frame so the sun glides.
	SecondsSinceSkyUpdate += DeltaSeconds * FMath::Max(FMath::Abs(TimeScale), 1.0f);
	if (SecondsSinceSkyUpdate >= SkyUpdateSeconds || FMath::Abs(TimeScale) > 30.0f)
	{
		SecondsSinceSkyUpdate = 0.0f;
		UpdateSky();
	}
}

namespace
{
	/** Over about 50 km apart. */
	bool IsAnotherPlace(double LatA, double LonA, double LatB, double LonB)
	{
		return FMath::Abs(LatA - LatB) > 0.5 || FMath::Abs(LonA - LonB) > 0.5;
	}
}

bool AOsdsEnvironment::RainBringsClouds()
{
	return CVarRainSky.GetValueOnAnyThread() != 0;
}

void AOsdsEnvironment::SoakIfArriving()
{
	// The live weather answers some seconds after the start, so the first minute still counts as arriving (estimate).
	if (Weather.bRaining && SecondsAtPlace < 60.0 && CVarRainSoaked.GetValueOnGameThread() != 0)
	{
		RoadWetness = FMath::Max(RoadWetness, FOsdsWeather::SoakedStart);
	}
}

void AOsdsEnvironment::SetPlace(double InLatitudeDeg, double InLongitudeDeg, double InElevationM)
{
	OSDS_HITCH_SCOPE("sky: another place");
	// Another place, another road: its water is not the last place's.
	if (IsAnotherPlace(InLatitudeDeg, InLongitudeDeg, LatitudeDeg, LongitudeDeg))
	{
		RoadWetness = 0.0f;
		SecondsAtPlace = 0.0;
		SoakIfArriving();
		bLiveZone = false;
	}
	if (!bLiveZone) Zone = OsdsTimeOfDay::ZoneAt(InLatitudeDeg, InLongitudeDeg);
	LatitudeDeg = FMath::Clamp(InLatitudeDeg, -90.0, 90.0);
	LongitudeDeg = FMath::Wrap(InLongitudeDeg, -180.0, 180.0);
	ElevationM = InElevationM;
	ColourLook = OsdsColourLooks::At(LatitudeDeg, LongitudeDeg);
	// A season chosen on the way counts from here, for the sun as for the trees.
	ReadSeason();
	if (bFromSettings) ReadSettings();
	StartClock();
	if (SecondsAtPlace < 60.0) SnapAir();
	ApplyAtmosphere();
	UpdateSky();
}

FDateTime AOsdsEnvironment::MorningUtc(double LongitudeDeg, const FDateTime& NowUtc, double LocalSolarHour)
{
	const FTimespan Offset = FTimespan::FromHours(LongitudeDeg / 15.0);
	const FDateTime LocalDate = (NowUtc + Offset).GetDate();
	return LocalDate + FTimespan::FromHours(LocalSolarHour) - Offset;
}

FDateTime AOsdsEnvironment::ReadClock() const
{
	switch (TimeChoice)
	{
	case OsdsTimeOfDay::MyClock: return OsdsTimeOfDay::ToUtc(OsdsTimeOfDay::MyClockNow(ClockMonth), Zone);
	case OsdsTimeOfDay::PlaceNow: return OsdsTimeOfDay::InSeason(FDateTime::UtcNow(), ClockMonth);
	default: return FDateTime::UtcNow();
	}
}

void AOsdsEnvironment::ReadSeason()
{
	// 0 for season Today, not the PC's month: against that, the last evening of a month (already the next month in UTC)
	// went to the 15th.
	ClockMonth = OsdsCellContext::ChosenMonth();
	bSeasonRead = true;
}

void AOsdsEnvironment::ReadSettings()
{
	TimeChoice = OsdsTimeOfDay::IsMyClockOn() ? OsdsTimeOfDay::Get() : static_cast<int32>(INDEX_NONE);
	bDaylightStart = TimeChoice == INDEX_NONE;
}

void AOsdsEnvironment::StartClock()
{
	if (!bSeasonRead) ReadSeason();
	if (TimeChoice == INDEX_NONE)
	{
		if (!bDaylightStart) return; // a fixed time stays at a new place
		bFollowSystemClock = false;
		UtcTime = MorningUtc(LongitudeDeg, OsdsTimeOfDay::InSeason(FDateTime::UtcNow(), ClockMonth));
		SimulatedSeconds = 0.0;
		return;
	}
	bFollowSystemClock = TimeChoice == OsdsTimeOfDay::MyClock || TimeChoice == OsdsTimeOfDay::PlaceNow;
	UtcTime = bFollowSystemClock ? ReadClock()
		: OsdsTimeOfDay::StartUtc(TimeChoice, LatitudeDeg, LongitudeDeg, Zone, OsdsTimeOfDay::MyClockNow(ClockMonth));
	SimulatedSeconds = 0.0;
}

void AOsdsEnvironment::SetTimeChoice(int32 Choice)
{
	TimeChoice = FMath::Clamp(Choice, 0, static_cast<int32>(OsdsTimeOfDay::Count) - 1);
	bDaylightStart = false;
	bFromSettings = false;
	StartClock();
	SnapAir(); // the clock jumped: the air of the new hour is there with it
	UpdateSky();
}

void AOsdsEnvironment::StartFromSettings()
{
	bFromSettings = true;
	ReadSettings();
	StartClock();
	SnapAir(); // the clock jumped: the air of the new hour is there with it
	UpdateSky();
}

FDateTime AOsdsEnvironment::GetLocalTime() const
{
	// Not worked back from UTC: the hour a place skips in March would read an hour off.
	if (bFollowSystemClock && TimeChoice == OsdsTimeOfDay::MyClock) return OsdsTimeOfDay::MyClockNow(ClockMonth);
	return OsdsTimeOfDay::ToLocal(bFollowSystemClock ? ReadClock() : UtcTime, Zone);
}

void AOsdsEnvironment::SetLiveUtcOffset(int32 OffsetSeconds, const FDateTime& AtUtc, double AskedLat, double AskedLon)
{
	// A slow answer for the place before this one. After this place's own first answer there is none on the way any more,
	// and a long drive may go on into the next zone.
	if (!bLiveZone && IsAnotherPlace(AskedLat, AskedLon, LatitudeDeg, LongitudeDeg)) return;
	const bool bSetHour = TimeChoice == OsdsTimeOfDay::Noon || TimeChoice >= OsdsTimeOfDay::FirstHour;
	if (bLiveZone && (bSetHour || TimeChoice == OsdsTimeOfDay::MyClock)) return;
	OsdsTimeOfDay::FZone Live = Zone;
	Live.StandardSeconds = OffsetSeconds - (OsdsTimeOfDay::IsDaylightTime(AtUtc, Zone) ? 3600 : 0);
	// More than an hour from the map's own zone cannot be right.
	if (FMath::Abs(Live.StandardSeconds - OsdsTimeOfDay::ZoneAt(LatitudeDeg, LongitudeDeg).StandardSeconds) > 3600) return;
	bLiveZone = true;
	if (Live == Zone) return;
	const int32 Shift = Zone.StandardSeconds - Live.StandardSeconds;
	Zone = Live;
	UE_LOG(LogOsdsEnvironment, Display, TEXT("The place's clock is UTC%+.1f h in standard time (from the live weather)."), Zone.StandardSeconds / 3600.0);
	if (TimeChoice == OsdsTimeOfDay::MyClock) UtcTime = ReadClock();
	else if (bSetHour) UtcTime += FTimespan::FromSeconds(static_cast<double>(Shift));
	else return;
	UpdateSky();
}

void AOsdsEnvironment::StartInDaylight()
{
	TimeChoice = INDEX_NONE;
	bDaylightStart = true;
	bFromSettings = false;
	StartClock();
	SnapAir(); // the clock jumped: the air of the new hour is there with it
	UpdateSky();
}

void AOsdsEnvironment::SetUtcTime(const FDateTime& Utc)
{
	TimeChoice = INDEX_NONE;
	bFromSettings = false;
	bDaylightStart = false;
	bFollowSystemClock = false;
	UtcTime = Utc;
	SimulatedSeconds = 0.0;
	SnapAir(); // the clock jumped: the air of the new hour is there with it
	UpdateSky();
}

void AOsdsEnvironment::FollowSystemClock()
{
	TimeChoice = INDEX_NONE;
	bFromSettings = false;
	bFollowSystemClock = true;
	bDaylightStart = false;
	UtcTime = FDateTime::UtcNow();
	SnapAir(); // the clock jumped: the air of the new hour is there with it
	UpdateSky();
}

void AOsdsEnvironment::SetWeather(const FOsdsWeatherConditions& Conditions)
{
	Weather = Conditions;
	Weather.CloudCover = FMath::Clamp(Weather.CloudCover, 0.0f, 1.0f);
	Weather.VisibilityM = FMath::Max(Weather.VisibilityM, 50.0f);
	// -OsdsLiveWind=<m/s>, for look tests: this wind whatever the live weather says. Here, so that trees, grass, palms,
	// water, mist, clouds and rain all have the same one.
	static const float ForcedWindMs = [] { float V = -1.0f; FParse::Value(FCommandLine::Get(), TEXT("OsdsLiveWind="), V); return V; }();
	if (ForcedWindMs >= 0.0f) FOsdsWeather::SetWind(Weather, ForcedWindMs);
	SoakIfArriving();
	// While the player arrives the sky is simply there; later it changes slowly (TickAir).
	if (SecondsAtPlace < 60.0 || !FOsdsHaze::IsOn()) SnapAir();
	ApplyAtmosphere();
	ApplyClouds();
	UpdateSky();
}

void AOsdsEnvironment::ApplyAtmosphere()
{
	OSDS_HITCH_SCOPE("sky: air");
	if (!Atmosphere)
	{
		return;
	}
	// The world origin stands ElevationM above sea level: put the planet's surface that far below it.
	Atmosphere->SetRelativeLocation(FVector(0.0, 0.0, -ElevationM * 100.0));
	Atmosphere->SetGroundAlbedo(GroundAlbedo.ToFColor(true));

	// Haze from visibility: clean-air Rayleigh is the atmosphere's own; the rest is aerosol.
	const double VisibilityKm = Weather.VisibilityM / 1000.0;
	const double HazeVisibilityKm = FMath::Max(VisibilityKm, HazeFloorVisibilityKm);
	double Aerosol = FOsdsDaylightModel::AerosolExtinctionPerKm(HazeVisibilityKm);
	if (Weather.AerosolOpticalDepth > 0.0f && VisibilityKm >= 10.0)
	{
		// A measured column (CAMS aerosol optical depth) beats a visibility guess in clear air:
		// for an exponential profile the surface extinction is the column over its scale height.
		Aerosol = FOsdsDaylightModel::AerosolForOpticalDepth(Weather.AerosolOpticalDepth, AerosolScaleHeightKm);
	}
	double ScaleHeightKm = AerosolScaleHeightKm;
	float Angstrom = AerosolAngstrom;
	if (FOsdsHaze::IsOn())
	{
		const FOsdsHaze::FAir Air = FOsdsHaze::Air(FMath::Max(static_cast<double>(DrawnVisibilityKm), HazeFloorVisibilityKm), DrawnHumidity, DrawnOpticalDepth,
			LatitudeDeg, LongitudeDeg, SunPosition.ApparentElevationDeg);
		// Under a closed deck the atmosphere's haze would still be lit by the full sun above the clouds (its multiple
		// scattering is not shadowed), the white of the rain skies: there the height fog draws it, in the deck's own light.
		Aerosol = Air.SurfacePerKm * (1.0 - DeckShare);
		ScaleHeightKm = Air.ScaleHeightKm;
		Angstrom = static_cast<float>(Air.Angstrom);
	}
	const float Albedo = FMath::Clamp(AerosolSingleScatteringAlbedo, 0.5f, 1.0f);
	Atmosphere->SetMieScattering(AerosolSpectralShape(Angstrom));
	Atmosphere->SetMieAbsorption(AerosolSpectralShape(Angstrom));
	Atmosphere->SetMieScatteringScale(static_cast<float>(Aerosol * Albedo));
	Atmosphere->SetMieAbsorptionScale(static_cast<float>(Aerosol * (1.0f - Albedo)));
	Atmosphere->SetMieExponentialDistribution(FMath::Max(static_cast<float>(ScaleHeightKm), 0.1f));
	// Continental and marine aerosols scatter strongly forward (asymmetry g about 0.7-0.8). The low
	// end since 2026-12-06: at 0.76 a white glow filled a third of the sky round a low sun at Laguna
	// Seca; at 0.6 it shrank to a halo (lab/look/loop1-light.md).
	Atmosphere->SetMieAnisotropy(0.7f);

	ApplyFog();
}

void AOsdsEnvironment::SetSkyGlowLuminance(double Nits)
{
	Nits = FMath::Max(Nits, 0.0);
	if (FMath::Abs(Nits - SkyGlowNits) <= 0.05 * FMath::Max(Nits, SkyGlowNits) + 1.0e-5)
	{
		return;
	}
	SkyGlowNits = Nits;
	ApplyFog();
}

void AOsdsEnvironment::ApplyFog()
{
	if (!HeightFog)
	{
		return;
	}
	// Below the haze floor the rest of the Koschmieder extinction is mist/fog near the ground.
	const double VisibilityKm = Weather.VisibilityM / 1000.0;
	const double HazeVisibilityKm = FMath::Max(VisibilityKm, HazeFloorVisibilityKm);
	const double Total = FOsdsDaylightModel::ExtinctionPerKmForVisibility(VisibilityKm);
	const double Haze = FOsdsDaylightModel::ExtinctionPerKmForVisibility(HazeVisibilityKm);
	const double FogPerKm = FMath::Max(Total - Haze, 0.0);

	// A city's sky glow: light from the streets scattered back by the low air, brightest toward
	// the horizon. Drawn as a fog layer whose in-scattering is the glow's luminance at the
	// horizon; its optical depth straight up (0.1/km over a 1.6 km scale height, 0.16) sets the
	// zenith to about 15 % of that: 9 mcd/m2 under a 0.06 cd/m2 horizon, a sky-quality-meter
	// reading near 17.9 mag/arcsec2, as measured over Miami. Nearby it barely shows (3 % at
	// 300 m). It shows once the sky is darker than it (after civil twilight).
	const double Night = FMath::SmoothStep(0.0, 1.0, FMath::Clamp((-4.0 - SunPosition.ApparentElevationDeg) / 8.0, 0.0, 1.0));
	const double Glow = SkyGlowNits * Night;
	const double GlowPerKm = Glow > 1.0e-5 ? 0.1 : 0.0;

	if (FOsdsHaze::IsOn())
	{
		const double Drawn = FMath::Max(static_cast<double>(DrawnVisibilityKm), 0.05);
		const double HazeKm = FMath::Max(Drawn, HazeFloorVisibilityKm);
		const double Deck = DeckShare;
		// First layer: under a closed deck all of the haze (the atmosphere's part is off there), else the city's glow. Rain
		// and its haze fill the air up to the cloud; 500 m keeps the deck's shape in sight low over the road (estimate).
		const FOsdsHaze::FAir Air = FOsdsHaze::Air(HazeKm, DrawnHumidity, DrawnOpticalDepth, LatitudeDeg, LongitudeDeg, SunPosition.ApparentElevationDeg);
		const float HazeDensity = FOsdsHaze::FogDensity(Air.SurfacePerKm * Deck);
		const float GlowDensity = static_cast<float>(GlowPerKm * (1.0 - Deck) / 100.0); // as the glow was tuned
		const float First = HazeDensity + GlowDensity;
		HeightFog->SetFogDensity(First);
		HeightFog->SetFogHeightFalloff(First > 0.0f ? (HazeDensity * FOsdsHaze::FogFalloff(500.0) + GlowDensity * (10.0f / 1600.0f)) / First : FOsdsHaze::FogFalloff(500.0));

		// Second layer: the fog a short view reports, or morning mist lying on the lowest ground around.
		const double Fog = FMath::Max(FOsdsDaylightModel::ExtinctionPerKmForVisibility(Drawn) - FOsdsDaylightModel::ExtinctionPerKmForVisibility(HazeKm), 0.0);
		const double Mist = FOsdsHaze::MistPerKm * DrawnMist;
		const double MistShare = Mist > 0.0 ? Mist / (Mist + Fog) : 0.0;
		FExponentialHeightFogData Second;
		Second.FogDensity = FOsdsHaze::FogDensity(Fog + Mist);
		Second.FogHeightFalloff = FOsdsHaze::FogFalloff(FMath::Lerp(GroundFogScaleHeightM, FOsdsHaze::MistHeightM, MistShare));
		MistShareNow = MistShare;
		Second.FogHeightOffset = static_cast<float>(MistShare * (ValleyCm - FogBaseCm));
		HeightFog->SetSecondFogData(Second);

		// The light in it: the deck's at the horizon, so the far scene melts into the sky behind it. The city lights a deck
		// about ten times as bright overhead as a clear sky (Kyba et al. 2011, Berlin): 1.5 times the clear horizon's glow.
		const double DeckNits = FOsdsHaze::OvercastLuminance(FOsdsDaylightModel::HorizontalIlluminanceLux(SunPosition.ApparentElevationDeg, DrawnCloudCover()) + 0.25 * NaturalGroundLuxFromMoon, 0.0);
		HeightFog->SetFogInscatteringColor(FLinearColor(0.97f, 1.0f, 1.04f) * static_cast<float>(DeckNits * Deck)
			+ FLinearColor(1.0f, 0.72f, 0.45f) * static_cast<float>(Glow * FMath::Lerp(1.0, 1.5, Deck)));

		// Volumetric fog costs one to three milliseconds (estimate), so only where it shows: sun or moon through mist, and
		// lamps at night in rain, fog or thick haze. By day under a deck there is nothing for it to shape. It draws this fog
		// only, not the atmosphere's haze, so without a density of its own there is nothing to light. The switch over comes
		// at a whole deck, where both draw nearly the same light (the deck's mean 0.39 of its zenith, its horizon 0.33).
		const double OwnPerKm = Air.SurfacePerKm * Deck + Fog + Mist;
		const bool bLamps = IsSkyDarkForLamps() && OwnPerKm > 0.05 && (DrawnRain > 0.0f || Drawn <= 12.0);
		const bool bBeams = Fog + Mist > 0.05 && Deck < 0.97;
		HeightFog->SetVolumetricFog(bLamps || bBeams);
		HeightFog->SetVolumetricFogDistance(600.0f * 100.0f); // its slices where lamps and trees are; the plain fog goes on behind
		HeightFog->SetVolumetricFogExtinctionScale(1.0f);
		// The boost by eye, not measured (estimate); fog's own small drops need none.
		FOsdsHaze::SetLampScatter(FMath::Lerp(1.0f, 5.0f, DrawnRain * (1.0f - static_cast<float>(FMath::Clamp(Fog, 0.0, 1.0)))));
		ApplyDeck();
		return;
	}
	HeightFog->SetSecondFogDensity(0.0f);
	HeightFog->SetVolumetricFogDistance(3000.0f * 100.0f);
	FOsdsHaze::SetLampScatter(1.0f);
	ApplyDeck();

	// Unreal stores fog density x1000 per unreal unit (cm): density = sigma[1/km] / 100.
	HeightFog->SetFogDensity(static_cast<float>((FogPerKm + GlowPerKm) / 100.0));
	HeightFog->SetFogHeightFalloff(static_cast<float>(10.0 / (FogPerKm > GlowPerKm ? GroundFogScaleHeightM : 1600.0)));
	// Warm: high-pressure sodium and 3000 K LEDs.
	HeightFog->SetFogInscatteringColor(FLinearColor(1.0f, 0.72f, 0.45f) * static_cast<float>(Glow));
	// Volumetric fog (lit by the street lights and the moon) only for real mist: a glow layer alone costs nothing.
	HeightFog->SetVolumetricFog(FogPerKm > 0.0);
	HeightFog->SetVolumetricFogExtinctionScale(1.0f);
}

void AOsdsEnvironment::ApplyClouds()
{
	OSDS_HITCH_SCOPE("sky: clouds");
	if (!Clouds)
	{
		return;
	}
	// Fair-weather cumulus over Florida bases at about 0.8-1.5 km; tops reach several km.
	Clouds->SetLayerBottomAltitude(1.2f);
	Clouds->SetLayerHeight(6.0f);
	if (CloudMaterial)
	{
		// As a closed deck comes up behind them the puffs stop at broken cover, then thin out: a solid volumetric deck is
		// the flat white sky, and the dearest one to draw.
		const float Puffs = FMath::Min(DrawnCloudCover(), FMath::Lerp(1.0f, 0.78f, FMath::Min(DeckShare * 4.0f, 1.0f)));
		CloudMaterial->SetScalarParameterValue(TEXT("Cloud_GlobalCoverage"),
			FMath::Lerp(FOsdsWeather::CloudMaterialCoverage(Puffs), -0.5f, FMath::SmoothStep(0.5f, 1.0f, DeckShare)));
	}
}

bool AOsdsEnvironment::HasDeckSky()
{
	if (!FOsdsHaze::IsOn()) return false;
	// Headless runs draw nothing; a game without the material or the sphere keeps the old sky.
	if (FApp::CanEverRender()) MakeDeck();
	return !FApp::CanEverRender() || DeckDome != nullptr;
}

double AOsdsEnvironment::WantMist() const
{
	return FOsdsHaze::MorningMist(DrawnHumidity, Weather.WindSpeedMs, DrawnCloudCover(), Weather.bRaining || Weather.bSnowing,
		SunPosition.ApparentElevationDeg, SunPosition.AzimuthDeg);
}

float AOsdsEnvironment::DrawnCloudCover() const
{
	return FOsdsHaze::IsOn() ? DrawnCover : Weather.CloudCover;
}

double AOsdsEnvironment::Humidity() const
{
	return Weather.HumidityPct > 0.0f ? Weather.HumidityPct
		: FOsdsHaze::UsualHumidityPct(LatitudeDeg, LongitudeDeg, SunPosition.ApparentElevationDeg);
}

void AOsdsEnvironment::SnapAir()
{
	// The usual humidity and the mist go by the sun of this place and hour, not of the last sky update.
	SunPosition = FOsdsSolarPosition::Sun(LatitudeDeg, LongitudeDeg, UtcTime);
	DrawnCover = Weather.CloudCover;
	DrawnVisibilityKm = FMath::Max(Weather.VisibilityM / 1000.0f, 0.05f);
	DeckShare = FOsdsHaze::IsClosedDeck(Weather) && HasDeckSky() ? 1.0f : 0.0f;
	DrawnHumidity = static_cast<float>(Humidity());
	DrawnOpticalDepth = FMath::Max(Weather.AerosolOpticalDepth, 0.0f);
	DrawnRain = Weather.bRaining ? 1.0f : 0.0f;
	DrawnMist = static_cast<float>(WantMist());
	bAirWaits = true; // the atmosphere gets it too, at the next frame at the latest
}

void AOsdsEnvironment::SettleAir()
{
	SnapAir();
	ApplyAtmosphere();
	ApplyClouds();
	UpdateSky();
}

bool AOsdsEnvironment::EaseAir(float DeltaSeconds)
{
	const float WantDeck = FOsdsHaze::IsClosedDeck(Weather) && HasDeckSky() ? 1.0f : 0.0f;
	const float WantKm = FMath::Max(Weather.VisibilityM / 1000.0f, 0.05f);
	const float WantDepth = FMath::Max(Weather.AerosolOpticalDepth, 0.0f);
	const float WantHumidity = static_cast<float>(Humidity());
	const float WantRain = Weather.bRaining ? 1.0f : 0.0f;
	const float WantMistNow = static_cast<float>(WantMist());
	if (DrawnCover == Weather.CloudCover && DrawnVisibilityKm == WantKm && DeckShare == WantDeck && DrawnRain == WantRain && FMath::Abs(DrawnMist - WantMistNow) < 0.01f
		&& DrawnOpticalDepth == WantDepth && FMath::Abs(DrawnHumidity - WantHumidity) < 0.5f) return false;
	const float Step = DeltaSeconds / 45.0f; // the whole way in 45 s (estimate; real fronts take minutes)
	DrawnCover = FMath::FInterpConstantTo(DrawnCover, Weather.CloudCover, Step, 1.0f);
	DeckShare = FMath::FInterpConstantTo(DeckShare, WantDeck, Step, 1.0f);
	DrawnRain = FMath::FInterpConstantTo(DrawnRain, WantRain, Step, 1.0f);
	DrawnMist = FMath::FInterpConstantTo(DrawnMist, WantMistNow, Step, 1.0f);
	DrawnOpticalDepth = FMath::FInterpConstantTo(DrawnOpticalDepth, WantDepth, Step, 1.0f);
	DrawnHumidity = FMath::FInterpConstantTo(DrawnHumidity, WantHumidity, Step, 100.0f);
	// Even steps to the eye: the view shrinks by a share, not by metres. 0.05 to 40 km in 45 s.
	const float LogNow = FMath::FInterpConstantTo(FMath::Loge(DrawnVisibilityKm), FMath::Loge(WantKm), Step, 6.7f);
	DrawnVisibilityKm = FMath::IsNearlyEqual(LogNow, FMath::Loge(WantKm), 1.0e-4f) ? WantKm : FMath::Exp(LogNow);
	return true;
}

void AOsdsEnvironment::ProbeValley(const FVector& Here, float DeltaSeconds)
{
	SecondsSinceProbe += DeltaSeconds;
	if (SecondsSinceProbe < 0.25f) return;
	SecondsSinceProbe = 0.0f;
	// Under the viewer, then eight points at 300 m and eight at 800 m (estimate: a valley floor's reach).
	constexpr int32 Points = 17;
	FVector At = Here;
	if (ValleyProbe > 0)
	{
		const double Angle = UE_DOUBLE_PI / 4.0 * (ValleyProbe - 1);
		const double Reach = ValleyProbe <= 8 ? 30000.0 : 80000.0;
		At += FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0.0) * Reach;
	}
	double Z = 0.0;
	for (TActorIterator<AOsdsWorldStreamer> It(GetWorld()); It; ++It)
	{
		if (It->SurfaceHeightAt(At, Z)) ValleyNextCm = FMath::Min(ValleyNextCm, Z);
		break;
	}
	if (++ValleyProbe < Points) return;
	ValleyProbe = 0;
	// Not deeper than 150 m below: mist down there is out of the way of this drive.
	if (ValleyNextCm < TNumericLimits<double>::Max()) ValleyWantCm = FMath::Max(ValleyNextCm, Here.Z - 15000.0);
	ValleyNextCm = TNumericLimits<double>::Max();
}

void AOsdsEnvironment::TickAir(float DeltaSeconds)
{
	const int32 Haze = FOsdsHaze::IsOn() ? 1 : 0;
	const bool bSwitched = Haze != HazeWas;
	if (bSwitched)
	{
		HazeWas = Haze;
		SnapAir();
		if (!Haze && HeightFog) HeightFog->SetRelativeLocation(FVector::ZeroVector);
	}
	const bool bChanged = Haze && EaseAir(DeltaSeconds);
	bAirWaits |= bChanged || bSwitched;
	SecondsSinceAir += DeltaSeconds;
	// Twice a second while it changes (steps of about one percent), and once more at the end.
	if (bAirWaits && (bSwitched || !bChanged || SecondsSinceAir >= 0.5f))
	{
		SecondsSinceAir = 0.0f;
		bAirWaits = false;
		ApplyAtmosphere();
		ApplyClouds();
		UpdateSky();
	}
	if (!Haze) return;

	const APlayerController* Controller = GetWorld()->GetFirstPlayerController();
	const APlayerCameraManager* View = Controller && Controller->IsLocalController() ? Controller->PlayerCameraManager.Get() : nullptr;
	if (!View) return;
	const FVector Eye = View->GetCameraLocation();
	// From the car, not the camera: the air must not follow a high camera up.
	const APawn* Pawn = Controller->GetPawn();
	const FVector Here = Pawn ? Pawn->GetActorLocation() : Eye;
	if (!bAirHasGround)
	{
		// No ground read yet, or none to read here: the mist lies where the car stands.
		bAirHasGround = true;
		FogBaseCm = ValleyCm = ValleyWantCm = Here.Z;
	}
	ProbeValley(Here, DeltaSeconds);
	// The weather's view is the view where the player is, on a pass as by the sea: the haze's base follows, slowly.
	auto Follow = [DeltaSeconds](double& Now, double Want, double Seconds)
	{
		Now = FMath::Abs(Want - Now) > 50000.0 ? Want : Now + (Want - Now) * (1.0 - FMath::Exp(-DeltaSeconds / Seconds));
	};
	Follow(FogBaseCm, Here.Z, 15.0);
	Follow(ValleyCm, ValleyWantCm, 8.0);
	// Never over the car: 100 m under the mist's floor the fog would be thirty times as thick.
	ValleyCm = FMath::Min(ValleyCm, Here.Z);
	const float MistOffset = static_cast<float>(MistShareNow * (ValleyCm - FogBaseCm));
	if (HeightFog && (FMath::Abs(HeightFog->GetRelativeLocation().Z - FogBaseCm) > 200.0
		|| FMath::Abs(HeightFog->SecondFogData.FogHeightOffset - MistOffset) > 50.0f))
	{
		HeightFog->SetRelativeLocation(FVector(0.0, 0.0, FogBaseCm));
		HeightFog->SetSecondFogHeightOffset(MistOffset); // mist stays on its ground
	}
	if (DeckDome && DeckDome->IsVisible())
	{
		if (FVector::DistSquared(DeckDome->GetComponentLocation(), Eye) > FMath::Square(100000.0)) DeckDome->SetWorldLocation(Eye);
		// Clouds move with the wind aloft: about twice the wind at 10 m (estimate), at least 3 m/s.
		const double Downwind = FMath::DegreesToRadians(Weather.WindFromDeg + NorthYawDeg + 180.0);
		const double KmS = 0.001 * FMath::Clamp(2.0 * Weather.WindSpeedMs, 3.0, 40.0);
		DeckDriftKm -= FVector2D(FMath::Sin(Downwind), -FMath::Cos(Downwind)) * (KmS * DeltaSeconds);
		if (DeckMaterial) DeckMaterial->SetVectorParameterValue(TEXT("Drift"), FLinearColor(static_cast<float>(DeckDriftKm.X), static_cast<float>(DeckDriftKm.Y), 0.0f));
	}
}

void AOsdsEnvironment::MakeDeck()
{
	if (DeckDome || IsTemplate()) return;
	UStaticMesh* Sphere = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Sphere.Sphere"));
	UMaterialInterface* Material = OsdsOvercast::GetMaterial();
	if (Sphere && Material)
	{
		DeckMaterial = UMaterialInstanceDynamic::Create(Material, this);
		DeckDome = NewObject<UStaticMeshComponent>(this, TEXT("OvercastSky"));
		DeckDome->SetStaticMesh(Sphere);
		DeckDome->SetMaterial(0, DeckMaterial);
		DeckDome->SetupAttachment(Root);
		DeckDome->SetMobility(EComponentMobility::Movable);
		DeckDome->SetCollisionEnabled(ECollisionEnabled::NoCollision);
		DeckDome->SetCastShadow(false);
		DeckDome->SetVisibleInRayTracing(false);
		DeckDome->bAffectDistanceFieldLighting = false;
		DeckDome->bAffectDynamicIndirectLighting = false;
		DeckDome->SetCanEverAffectNavigation(false);
		// 200 km out, behind all land the game draws (80 km): the material reads only the direction.
		DeckDome->SetWorldScale3D(FVector(400000.0));
		DeckDome->SetVisibility(false);
		DeckDome->RegisterComponent();
	}
}

void AOsdsEnvironment::ApplyDeck()
{
	const bool bDeck = DeckShare > 0.0f && FOsdsHaze::IsOn();
	// The puffs are gone behind a whole deck; neither they nor their shadow map cost anything then.
	if (Clouds) Clouds->SetVisibility(!(bDeck && DeckShare >= 1.0f));
	if (!DeckDome) return;
	DeckDome->SetVisibility(bDeck);
	if (!bDeck || !DeckMaterial) return;
	const double Lux = FOsdsDaylightModel::HorizontalIlluminanceLux(SunPosition.ApparentElevationDeg, DrawnCloudCover()) + 0.25 * NaturalGroundLuxFromMoon;
	const double Night = FMath::SmoothStep(0.0, 1.0, FMath::Clamp((-4.0 - SunPosition.ApparentElevationDeg) / 8.0, 0.0, 1.0));
	DeckMaterial->SetScalarParameterValue(TEXT("Zenith"), static_cast<float>(FOsdsHaze::OvercastLuminance(Lux, 90.0)));
	DeckMaterial->SetScalarParameterValue(TEXT("Share"), FMath::SmoothStep(0.0f, 1.0f, DeckShare));
	DeckMaterial->SetScalarParameterValue(TEXT("Scud"), DrawnRain);
	DeckMaterial->SetVectorParameterValue(TEXT("Glow"), FLinearColor(1.0f, 0.72f, 0.45f) * static_cast<float>(1.5 * SkyGlowNits * Night));
}

void AOsdsEnvironment::SetLookParameter(FName Name, float Value)
{
	if (Name == TEXT("AerosolScaleHeightKm") || Name == TEXT("AerosolAlbedo") || Name == TEXT("Saturation") || Name == TEXT("ExposureCompensation")
		|| Name == TEXT("OpenStops") || Name == TEXT("DaylightOpenStops") || Name == TEXT("LowPercent") || Name == TEXT("HighlightContrast") || Name == TEXT("DriverLowPercent") || Name == TEXT("DriverDaylightOpenStops") || Name == TEXT("CloseStops") || Name == TEXT("MultiScattering") || Name == TEXT("MieAnisotropy") || Name == TEXT("WhiteBalanceK")
		|| Name == TEXT("DriverNightOpenStops") || Name == TEXT("LowSunOpenStops") || Name == TEXT("LowSunHighlightContrast"))
	{
		if (Name == TEXT("AerosolScaleHeightKm")) { AerosolScaleHeightKm = Value; }
		if (Name == TEXT("AerosolAlbedo")) { AerosolSingleScatteringAlbedo = Value; }
		if (Name == TEXT("ExposureCompensation")) { ExposureCompensation = Value; }
		if (Name == TEXT("OpenStops")) { ExposureOpenStops = Value; }
		if (Name == TEXT("DaylightOpenStops")) { DaylightOpenStops = Value; }
		if (Name == TEXT("LowPercent")) { ExposureLowPercent = Value; }
		if (Name == TEXT("DriverDaylightOpenStops")) { DriverDaylightOpenStops = Value; }
		if (Name == TEXT("CloseStops")) { ExposureCloseStops = Value; }
		if (Name == TEXT("WhiteBalanceK")) { WhiteBalanceK = Value; }
		if (Name == TEXT("HighlightContrast")) { HighlightContrast = Value; }
		if (Name == TEXT("DriverLowPercent")) { DriverLowPercent = Value; }
		if (Name == TEXT("DriverNightOpenStops")) { DriverNightOpenStops = Value; }
		if (Name == TEXT("LowSunOpenStops")) { LowSunOpenStops = Value; }
		if (Name == TEXT("LowSunHighlightContrast")) { LowSunHighlightContrast = Value; }
		ApplyAtmosphere();
		ApplyExposure();
		if (Name == TEXT("MultiScattering") && Atmosphere) { Atmosphere->SetMultiScatteringFactor(Value); }
		if (Name == TEXT("MieAnisotropy") && Atmosphere) { Atmosphere->SetMieAnisotropy(Value); }
		if (Name == TEXT("Saturation"))
		{
			CameraSaturation = Value;
			ApplyExposure();
		}
	}
	else if (Clouds && Name == TEXT("LayerBottomKm"))
	{
		Clouds->SetLayerBottomAltitude(Value);
	}
	else if (Clouds && Name == TEXT("LayerHeightKm"))
	{
		Clouds->SetLayerHeight(Value);
	}
	else if (CloudMaterial)
	{
		CloudMaterial->SetScalarParameterValue(Name, Value);
	}
}

void AOsdsEnvironment::UpdateSky()
{
	// The sky light redraws itself on the graphics card (real-time capture): that part shows as the card's time, not here.
	OSDS_HITCH_SCOPE("sky: sun, moon, fog and exposure");
	SunPosition = FOsdsSolarPosition::Sun(LatitudeDeg, LongitudeDeg, UtcTime);
	MoonPosition = FOsdsSolarPosition::Moon(LatitudeDeg, LongitudeDeg, UtcTime);
	SunDirection = FOsdsSolarPosition::ToWorldDirection(SunPosition.AzimuthDeg, SunPosition.ApparentElevationDeg, NorthYawDeg);
	MoonDirection = FOsdsSolarPosition::ToWorldDirection(MoonPosition.AzimuthDeg, MoonPosition.ApparentElevationDeg, NorthYawDeg);

	const double MoonLux = FOsdsDaylightModel::MoonIlluminanceLux(MoonPosition.PhaseAngleDeg, MoonPosition.Distance);
	// No beam comes through a closed deck: its sky gives all the light. A trace stays, so the light is not rebuilt (and
	// the atmosphere keeps its sun).
	const double Beam = FMath::Max(1.0 - DeckShare, 0.003);
	const bool bSunUp = SunPosition.ApparentElevationDeg > -1.0;
	const bool bMoonUp = MoonPosition.ApparentElevationDeg > -1.0;

	if (Sun)
	{
		// Turning a directional light throws away every cached virtual shadow map page it owns (a full shadow
		// re-render, a hitch each sky update). The sun moves 0.25 degrees a minute, so it is re-aimed only once it
		// is 0.1 degrees off (about every 25 s at normal speed); a fast clock or a time jump still moves it at once.
		ReaimLight(Sun, LightRotationToward(SunDirection));
		Sun->SetIntensity(static_cast<float>(FOsdsDaylightModel::ExtraterrestrialSunLux(SunPosition.Distance) * Beam));
		// Below the horizon the sun still lights the upper atmosphere (twilight), but casts no shadows.
		Sun->SetCastShadows(bSunUp && DeckShare < 0.97f);
		Sun->SetVisibility(SunPosition.ApparentElevationDeg > -18.0);
	}
	if (MoonLight)
	{
		ReaimLight(MoonLight, LightRotationToward(MoonDirection));
		MoonLight->SetIntensity(static_cast<float>(MoonLux * Beam));
		// Only one directional light pays for virtual shadow maps: the moon once the sun has set.
		MoonLight->SetCastShadows(!bSunUp && bMoonUp && DeckShare < 0.97f);
		MoonLight->SetVisibility(bMoonUp && SunPosition.ApparentElevationDeg < 10.0);
	}

	NaturalGroundLuxFromMoon = bMoonUp ? MoonLux * FMath::Max(FMath::Sin(FMath::DegreesToRadians(MoonPosition.ApparentElevationDeg)), 0.0) : 0.0;
	ApplyFog();
	// The daylight model adds this term to the sky's illuminance: moonlight and any artificial light.
	ReferenceEV100 = static_cast<float>(FOsdsDaylightModel::ReferenceEV100(SunPosition.ApparentElevationDeg, DrawnCloudCover(),
		NaturalGroundLuxFromMoon + ArtificialLux));
	ApplyExposure();
}

bool AOsdsEnvironment::IsSkyDarkForLamps() const
{
	return FOsdsDaylightModel::ReferenceEV100(SunPosition.ApparentElevationDeg, DrawnCloudCover(), NaturalGroundLuxFromMoon) < 6.0;
}

double AOsdsEnvironment::GetNaturalGroundIlluminanceLux() const
{
	return FOsdsDaylightModel::HorizontalIlluminanceLux(SunPosition.ApparentElevationDeg, DrawnCloudCover())
		+ NaturalGroundLuxFromMoon;
}

void AOsdsEnvironment::SetArtificialIlluminanceLux(double Lux)
{
	Lux = FMath::Max(Lux, 0.0);
	// Only a real change re-meters (lamps switching), not float noise.
	if (FMath::Abs(Lux - ArtificialLux) <= 0.05 * FMath::Max(Lux, ArtificialLux) + 1.0e-3)
	{
		return;
	}
	ArtificialLux = Lux;
	ReferenceEV100 = static_cast<float>(FOsdsDaylightModel::ReferenceEV100(SunPosition.ApparentElevationDeg, DrawnCloudCover(),
		NaturalGroundLuxFromMoon + ArtificialLux));
	ApplyExposure();
}

// Motion blur strength: 1 = the 2.x look (MotionBlurAmount 0.15, the default; the Owner asked for it back), 0 = off (it smeared near objects at 28 mph, #99).
static TAutoConsoleVariable<float> CVarMotionBlurScale(
	TEXT("osds.MotionBlur.Scale"), 1.0f,
	TEXT("Motion blur strength, 0 to 2: 1 = the 2.x look, the default; 0 = off; Options #68 will expose it."),
	ECVF_Default);

// Shadow detail (Owner, 2026-12-01: "darks are way too dark"); a cvar so one game can A/B it
// (-OsdsDriveAB) and a later brightness setting (#68) has a hook. 0.7 since 2026-12-06 with
// HighlightContrast 0.8: 0.55 lifted shade toward mid grey and read flat next to photographs
// (realism sweeps in lab/look/README.md); shade stays readable because the meter is unchanged.
static TAutoConsoleVariable<float> CVarShadowContrast(
	TEXT("osds.Look.ShadowContrast"), 0.7f,
	TEXT("Local exposure shadow contrast in clear daylight, 0.2 to 1 (lower lifts shadows). Read at the next sky update."), ECVF_Default);

// The film curve (4.0). The engine's default curve crushes shade: three stops under a grey card it draws 19 of 255,
// where the curve Polyphony Digital published for Gran Turismo 7 (SIGGRAPH 2025, "Driving Toward Reality"; SDR, 250 nit
// paper white) draws 29, so woods and the shade under cars went black beside a pale road. These are the engine's own
// curve parameters fitted to that published shape (least squares over 13 stops, 0.18 grey held; black clip 0), so it
// costs nothing: the engine folds the curve into the table it builds every frame anyway.
static TAutoConsoleVariable<float> CVarFilmCurve(
	TEXT("osds.Look.FilmCurve"), 1.0f,
	TEXT("1: the photographic tone curve with open shade. 0: the engine's default curve. Between: a mix."), ECVF_Default);

// MegaLights (production ready in UE 5.8): every lamp at night casts shadows for one fixed cost. It needs ray tracing.
static TAutoConsoleVariable<int32> CVarNightMega(
	TEXT("osds.Look.MegaLights"), 1,
	TEXT("1: at night street lamps and headlights are drawn together with MegaLights, all with shadows (ray tracing presets only). 0: off."), ECVF_Default);

static TAutoConsoleVariable<float> CVarSkyLeak(
	TEXT("osds.Look.SkyLeak"), 0.2f,
	TEXT("Share of the sky's light that reaches closed shade (0 to 0.3). Read at the next sky update."), ECVF_Default);

// The driver's seat in daylight, in stops over the outside views: the photoreal edits of five seat frames
// (2026-12-15) sat about a stop brighter in the road, walls and sky.
static TAutoConsoleVariable<float> CVarSeatStops(
	TEXT("osds.Look.SeatStops"), 0.2f,
	TEXT("Exposure added in the driver's seat by day, in stops, -1 to 1.5. Read at the next sky update."), ECVF_Default);

// The place's colour look (data/look/looks.json): 1 = as fitted, 0 = off (neutral camera).
static TAutoConsoleVariable<float> CVarLookGrade(
	TEXT("osds.Look.Grade"), 1.0f,
	TEXT("Strength of the place's colour look, 0 (neutral) to 1 (as fitted from photographs). Read at the next sky update."), ECVF_Default);

// The camera-look pass (lab/look/illusion-pass.md): effects a real camera adds and the eye reads as
// "photographed", each nearly free. osds.Look.Cine scales the whole pass, 0 = off (the look before
// it). The parts below are the strengths at Cine 1, so one game can A/B each part (-OsdsDriveAB).
static TAutoConsoleVariable<float> CVarCine(
	TEXT("osds.Look.Cine"), 0.0f,
	TEXT("Camera-look pass strength, 0 (off) to 1: grain, depth of field, warm highlights, sun rays, far haze, lens falloff. Read at the next sky update."), ECVF_Default);
static TAutoConsoleVariable<float> CVarCineGrain(
	TEXT("osds.Look.Cine.Grain"), 0.2f, TEXT("Film grain intensity at Cine 1."), ECVF_Default);
static TAutoConsoleVariable<float> CVarCineDofFstop(
	TEXT("osds.Look.Cine.DofFstop"), 2.8f, TEXT("Depth of field f-number at Cine 1 (chase views only); 0 = no depth of field."), ECVF_Default);
static TAutoConsoleVariable<float> CVarCineDofSensorMm(
	TEXT("osds.Look.Cine.DofSensorMm"), 100.0f,
	TEXT("Sensor width for the depth of field, mm. A 90 degree view on a 36 mm sensor is an 18 mm lens, which blurs almost nothing past 8 m; a wider sensor at the same view softens the far scene (an illusion, estimate)."), ECVF_Default);
static TAutoConsoleVariable<float> CVarCineFocusM(
	TEXT("osds.Look.Cine.FocusM"), 7.0f, TEXT("Focus distance in metres for the chase views (about the camera to the car)."), ECVF_Default);
static TAutoConsoleVariable<float> CVarCineWarm(
	TEXT("osds.Look.Cine.Warm"), 1.0f, TEXT("Warm highlights and cool shadows in daylight at Cine 1, 0 to 2 (a print film's split tone)."), ECVF_Default);
static TAutoConsoleVariable<float> CVarCineRays(
	TEXT("osds.Look.Cine.Rays"), 1.0f, TEXT("Sun rays (light shaft bloom) at Cine 1, 0 to 2."), ECVF_Default);
static TAutoConsoleVariable<float> CVarCineHaze(
	TEXT("osds.Look.Cine.Haze"), 1.6f, TEXT("Aerial perspective distance scale at Cine 1 (1 = physical): more haze over the far scene."), ECVF_Default);
static TAutoConsoleVariable<float> CVarCineBloom(
	TEXT("osds.Look.Cine.Bloom"), 0.5f, TEXT("Bloom intensity at Cine 1 (the base look is 0.25)."), ECVF_Default);
static TAutoConsoleVariable<float> CVarCineVignette(
	TEXT("osds.Look.Cine.Vignette"), 0.3f, TEXT("Vignette at Cine 1 (the base look is 0.15)."), ECVF_Default);

void AOsdsEnvironment::ApplyCameraLook(float Day)
{
	FPostProcessSettings& S = Camera->Settings;
	const float Cine = FMath::Clamp(CVarCine.GetValueOnGameThread(), 0.0f, 1.0f);

	S.bOverride_BloomIntensity = true;
	S.BloomIntensity = FMath::Lerp(0.25f, FMath::Max(CVarCineBloom.GetValueOnGameThread(), 0.0f), Cine);
	S.bOverride_VignetteIntensity = true;
	S.VignetteIntensity = FMath::Lerp(0.15f, FMath::Clamp(CVarCineVignette.GetValueOnGameThread(), 0.0f, 1.0f), Cine);

	// Grain: the engine adds it in the tone-mapping pass it runs anyway.
	S.bOverride_FilmGrainIntensity = true;
	S.FilmGrainIntensity = Cine * FMath::Clamp(CVarCineGrain.GetValueOnGameThread(), 0.0f, 1.0f);

	// Depth of field: chase views only (the driver's eye focuses where it looks).
	const float Fstop = CVarCineDofFstop.GetValueOnGameThread();
	const bool bDof = Cine > 0.0f && Fstop > 0.0f && !bDriverView;
	S.bOverride_DepthOfFieldFstop = true;
	S.bOverride_DepthOfFieldFocalDistance = true;
	S.bOverride_DepthOfFieldSensorWidth = true;
	S.bOverride_DepthOfFieldMinFstop = true;
	// Focal distance 0 turns the engine's depth of field off.
	S.DepthOfFieldFocalDistance = bDof ? FMath::Max(CVarCineFocusM.GetValueOnGameThread(), 0.5f) * 100.0f : 0.0f;
	// A smaller aperture as the strength goes down: f/32 is near sharp.
	S.DepthOfFieldFstop = bDof ? FMath::Lerp(32.0f, FMath::Max(Fstop, 0.7f), Cine) : 4.0f;
	S.DepthOfFieldMinFstop = 0.7f;
	S.DepthOfFieldSensorWidth = FMath::Clamp(CVarCineDofSensorMm.GetValueOnGameThread(), 10.0f, 300.0f);

	// Split tone in daylight: warm highlights, slightly cool shadows, folded into the LUT the engine builds anyway.
	const float Warm = Cine * Day * FMath::Clamp(CVarCineWarm.GetValueOnGameThread(), 0.0f, 2.0f);
	S.bOverride_ColorGainHighlights = true;
	S.ColorGainHighlights = FVector4(1.0 + 0.05 * Warm, 1.0 + 0.01 * Warm, 1.0 - 0.06 * Warm, 1.0);
	S.bOverride_ColorGainShadows = true;
	// Shade is lit by the blue sky, and a camera set for the sun draws it bluer than the eye sees it: neutral gain and
	// a fifth less colour there (estimate, by eye on the Tail of the Dragon).
	S.ColorGainShadows = FVector4(1.0 + 0.02 * Warm, 1.0, 1.0 - 0.04 * Warm, 1.0);
	S.bOverride_ColorSaturationShadows = true;
	S.ColorSaturationShadows = FVector4(1.0, 1.0, 1.0, 1.0 - 0.2 * Day);

	// Sun rays through palms and gaps: the light shaft bloom pass (one small screen-space pass).
	if (Sun)
	{
		// osds.Look.Haze gives a low sun its rays through trees and gaps; the engine draws them only toward the sun. A closing
		// deck dims them by itself (they are made from the bright sky); the switch goes with the sun's shadows, one rebuild.
		const float HazeRays = FOsdsHaze::IsOn() ? FOsdsHaze::RayStrength(SunPosition.ApparentElevationDeg, DrawnHumidity, DeckShare < 0.97f ? 0.0 : 1.0) / 0.12f : 0.0f;
		const float Rays = FMath::Max(Cine * FMath::Clamp(CVarCineRays.GetValueOnGameThread(), 0.0f, 2.0f), HazeRays);
		const bool bRays = Rays > 0.0f;
		if (bRays != static_cast<bool>(Sun->bEnableLightShaftBloom) || !FMath::IsNearlyEqual(Sun->BloomScale, 0.12f * Rays))
		{
			Sun->bEnableLightShaftBloom = bRays;
			Sun->BloomScale = 0.12f * Rays;
			Sun->BloomThreshold = 4.0f;
			Sun->BloomTint = FColor(255, 226, 180);
			Sun->MarkRenderStateDirty();
		}
	}
	// Far haze: the aerial perspective drawn over a longer distance, so far towers and palms fade.
	if (Atmosphere)
	{
		Atmosphere->SetAerialPespectiveViewDistanceScale(FMath::Lerp(1.0f, FMath::Clamp(CVarCineHaze.GetValueOnGameThread(), 0.5f, 4.0f), Cine));
	}
}

void AOsdsEnvironment::ApplyExposure()
{
	if (!Camera)
	{
		return;
	}
	FPostProcessSettings& S = Camera->Settings;

	// A photographer's camera: histogram metering, but only within a band around what a
	// meter reads off a grey card under this sky, so tunnels open up a little and the
	// sky never drags the street into darkness.
	S.bOverride_AutoExposureMethod = true;
	S.AutoExposureMethod = AEM_Histogram;
	S.bOverride_AutoExposureMinBrightness = true;
	const float Target = static_cast<float>(FOsdsDaylightModel::DisplayEV100(ReferenceEV100));
	// Daylight may use its own limit (DaylightOpenStops, a look knob). 1.5 EV made the sunlit
	// Miata dash black again under trees but dropped the Tail of the Dragon realism score 45.8 ->
	// 37.3 (the reference photo is exposed for the forest), so it was 3 EV.
	// 1.9 EV since 4.0 (by eye, estimate): at 3 the sunlit patches of a shaded road went pure white.
	const float Day0 = FMath::SmoothStep(8.f, 11.f, static_cast<float>(ReferenceEV100));
	// A low sun: the sunlit patches stand far over the shade the meter reads, so outside views open less.
	const float LowSun = Day0 * (1.f - FMath::SmoothStep(15.f, 40.f, static_cast<float>(SunPosition.ApparentElevationDeg)));
	const float OutsideDay = FMath::Lerp(DaylightOpenStops, FMath::Min(DaylightOpenStops, LowSunOpenStops), LowSun);
	const float NightOpen = bDriverView ? FMath::Min(ExposureOpenStops, DriverNightOpenStops) : ExposureOpenStops;
	const float ByDay = FMath::Min(ExposureOpenStops, bDriverView ? DriverDaylightOpenStops : OutsideDay);
	// Under a closed deck wet dark streets opened the camera until the sky burned out (250 of 255, Chicago and the
	// Dragon, 2026-12-23). 0.7 stops, with the highlight contrast below, put the deck at about 180 of 255 at the horizon
	// and 226 overhead by the film curve (worked out, not yet seen).
	const float DayOpen = FMath::Lerp(NightOpen, FMath::Lerp(ByDay, FMath::Min(ByDay, 0.7f), DeckShare), Day0);
	S.AutoExposureMinBrightness = Target - DayOpen;
	S.bOverride_AutoExposureMaxBrightness = true;
	// From the seat or hood in sunlight the dark car fills the lower frame and the meter opens up: the
	// band's top was half a stop over the grey card (ExposureCloseStops), so a sunlit dry hill was
	// always at least that bright (the Owner's Laguna Seca frames, 2026-12-12: "too bright"). There the
	// band ends at the grey card itself, or osds.Look.SeatCloseStops over it (#286: facing the sun the road goes white).
	S.AutoExposureMaxBrightness = Target + OsdsSeatExposure::TopStops(ExposureCloseStops, bDriverView, Day0, OsdsSeatExposure::SeatCloseStops());
	S.bOverride_AutoExposureBias = true;
	const float Day = FMath::SmoothStep(8.f, 11.f, static_cast<float>(ReferenceEV100));
	S.AutoExposureBias = OsdsSeatExposure::Bias(ExposureCompensation, DaylightCompensation, bDriverView, Day, CVarSeatStops.GetValueOnGameThread(), OsdsSeatExposure::IsSeatBiasZero());
	S.bOverride_AutoExposureSpeedUp = true;
	// From the seat the eye adapts over seconds; at 2 / 1 EV/s the cabin flipped grey to near
	// black within half a second where a tree or building shadow crossed the road (blind review).
	S.AutoExposureSpeedUp = bDriverView ? 0.8f : 2.0f;
	S.bOverride_AutoExposureSpeedDown = true;
	S.AutoExposureSpeedDown = bDriverView ? 0.5f : 1.0f;
	S.bOverride_AutoExposureLowPercent = true;
	S.AutoExposureLowPercent = bDriverView ? FMath::Lerp(ExposureLowPercent, DriverLowPercent, Day) : ExposureLowPercent;
	S.bOverride_AutoExposureHighPercent = true;
	S.AutoExposureHighPercent = 90.0f;
	// Meter through the windscreen (3.2 item 1): from the seat or hood the car's dark dash and bonnet
	// fill the lower third of the frame, and a meter that reads them opens up and washes out the road
	// and the hills. A driver's eye adapts to what is out there, so the meter reads only the upper
	// frame (white above 55 % of the height, fading to black by 68 %; estimate from the Miata seat and
	// hood frames). Elsewhere the whole frame meters.
	if (bDriverView && !WindscreenMeterMask)
	{
		const int32 N = 64;
		WindscreenMeterMask = UTexture2D::CreateTransient(N, N, PF_B8G8R8A8);
		if (WindscreenMeterMask)
		{
			WindscreenMeterMask->SRGB = false;
			FTexture2DMipMap& Mip = WindscreenMeterMask->GetPlatformData()->Mips[0];
			FColor* Px = static_cast<FColor*>(Mip.BulkData.Lock(LOCK_READ_WRITE));
			for (int32 Y = 0; Y < N; ++Y)
			{
				const float V = (Y + 0.5f) / N;
				const uint8 W = static_cast<uint8>(255.f * (1.f - FMath::SmoothStep(0.55f, 0.68f, V)));
				for (int32 X = 0; X < N; ++X) Px[Y * N + X] = FColor(W, W, W, 255);
			}
			Mip.BulkData.Unlock();
			WindscreenMeterMask->UpdateResource();
		}
	}
	S.bOverride_AutoExposureMeterMask = bDriverView && WindscreenMeterMask;
	S.AutoExposureMeterMask = bDriverView ? WindscreenMeterMask.Get() : nullptr;
	S.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	S.AutoExposureApplyPhysicalCameraExposure = false;

	// White balance as a camera sets it: sunlight through the atmosphere is warm, and left at the
	// engine's 6500 K it drew neutral asphalt tan (game road sRGB red minus blue about +30 against
	// -5..+10 in the realism photographs, 2026-12-01).
	S.bOverride_WhiteTemp = true;
	S.WhiteTemp = WhiteBalanceK > 0.0f ? WhiteBalanceK
		: static_cast<float>(FOsdsDaylightModel::CameraWhiteBalanceK(SunPosition.ApparentElevationDeg, DrawnCloudCover()));

	// Local exposure: in sun it lifts shadows and holds highlights as a phone camera's HDR does
	// (the ini's highlights 0.55; shadows 0.55 since 2026-12-01, was the ini's 0.7: the Ocean Drive
	// cockpit went from 29 % to 9 % of pixels under luma 16, highlights unchanged; a lower
	// tone-curve toe washed it out and Fusion local exposure drew it darker). Under a full
	// overcast the scene's range is already small, and the same lift flattened it (2.1 owner
	// screenshot, Miami Beach: flat, clay-like): ease both toward neutral as the cloud closes
	// (lighting review 2026-11-17).
	const float Overcast = FMath::SmoothStep(0.5f, 1.0f, DrawnCloudCover());
	// Leaves pass 5 to 10 % of the daylight and scatter more between the crowns (visible leaf transmittance, USGS
	// Spectral Library; the share here is an estimate). The crowns' cards block all of it, so a forest road's
	// shade was black: let that much sky through.
	S.bOverride_LumenSkylightLeaking = true;
	S.LumenSkylightLeaking = FMath::Clamp(CVarSkyLeak.GetValueOnGameThread(), 0.0f, 0.3f);
	// What leaves pass is green and yellow; they keep the blue (same source; the ratio is an estimate).
	S.bOverride_LumenSkylightLeakingTint = true;
	S.LumenSkylightLeakingTint = FLinearColor(1.15f, 1.1f, 0.5f);
	S.bOverride_LocalExposureShadowContrastScale = true;
	// The stronger lift is a daylight change: night keeps 0.7.
	const float ClearShadows = FMath::Lerp(0.7f, FMath::Clamp(CVarShadowContrast.GetValueOnGameThread(), 0.2f, 1.0f), Day);
	S.LocalExposureShadowContrastScale = FMath::Lerp(ClearShadows, 0.95f, Overcast);
	S.bOverride_LocalExposureHighlightContrastScale = true;
	const float Highlights = FMath::Lerp(HighlightContrast, FMath::Min(HighlightContrast, LowSunHighlightContrast), LowSun);
	S.LocalExposureHighlightContrastScale = FMath::Lerp(FMath::Clamp(Highlights, 0.3f, 1.0f), FMath::Lerp(0.9f, 0.6f, DeckShare * Day), Overcast);

	// Lens: no game-style flares or heavy vignette; a modern camera corrects most falloff.
	S.bOverride_LensFlareIntensity = true;
	S.LensFlareIntensity = 0.0f;
	// Vignette and bloom: ApplyCameraLook (0.15 and 0.25 with the camera-look pass off).
	S.bOverride_SceneFringeIntensity = true;
	S.SceneFringeIntensity = 0.0f;
	// Motion blur as a camera at the real frame rate sees it (a 180 degree shutter), short and
	// light: the engine default treats every frame as a 30 fps frame, so at 60 fps the world
	// smeared twice as long as a camera would show, and at speed it read as a fuzzy picture. Halved
	// again after a fast Tail of the Dragon recording: in the cabin view each bend smeared the
	// whole world, which the eye (it holds its gaze while the head turns) does not see.
	S.bOverride_MotionBlurTargetFPS = true;
	S.MotionBlurTargetFPS = 0;
	S.bOverride_MotionBlurAmount = true;
	S.MotionBlurAmount = 0.15f * FMath::Clamp(CVarMotionBlurScale.GetValueOnGameThread(), 0.0f, 2.0f);
	S.bOverride_MotionBlurMax = true;
	S.MotionBlurMax = 1.0f;

	// Mesopic and scotopic vision: colour fades as the light goes (rods take over below
	// about 3 cd/m2). Full colour down to reference EV 6 (deep civil twilight), a third of it
	// by EV -2 (moonlight).
	const float Night = FMath::SmoothStep(0.0f, 1.0f, FMath::Clamp((6.0f - ReferenceEV100) / 8.0f, 0.0f, 1.0f));
	// The place's colour look (FOsdsColourLook), fitted from daylight photographs: full in daylight,
	// gone by night (the eye's night vision is above). The engine folds saturation, contrast and gain
	// into the tone-mapping LUT it builds every frame anyway, so the look costs no per-pixel work.
	const FOsdsColourLook Look = ColourLook.Scaled(FMath::Clamp(CVarLookGrade.GetValueOnGameThread(), 0.0f, 1.0f) * Day);
	S.bOverride_ColorSaturation = true;
	const float Saturation = CameraSaturation * FMath::Lerp(1.0f, 0.35f, Night) * Look.Saturation;
	S.ColorSaturation = FVector4(1.0, 1.0, 1.0, Saturation);
	S.bOverride_ColorContrast = true;
	S.ColorContrast = FVector4(1.0, 1.0, 1.0, Look.Contrast);
	S.bOverride_ColorGain = true;
	S.ColorGain = FVector4(Look.Gain.R, Look.Gain.G, Look.Gain.B, 1.0);

	const float Film = FMath::Clamp(CVarFilmCurve.GetValueOnGameThread(), 0.0f, 1.0f);
	S.bOverride_FilmSlope = S.bOverride_FilmToe = S.bOverride_FilmShoulder = S.bOverride_FilmBlackClip = S.bOverride_FilmWhiteClip = true;
	S.FilmSlope = FMath::Lerp(0.88f, 1.24f, Film);
	S.FilmToe = FMath::Lerp(0.55f, 0.20f, Film);
	S.FilmShoulder = FMath::Lerp(0.26f, 0.46f, Film);
	S.FilmBlackClip = 0.0f;
	S.FilmWhiteClip = 0.04f;

	static const IConsoleVariable* HardwareLumen = IConsoleManager::Get().FindConsoleVariable(TEXT("r.Lumen.HardwareRayTracing"));
	S.bOverride_bMegaLights = true;
	S.bMegaLights = CVarNightMega.GetValueOnGameThread() != 0 && IsSkyDarkForLamps() && HardwareLumen && HardwareLumen->GetInt() != 0;

	ApplyCameraLook(Day);
}

void AOsdsEnvironment::TakeOverLevelLighting(const ULevel* OnlyLevel)
{
	UWorld* World = GetWorld();
	if (!World)
	{
		return;
	}
	OSDS_HITCH_SCOPE("sky: the level's own lights off");
	TArray<AActor*> Candidates;
	if (OnlyLevel)
	{
		Candidates.Reserve(OnlyLevel->Actors.Num());
		for (AActor* Actor : OnlyLevel->Actors)
		{
			if (IsValid(Actor))
			{
				Candidates.Add(Actor);
			}
		}
	}
	else
	{
		for (TActorIterator<AActor> It(World); It; ++It)
		{
			Candidates.Add(*It);
		}
	}
	int32 Disabled = 0;
	for (AActor* Actor : Candidates)
	{
		if (Actor == this || Actor->IsA<AOsdsEnvironment>())
		{
			continue;
		}
		TInlineComponentArray<USceneComponent*> Components(Actor);
		for (USceneComponent* Component : Components)
		{
			const bool bSkyPart = Component->IsA<UDirectionalLightComponent>() || Component->IsA<USkyLightComponent>()
				|| Component->IsA<USkyAtmosphereComponent>() || Component->IsA<UVolumetricCloudComponent>()
				|| Component->IsA<UExponentialHeightFogComponent>();
			if (bSkyPart && Component->IsVisible())
			{
				Component->SetVisibility(false);
				Component->SetHiddenInGame(true);
				++Disabled;
			}
		}
	}
	if (Disabled > 0)
	{
		UE_LOG(LogOsdsEnvironment, Display, TEXT("OSDS environment took over the level's lighting (%d components turned off%s)."), Disabled,
			OnlyLevel ? *FString::Printf(TEXT(" in level %s"), *OnlyLevel->GetOuter()->GetName()) : TEXT(""));
	}
}

FString AOsdsEnvironment::Describe() const
{
	return FString::Printf(
		TEXT("place %.5f,%.5f elev %.0f m | UTC %s | sun az %.2f el %.2f | moon az %.1f el %.1f lit %.0f%% | EV100 ref %.2f (band %.2f..%.2f) | cloud %.2f vis %.1f km rain %d (%.1f mm/h) wet %.2f humidity %.0f%% wind %.1f m/s | drawn cloud %.2f vis %.1f km deck %.2f"),
		LatitudeDeg, LongitudeDeg, ElevationM, *UtcTime.ToIso8601(),
		SunPosition.AzimuthDeg, SunPosition.ApparentElevationDeg,
		MoonPosition.AzimuthDeg, MoonPosition.ApparentElevationDeg, MoonPosition.IlluminatedFraction * 100.0,
		ReferenceEV100, FOsdsDaylightModel::DisplayEV100(ReferenceEV100) - ExposureOpenStops, FOsdsDaylightModel::DisplayEV100(ReferenceEV100) + ExposureCloseStops,
		Weather.CloudCover, Weather.VisibilityM / 1000.0f, Weather.bRaining ? 1 : 0, FOsdsWeather::RainRateMmPerH(Weather), RoadWetness, Humidity(), Weather.WindSpeedMs,
		DrawnCloudCover(), DrawnVisibilityKm, DeckShare)
		+ (ColourLook.IsNeutral() ? FString() : FString::Printf(TEXT(" | look %s sat %.2f contrast %.2f"), *ColourLook.Name, ColourLook.Saturation, ColourLook.Contrast))
		+ (TimeChoice == INDEX_NONE ? FString() : FString::Printf(TEXT(" | %s, %s there"), *OsdsTimeOfDay::Name(TimeChoice), *GetLocalTime().ToString(TEXT("%Y-%m-%d %H:%M"))));
}
