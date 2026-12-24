// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsControls.h"
#include "Gameplay/OsdsLoadingScreen.h"
#include "Gameplay/OsdsUiPanel.h"

#include "Engine/Texture2D.h"
#include "ImageCore.h"
#include "ImageUtils.h"
#include "Misc/Paths.h"
#include "Gameplay/OsdsHudTextLog.h"

#include "Knowledge/OsdsPlaceGraphSubsystem.h"

#include "CanvasItem.h"
#include "UObject/ConstructorHelpers.h"
#include "Engine/Canvas.h"
#include "Engine/Engine.h"
#include "Engine/Font.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "HAL/PlatformTime.h"
#include "InputCoreTypes.h"
#include "Flight/OsdsSportJetPawn.h"
#include "Gameplay/OsdsDriveHud.h"
#include "Gameplay/OsdsJetHud.h"
#include "Gameplay/OsdsDriveTest.h"
#include "Gameplay/OsdsFilmCamera.h"
#include "Gameplay/OsdsPhysicsView.h"
#include "Gameplay/OsdsPhysicsViewRules.h"
#include "World/OsdsHitch.h"
#include "World/OsdsWorldBuildView.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsGameMode.h"
#include "Gameplay/OsdsPlayerController.h"
#include "Gameplay/OsdsVehicleControl.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldTile.h"

namespace OsdsHudRules
{
	EOsdsHudLevel Next(EOsdsHudLevel Level)
	{
		return static_cast<EOsdsHudLevel>((static_cast<uint8>(Level) + 1) % 3);
	}

	const TCHAR* Name(EOsdsHudLevel Level)
	{
		switch (Level)
		{
		case EOsdsHudLevel::Off: return TEXT("Off");
		case EOsdsHudLevel::Full: return TEXT("Full");
		default: return TEXT("Glance");
		}
	}

	FString GearText(int32 Gear, bool bManual, bool bOneSpeed)
	{
		if (Gear < 0) { return TEXT("R"); }
		if (Gear == 0) { return TEXT("N"); }
		if (bOneSpeed) { return TEXT("D"); }
		return bManual ? FString::FromInt(Gear) : FString::Printf(TEXT("D%d"), Gear);
	}

	float GlanceAlpha(float Current, bool bAwake, float DeltaTimeS)
	{
		const float Target = bAwake ? 1.f : GlanceFaded;
		return Current + (Target - Current) * (1.f - FMath::Exp(-DeltaTimeS / GlanceFadeS));
	}
}

FOsdsHudReadout FOsdsHudReadout::From(const FOsdsDriveTelemetry& Telemetry, EOsdsSpeedUnits Units)
{
	// BodyVelocityMps is in the body frame, so X is the ground speed along the car (sign: reverse).
	const double AlongCarMps = Telemetry.BodyVelocityMps.X;
	FOsdsHudReadout Out;
	Out.Units = Units;
	Out.Speed = OsdsSpeedUnits::Shown(AlongCarMps, Units);
	Out.Mph = OsdsSpeedUnits::Shown(AlongCarMps, EOsdsSpeedUnits::Mph);
	Out.Rpm = OsdsSpeedUnits::ShownRpm(Telemetry.EngineSpeedRpm);
	return Out;
}

namespace
{
	const FLinearColor Ink(0.012f, 0.016f, 0.02f, 1.f);
	const FLinearColor Paper(0.93f, 0.95f, 0.94f, 1.f);
	/** The accent: amber, as a tachometer's needle. */
	const FLinearColor Lime(0.905f, 0.445f, 0.03f, 1.f);
	/** The green car of the loading game. */
	const FLinearColor RallyGreen(0.45f, 0.85f, 0.03f, 1.f);
	const FLinearColor Amber(1.f, 0.66f, 0.15f, 1.f);
	const FLinearColor Signal(1.f, 0.24f, 0.18f, 1.f);
	const FLinearColor Dim(0.62f, 0.66f, 0.66f, 1.f);

	FLinearColor WithAlpha(FLinearColor Color, float Alpha)
	{
		Color.A *= Alpha;
		return Color;
	}
}

static TAutoConsoleVariable<int32> CVarCoverFilm(TEXT("osds.Start.CoverFilm"), 1,
	TEXT("1: the loading picture covers the film cameras' views too until the car can drive; 0: they show the world while it is built, as in 4.3."));
static TAutoConsoleVariable<int32> CVarHudMessageQueue(TEXT("osds.Hud.MessageQueue"), 1, TEXT("1: race messages wait their turn, 2.5 s each at least, the most urgent first. 0: each replaces the last at once."));

AOsdsHUD::AOsdsHUD()
{
	bShowHUD = true;
}

void AOsdsHUD::CycleLevel()
{
	SetLevel(OsdsHudRules::Next(Level));
	ShowMessage(FString::Printf(TEXT("HUD · %s"), OsdsHudRules::Name(Level)), 1.5f);
}

void AOsdsHUD::SetLevel(EOsdsHudLevel InLevel)
{
	Level = InLevel;
	GlanceAlphaValue = 1.f;
	WakeTime = OsdsHudRules::WakeS;
}

void AOsdsHUD::ShowMessage(const FString& Text, float Seconds)
{
	Message = Text;
	MessageTime = Seconds;
	MessageShownS = 0.f;
	bRaceMessage = false;
	if (!Text.IsEmpty())
	{
		WakeTime = FMath::Max(WakeTime, 3.f);
	}
	else
	{
		RaceMessages.Clear();
	}
}

void AOsdsHUD::ShowRaceMessage(EOsdsRaceMessage Kind, const FString& Text, float Seconds, float ExpireS)
{
	if (CVarHudMessageQueue.GetValueOnGameThread() == 0)
	{
		ShowMessage(Text, Seconds);
		return;
	}
	RaceMessages.Add(Kind, Text, Seconds, ExpireS);
	WakeTime = FMath::Max(WakeTime, 3.f);
}

void AOsdsHUD::ClearRaceMessages()
{
	RaceMessages.Clear();
	if (!bRaceMessage) return;
	Message.Reset();
	bRaceMessage = false;
}

void AOsdsHUD::StepMessages(float DeltaTimeS)
{
	const AOsdsPlayerController* Controller = Cast<AOsdsPlayerController>(PlayerOwner);
	const bool bAnswer = !bRaceMessage && MessageTime > 0.f;
	// The first drive's card covers the screen: the place's name and the hints keep their time until it closes.
	if (bAnswer && Controller && Controller->IsFirstDriveCardOpen()) return;
	// The race's messages wait behind an answer and behind a menu. Not every menu pauses the race (Seat & view does not).
	RaceMessages.Step(DeltaTimeS, bAnswer || (Controller && Controller->IsOverlayOpen()), Controller && Controller->IsPaused());
	if (bAnswer)
	{
		MessageTime -= DeltaTimeS;
		MessageShownS += DeltaTimeS;
		if (MessageTime <= 0.f || (RaceMessages.HasAny() && MessageShownS >= FOsdsRaceMessages::MinShownS))
		{
			MessageTime = 0.f;
			Message.Reset();
		}
		return;
	}
	const FString& Shown = RaceMessages.GetShown();
	if (!bRaceMessage && Shown.IsEmpty()) return;
	Message = Shown;
	MessageTime = 0.f;
	bRaceMessage = !Shown.IsEmpty();
}

void AOsdsHUD::SampleVehicle(float DeltaTimeS)
{
	const AOsdsPlayerController* Controller = Cast<AOsdsPlayerController>(PlayerOwner);
	bHasVehicle = Controller && Controller->HasVehicle();
	if (!bHasVehicle)
	{
		return;
	}
	const FOsdsDriveTelemetry& Telemetry = Controller->GetTelemetry();
	const FOsdsVehicleSetup& Setup = Controller->GetCachedVehicleSetup();
	Readout = FOsdsHudReadout::From(Telemetry, OsdsSpeedUnits::Get());
	Mph = Readout.Mph;
	Gear = Telemetry.Gear;
	bManual = Telemetry.bManualTransmission;
	bOneSpeed = Telemetry.bElectric;
	Rpm = Telemetry.EngineSpeedRpm;
	UpshiftRpm = Setup.UpshiftRpm;
	RedlineRpm = Setup.RedlineRpm;
	BoostGaugePsi = Telemetry.ManifoldGaugePsi;
	MaxBoostPsi = Telemetry.MaxBoostPsi;
	SkidpadG = Setup.SkidpadG;
	BrakingG = Setup.BrakingG;
	CarName = Setup.DisplayName;
	bAbs = Controller->IsAbsActive();
	bEsc = Telemetry.bStabilityControlActive;

	if (const APawn* Pawn = Controller->GetPawn())
	{
		const FTransform Body = Pawn->GetActorTransform();
		GMeter.Update(Body, Body.GetRotation().RotateVector(Telemetry.BodyVelocityMps), DeltaTimeS, Telemetry.SimTimeS);
	}
	TrailClock += DeltaTimeS;
	if (TrailClock >= 1.f / 30.f)
	{
		TrailClock = 0.f;
		GTrail.Add(GMeter.Get());
		if (GTrail.Num() > 60)
		{
			GTrail.RemoveAt(0);
		}
	}
	if (FMath::Abs(Mph - ShownMph) >= OsdsHudRules::SpeedWakeMph)
	{
		ShownMph = Mph;
		WakeTime = FMath::Max(WakeTime, OsdsHudRules::WakeS);
	}
}

void AOsdsHUD::DrawHUD()
{
	OSDS_HITCH_SCOPE("hud");
	Super::DrawHUD();
	// The physics view lies over the car and under every card; a film shot can show it too.
	if (Canvas && FOsdsPhysicsView::IsOn())
	{
		if (!PhysicsView.IsValid()) PhysicsView = MakeShared<FOsdsPhysicsView>();
		PhysicsView->Draw(*this);
	}
	else PhysicsView.Reset();
	if (Canvas && (UOsdsWorldBuildView::Shown() < OsdsWorldBuild::LayerCount || FParse::Param(FCommandLine::Get(), TEXT("OsdsBuildCaption")))) DrawBuildCaption();
	// A film shot has no panels in it. The loading picture is not a panel: without it a shot began under the ground or in a
	// half-built world (the 4.3 recordings). A shot of the world being built layer by layer shows it on purpose.
	if (Canvas && FOsdsFilmCamera::IsOn() && !FOsdsFilmCamera::IsPlayerView() &&
		OsdsStartCover::InFilm(CVarCoverFilm.GetValueOnGameThread() != 0, UOsdsWorldBuildView::Shown() < OsdsWorldBuild::LayerCount))
	{
		DrawLoading(Canvas->ClipY / 900.f);
	}
	if (!Canvas || (FOsdsFilmCamera::IsOn() && !FOsdsFilmCamera::IsPlayerView()))
	{
		return;
	}
	const double Now = GetWorld() ? GetWorld()->GetRealTimeSeconds() : 0.0;
	const float DeltaTimeS = LastDrawTime < 0.0 ? 1.f / 60.f : static_cast<float>(FMath::Clamp(Now - LastDrawTime, 0.0, 0.25));
	LastDrawTime = Now;
	StepMessages(DeltaTimeS);
	WakeTime = FMath::Max(0.f, WakeTime - DeltaTimeS);
	const float Scale = Canvas->ClipY / 900.f;
	if (const AOsdsSportJetPawn* Jet = Cast<AOsdsSportJetPawn>(PlayerOwner ? PlayerOwner->GetPawn() : nullptr))
	{
		if (!JetHud.IsValid()) JetHud = MakeShared<FOsdsJetHud>();
		JetHud->Draw(*this, *Jet, DeltaTimeS);
		DrawMessage(Scale);
		if (FOsdsLoadingScreen::IsOn()) DrawLoading(Scale);
		return;
	}

	SampleVehicle(DeltaTimeS);
	if (FOsdsDriveHud::IsEnabled())
	{
		if (!DriveHud.IsValid()) DriveHud = MakeShared<FOsdsDriveHud>();
		bOnTestPad = UpdateTestPad(Now);
		DriveHud->Draw(*this, DeltaTimeS);
		if (bOnTestPad) DrawTestPadBanner(Scale);
		DrawLoading(Scale);
		return;
	}
	if (bHasVehicle && Level == EOsdsHudLevel::Glance)
	{
		DrawGlance(Scale, DeltaTimeS);
	}
	else if (bHasVehicle && Level == EOsdsHudLevel::Full)
	{
		DrawFull(Scale);
	}
	if (bHasVehicle && Level != EOsdsHudLevel::Off)
	{
		DrawMinimap(Scale, Level == EOsdsHudLevel::Glance ? GlanceAlphaValue : 1.f);
	}
	// On the drive robot's test pad the place's names would lie: no place card, a banner instead.
	bOnTestPad = UpdateTestPad(Now);
	if (bHasVehicle && Level != EOsdsHudLevel::Off && !bOnTestPad)
	{
		DrawPlaceCard(Scale);
	}
	if (bOnTestPad)
	{
		DrawTestPadBanner(Scale);
	}
	DrawLoading(Scale);
	DrawMessage(Scale);
}

void AOsdsHUD::DrawBuildCaption()
{
	// Which layer of the real place has just come, and whose data it is.
	const int32 Layer = UOsdsWorldBuildView::Shown() - 1;
	const float S = Canvas->ClipY / 1080.f;
	const FString Title = FString::Printf(TEXT("%d  %s"), Layer + 1, OsdsWorldBuild::Title(static_cast<EOsdsBuildLayer>(Layer)));
	auto Put = [this, S](const FString& Text, OsdsTheme::EWeight Weight, float Px, float Y, const FLinearColor& Color)
	{
		FCanvasTextItem Item(FVector2D(FMath::RoundToFloat(84.f * S), FMath::RoundToFloat(Y)), FText::FromString(Text), FSlateFontInfo(OsdsHudFonts::Get(Weight), FMath::RoundToFloat(Px * S * 0.75f)), Color);
		Item.EnableShadow(FLinearColor(0.f, 0.f, 0.f, 0.85f), FVector2D(0.f, FMath::Max(2.f, 3.f * S)));
		Canvas->DrawItem(Item);
	};
	const float Y = Canvas->ClipY - 190.f * S;
	// A shade behind the words: the ground's light stone and the roofs are as bright as they are.
	FCanvasTileItem Shade(FVector2D(52.f * S, Y - 12.f * S), FVector2D(900.f * S, 146.f * S), FLinearColor(0.004f, 0.005f, 0.007f, 0.6f));
	Shade.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Shade);
	FCanvasTileItem Bar(FVector2D(52.f * S, Y), FVector2D(10.f * S, 122.f * S), OsdsPhysicsViewRules::LaneAmber());
	Canvas->DrawItem(Bar);
	Put(Title, OsdsTheme::EWeight::Black, 68.f, Y - 4.f * S, OsdsPhysicsViewRules::EdgeLine());
	Put(OsdsWorldBuild::Source(static_cast<EOsdsBuildLayer>(Layer)), OsdsTheme::EWeight::SemiBold, 36.f, Y + 78.f * S, OsdsPhysicsViewRules::EdgeLine());
}

bool AOsdsHUD::UpdateTestPad(double Now)
{
	if (!TestPad.IsValid() && Now >= NextTestPadSearch)
	{
		NextTestPadSearch = Now + 1.0;
		TestPad = OsdsTestPad::Find(GetWorld());
	}
	return TestPad.IsValid();
}

void AOsdsHUD::DrawTestPadBanner(float Scale)
{
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const FString Place = Mode && !Mode->GetPlace().Title.IsEmpty() ? Mode->GetPlace().Title.ToUpper() : FString(TEXT("THE START"));
	const FString Text = FString::Printf(TEXT("DRIVE ROBOT  ·  TEST PAD 60 m ABOVE %s  ·  NOT THE REAL ROAD"), *Place);
	const float Size = 22.f * Scale;
	const FVector2D T = MeasureText(Text, true, Size);
	const float H = T.Y + 20.f * Scale;
	const float Y = 24.f * Scale;
	FCanvasTileItem Band(FVector2D(0.f, Y), FVector2D(Canvas->ClipX, H), FLinearColor(0.85f, 0.32f, 0.f, 0.88f));
	Band.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Band);
	DrawTextAt(Text, true, Size, (Canvas->ClipX - T.X) * 0.5f, Y + 10.f * Scale, FLinearColor::White);
}

void AOsdsHUD::DrawPlaceCard(float Scale)
{
	// The co-driver names the notable building the car passes (the place knowledge graph):
	// right-aligned above the minimap.
	const UOsdsPlaceGraphSubsystem* Graph = UOsdsPlaceGraphSubsystem::Get(GetWorld());
	FOsdsPlaceCard Card;
	if (!Graph || !Graph->GetPlaceCard(Card)) return;
	const float Right = Canvas->ClipX - 28.f * Scale;
	const float Bottom = Canvas->ClipY - 28.f * Scale - 150.f * Scale - 12.f * Scale;
	const FVector2D T = MeasureText(Card.Title, true, 14.f * Scale);
	const FVector2D L = MeasureText(Card.Line, false, 11.f * Scale);
	const FVector2D N = MeasureText(Card.Note, false, 9.f * Scale);
	const float W = FMath::Max3(T.X, L.X, N.X) + 28.f * Scale;
	const float H = T.Y + L.Y + N.Y + 24.f * Scale;
	FCanvasTileItem Box(FVector2D(Right - W, Bottom - H), FVector2D(W, H), WithAlpha(FLinearColor(Ink.R, Ink.G, Ink.B, 0.62f), Card.Alpha));
	Box.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Box);
	const float X = Right - 14.f * Scale;
	float Y = Bottom - H + 9.f * Scale;
	DrawTextAt(Card.Title, true, 14.f * Scale, X, Y, WithAlpha(Paper, Card.Alpha), true);
	Y += T.Y + 2.f * Scale;
	DrawTextAt(Card.Line, false, 11.f * Scale, X, Y, WithAlpha(Lime, Card.Alpha), true);
	Y += L.Y + 2.f * Scale;
	DrawTextAt(Card.Note, false, 9.f * Scale, X, Y, WithAlpha(Dim, Card.Alpha), true);
}

namespace
{
	constexpr float HudFontBasePoints = 24.f;
}

UFont* AOsdsHUD::HudFont(bool bBold)
{
	TObjectPtr<UFont>& Slot = bBold ? RobotoBold : RobotoRegular;
	if (!Slot)
	{
		if (UFont* Roboto = LoadObject<UFont>(nullptr, TEXT("/Engine/EngineFonts/Roboto.Roboto")))
		{
			Slot = DuplicateObject<UFont>(Roboto, this);
			Slot->LegacyFontName = bBold ? FName(TEXT("Bold")) : FName(TEXT("Regular"));
			Slot->LegacyFontSize = static_cast<int32>(HudFontBasePoints);
		}
		else
		{
			Slot = GEngine->GetMediumFont();
		}
	}
	return Slot;
}

FVector2D AOsdsHUD::MeasureText(const FString& Text, bool bBold, float PointSize)
{
	float W = 0.f;
	float H = 0.f;
	const float TextScale = PointSize / HudFontBasePoints;
	Canvas->TextSize(HudFont(bBold), Text, W, H, TextScale, TextScale);
	return FVector2D(W, H);
}

void AOsdsHUD::DrawTextAt(const FString& Text, bool bBold, float PointSize, float X, float Y, const FLinearColor& Color, bool bRightAlign)
{
	OsdsHudTextLog::Note(Text);
	UFont* Font = HudFont(bBold);
	if (!Font || Text.IsEmpty())
	{
		return;
	}
	if (bRightAlign)
	{
		X -= MeasureText(Text, bBold, PointSize).X;
	}
	const float TextScale = PointSize / HudFontBasePoints;
	FCanvasTextItem Item(FVector2D(X, Y), FText::FromString(Text), Font, Color);
	Item.Scale = FVector2D(TextScale, TextScale);
	Item.EnableShadow(FLinearColor(0.f, 0.f, 0.f, 0.45f * Color.A), FVector2D(1.f, 1.f));
	Canvas->DrawItem(Item);
}

void AOsdsHUD::DrawRpmBar(float X, float Y, float W, float H, float Alpha)
{
	const double Fraction = FMath::Clamp(Rpm / FMath::Max(RedlineRpm, 1000.0), 0.0, 1.0);
	const FLinearColor Fill = Rpm >= RedlineRpm - 60.0 ? Signal : (Rpm >= UpshiftRpm - 400.0 ? Amber : Paper);
	FCanvasTileItem Track(FVector2D(X, Y), FVector2D(W, H), WithAlpha(FLinearColor(1.f, 1.f, 1.f, 0.14f), Alpha));
	Track.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Track);
	FCanvasTileItem Bar(FVector2D(X, Y), FVector2D(W * Fraction, H), WithAlpha(Fill, 0.9f * Alpha));
	Bar.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Bar);
	// The automatic's upshift point.
	const float Tick = X + W * static_cast<float>(FMath::Clamp(UpshiftRpm / FMath::Max(RedlineRpm, 1000.0), 0.0, 1.0));
	FCanvasTileItem Mark(FVector2D(Tick - 1.f, Y - 2.f), FVector2D(2.f, H + 4.f), WithAlpha(Amber, 0.75f * Alpha));
	Mark.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Mark);
}

void AOsdsHUD::DrawGMeter(const FVector2D& Centre, float Radius, float Alpha)
{
	// The plot spans +-1.2 g; the ellipse marks the car's published limits:
	// skidpad g sideways, the 70-0 mph stop forward and back.
	const float PerG = Radius / 1.2f;
	auto Line = [this](const FVector2D& A, const FVector2D& B, const FLinearColor& Color, float Thickness)
	{
		FCanvasLineItem Item(A, B);
		Item.SetColor(Color);
		Item.LineThickness = Thickness;
		Canvas->DrawItem(Item);
	};
	const FLinearColor Faint = WithAlpha(FLinearColor(1.f, 1.f, 1.f, 0.22f), Alpha);
	const float Arm = 0.35f * Radius;
	Line(Centre - FVector2D(Arm, 0.f), Centre + FVector2D(Arm, 0.f), Faint, 1.f);
	Line(Centre - FVector2D(0.f, Arm), Centre + FVector2D(0.f, Arm), Faint, 1.f);
	constexpr int32 Segments = 64;
	FVector2D Previous;
	for (int32 I = 0; I <= Segments; ++I)
	{
		const double T = UE_DOUBLE_TWO_PI * I / Segments;
		const FVector2D P = Centre + FVector2D(FMath::Cos(T) * SkidpadG * PerG, FMath::Sin(T) * BrakingG * PerG);
		if (I > 0)
		{
			Line(Previous, P, WithAlpha(FLinearColor(1.f, 1.f, 1.f, 0.5f), Alpha), 1.2f);
		}
		Previous = P;
	}
	// Two-second trace: x = lateral (right +), up = accelerating.
	for (int32 I = 1; I < GTrail.Num(); ++I)
	{
		const float Fade = static_cast<float>(I) / GTrail.Num();
		const FVector2D A = Centre + FVector2D(GTrail[I - 1].Y, -GTrail[I - 1].X) * PerG;
		const FVector2D B = Centre + FVector2D(GTrail[I].Y, -GTrail[I].X) * PerG;
		Line(A, B, WithAlpha(Lime, 0.6f * Fade * Alpha), 1.5f);
	}
	const FVector2D G = GMeter.Get();
	const FVector2D Dot = Centre + FVector2D(FMath::Clamp(G.Y, -1.2, 1.2), -FMath::Clamp(G.X, -1.2, 1.2)) * PerG;
	const float DotSize = FMath::Max(5.f, Radius * 0.14f);
	FCanvasTileItem DotItem(Dot - FVector2D(DotSize, DotSize) * 0.5f, FVector2D(DotSize, DotSize), WithAlpha(Lime, Alpha));
	DotItem.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(DotItem);
}

void AOsdsHUD::DrawGlance(float Scale, float DeltaTimeS)
{
	const bool bMoving = Mph >= OsdsHudRules::SpeedWakeMph;
	const bool bAwake = WakeTime > 0.f || !bMoving || !Message.IsEmpty();
	GlanceAlphaValue = OsdsHudRules::GlanceAlpha(GlanceAlphaValue, bAwake, DeltaTimeS);
	const float Alpha = GlanceAlphaValue;

	const float W = 292.f * Scale;
	const float H = 104.f * Scale;
	const float X = 28.f * Scale;
	const float Y = Canvas->ClipY - 28.f * Scale - H;
	FCanvasTileItem Panel(FVector2D(X, Y), FVector2D(W, H), WithAlpha(FLinearColor(Ink.R, Ink.G, Ink.B, 0.38f), Alpha));
	Panel.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Panel);

	const float NumberRight = X + 116.f * Scale;
	DrawTextAt(FString::FromInt(Readout.Speed), true, 32.f * Scale, NumberRight, Y + 8.f * Scale, WithAlpha(Paper, Alpha), true);
	DrawTextAt(FString(OsdsSpeedUnits::Label(Readout.Units)).ToUpper(), false, 10.f * Scale, NumberRight + 8.f * Scale, Y + 17.f * Scale, WithAlpha(Lime, Alpha));
	DrawTextAt(OsdsHudRules::GearText(Gear, bManual, bOneSpeed), true, 13.f * Scale, NumberRight + 8.f * Scale, Y + 34.f * Scale, WithAlpha(Paper, Alpha));
	DrawTextAt(FString::Printf(TEXT("%d rpm"), Readout.Rpm), false, 10.f * Scale, X + 16.f * Scale, Y + H - 34.f * Scale, WithAlpha(Dim, Alpha));
	if (bAbs)
	{
		DrawTextAt(TEXT("ABS"), true, 10.f * Scale, NumberRight + 52.f * Scale, Y + 36.f * Scale, WithAlpha(Amber, Alpha));
	}
	if (bEsc && FMath::Frac((GetWorld() ? GetWorld()->GetRealTimeSeconds() : 0.0) * 4.0) < 0.5)
	{
		DrawTextAt(TEXT("ESC"), true, 10.f * Scale, NumberRight + (bAbs ? 80.f : 52.f) * Scale, Y + 36.f * Scale, WithAlpha(Amber, Alpha));
	}
	DrawRpmBar(X + 16.f * Scale, Y + H - 16.f * Scale, 168.f * Scale, 4.f * Scale, Alpha);
	DrawGMeter(FVector2D(X + W - 52.f * Scale, Y + H * 0.5f), 40.f * Scale, Alpha);
}

void AOsdsHUD::DrawFull(float Scale)
{
	const float H = 92.f * Scale;
	const float Y = Canvas->ClipY - H;
	FCanvasTileItem Strip(FVector2D(0.f, Y), FVector2D(Canvas->ClipX, H), FLinearColor(Ink.R, Ink.G, Ink.B, 0.88f));
	Strip.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Strip);

	const float NumberRight = 150.f * Scale;
	DrawTextAt(FString::FromInt(Readout.Speed), true, 36.f * Scale, NumberRight, Y + 12.f * Scale, Paper, true);
	DrawTextAt(FString(OsdsSpeedUnits::Label(Readout.Units)).ToUpper(), false, 11.f * Scale, NumberRight + 10.f * Scale, Y + 22.f * Scale, Lime);
	DrawTextAt(OsdsHudRules::GearText(Gear, bManual, bOneSpeed), true, 15.f * Scale, NumberRight + 10.f * Scale, Y + 42.f * Scale, Paper);

	const float BarX = 250.f * Scale;
	DrawTextAt(FString::Printf(TEXT("%d rpm"), Readout.Rpm), false, 11.f * Scale, BarX, Y + 22.f * Scale, Paper);
	DrawRpmBar(BarX, Y + 52.f * Scale, 300.f * Scale, 6.f * Scale, 1.f);

	const AOsdsPlayerController* Controller = Cast<AOsdsPlayerController>(PlayerOwner);
	const AOsdsPlayerCameraManager* Camera = Controller ? Cast<AOsdsPlayerCameraManager>(Controller->PlayerCameraManager) : nullptr;
	const FString Mode = bManual ? TEXT("Manual") : TEXT("Automatic");
	const FString View = Camera ? AOsdsPlayerCameraManager::ViewName(Camera->GetView()) : TEXT("");
	DrawTextAt(CarName, true, 12.f * Scale, 600.f * Scale, Y + 22.f * Scale, Paper);
	DrawTextAt(FString::Printf(TEXT("%s  ·  %s%s"), *Mode, *View, bAbs ? TEXT("  ·  ABS") : bEsc ? TEXT("  ·  ESC") : TEXT("")), false, 11.f * Scale, 600.f * Scale, Y + 48.f * Scale, Dim);

	const bool bPad = Controller && Controller->IsUsingGamepad();
	FString Hint = bPad ? TEXT("{pad:ThrottlePad} / {pad:BrakePad}  drive     {pad:CycleCamera}  camera     {pad:ToggleTransmission}  manual     {pad:Recover}  back on the road     {pad:CycleHud}  HUD")
	                    : TEXT("{key:ThrottleKey} / {key:BrakeKey}  drive     {key:SteerKey-} / {key:SteerKey}  steer     {key:CycleCamera}  camera     {key:ToggleTransmission}  manual     {key:Recover}  back on the road     {key:CycleHud}  HUD");
	if (bManual)
	{
		Hint = bPad ? TEXT("{pad:Clutch}  clutch     {pad:ShiftUp} / {pad:ShiftDown}  shift     {pad:ParkingBrake}  handbrake     {pad:CycleCamera}  camera     {pad:Recover}  back on the road")
		            : TEXT("{key:Clutch}  clutch     {key:ShiftUp} / {key:ShiftDown}  shift     {key:ParkingBrake}  handbrake     {key:CycleCamera}  camera     {key:Recover}  back on the road");
	}
	// The player's own keys; the stick clicks short, as the strip is.
	Hint = OsdsControls::Fill(Hint).Replace(TEXT("Right stick click"), TEXT("R3")).Replace(TEXT("Left stick click"), TEXT("L3"));
	DrawTextAt(Hint, false, 10.f * Scale, Canvas->ClipX - 130.f * Scale, Y + 36.f * Scale, Dim, true);
	DrawGMeter(FVector2D(Canvas->ClipX - 62.f * Scale, Y + H * 0.5f), 36.f * Scale, 1.f);
}

void AOsdsHUD::DrawMessage(float Scale)
{
	// Under a menu it only shows through the backdrop, behind the menu's own words.
	const AOsdsPlayerController* Controller = Cast<AOsdsPlayerController>(PlayerOwner);
	if (Message.IsEmpty() || (Controller && Controller->IsOverlayOpen()))
	{
		return;
	}
	const float Size = 12.f * Scale;
	const FVector2D TextSize = MeasureText(Message, false, Size);
	const float PadX = 18.f * Scale;
	const float PadY = 9.f * Scale;
	const float X = (Canvas->ClipX - TextSize.X) * 0.5f;
	const float Y = 56.f * Scale;
	FCanvasTileItem Box(FVector2D(X - PadX, Y - PadY), FVector2D(TextSize.X + 2.f * PadX, TextSize.Y + 2.f * PadY), FLinearColor(0.07f, 0.12f, 0.1f, 0.8f));
	Box.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Box);
	DrawTextAt(Message, false, Size, X, Y, Paper);
}

namespace
{
	/** Liang-Barsky: clip segment A-B to a box; false when nothing is left. */
	bool ClipSegment(FVector2D& A, FVector2D& B, const FVector2D& Min, const FVector2D& Max)
	{
		double T0 = 0.0, T1 = 1.0;
		const FVector2D D = B - A;
		const double P[4] = { -D.X, D.X, -D.Y, D.Y };
		const double Q[4] = { A.X - Min.X, Max.X - A.X, A.Y - Min.Y, Max.Y - A.Y };
		for (int32 i = 0; i < 4; ++i)
		{
			if (FMath::IsNearlyZero(P[i]))
			{
				if (Q[i] < 0.0) return false;
				continue;
			}
			const double R = Q[i] / P[i];
			if (P[i] < 0.0) T0 = FMath::Max(T0, R);
			else T1 = FMath::Min(T1, R);
			if (T0 > T1) return false;
		}
		const FVector2D A0 = A;
		A = A0 + D * T0;
		B = A0 + D * T1;
		return true;
	}
}

void AOsdsHUD::DrawMinimap(float Scale, float Alpha)
{
	// MapHUD.gd: the roads of the loaded tiles round the car, heading up, at 0.95 px/m.
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	const AOsdsWorldStreamer* Stream = Mode ? Mode->GetStreamer() : nullptr;
	const APawn* Car = GetOwningPawn();
	if (!Stream || !Car || !Stream->GetFrame().IsValid())
	{
		return;
	}
	const float W = 236.f * Scale;
	const float H = 150.f * Scale;
	const float X = Canvas->ClipX - 28.f * Scale - W;
	// Above the Full level's bottom strip, so it never covers the hints and the g-meter.
	const float Y = Canvas->ClipY - (Level == EOsdsHudLevel::Full ? 128.f : 28.f) * Scale - H;
	FCanvasTileItem Panel(FVector2D(X, Y), FVector2D(W, H), WithAlpha(FLinearColor(Ink.R, Ink.G, Ink.B, 0.55f), Alpha));
	Panel.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Panel);

	static const float PxPerM[] = { 1.45f, 0.95f, 0.52f, 0.28f, 0.14f };
	const double S = PxPerM[FMath::Clamp(MinimapZoom, 0, 4)] * Scale;
	const FVector2D Centre(X + W * 0.5f, Y + H * 0.62f);
	const FVector2D Min(X + 2.f, Y + 2.f), Max(X + W - 2.f, Y + H - 2.f);
	const FVector CarCm = Car->GetActorLocation();
	const double Yaw = FMath::DegreesToRadians(Car->GetActorRotation().Yaw);
	const FVector2D F(FMath::Cos(Yaw), FMath::Sin(Yaw));
	const FVector2D R(-F.Y, F.X);
	auto ToScreen = [&](const FVector2D& WorldM)
	{
		const FVector2D D = WorldM - FVector2D(CarCm.X, CarCm.Y) / 100.0;
		return Centre + FVector2D(FVector2D::DotProduct(D, R), -FVector2D::DotProduct(D, F)) * S;
	};
	const double RangeM = FVector2D(W, H).Size() / S;
	const FIntPoint Here = Stream->GetFrame().TileAtWorldCm(CarCm);
	for (int32 dx = -1; dx <= 1; ++dx)
	{
		for (int32 dy = -1; dy <= 1; ++dy)
		{
			const AOsdsWorldTile* Tile = Stream->GetTile(Here + FIntPoint(dx, dy));
			const FOsdsTileBuild* Build = Tile ? Tile->GetBuild() : nullptr;
			if (!Build) continue;
			const FVector2D Origin = FVector2D(Tile->GetActorLocation().X, Tile->GetActorLocation().Y) / 100.0;
			for (const FOsdsRibbon& Ribbon : Build->Roads.Ribbons)
			{
				const bool bWide = Ribbon.St.Num() > 0 && Ribbon.St[0].HalfW * 2.0 > 9.0;
				const FLinearColor Color = WithAlpha(bWide ? FLinearColor(FColor(0xd8, 0xd6, 0xbf)) : FLinearColor(FColor(0xa4, 0xac, 0x91)), Alpha);
				for (int32 i = 0; i + 1 < Ribbon.St.Num(); ++i)
				{
					const FVector2D WA = Origin + FVector2D(Ribbon.St[i].C.X, Ribbon.St[i].C.Y);
					if (FVector2D::Distance(WA, FVector2D(CarCm.X, CarCm.Y) / 100.0) > RangeM) continue;
					FVector2D A = ToScreen(WA);
					FVector2D B = ToScreen(Origin + FVector2D(Ribbon.St[i + 1].C.X, Ribbon.St[i + 1].C.Y));
					if (!ClipSegment(A, B, Min, Max)) continue;
					FCanvasLineItem Line(A, B);
					Line.SetColor(Color);
					Line.LineThickness = FMath::Clamp(static_cast<float>(Ribbon.St[i].HalfW * 2.0 * 0.39 * S), 1.f, 8.f);
					Canvas->DrawItem(Line);
				}
			}
		}
	}
	// The car, always pointing up.
	const FLinearColor Arrow = WithAlpha(Lime, Alpha);
	const FVector2D Tip = Centre + FVector2D(0.f, -9.f * Scale), Left = Centre + FVector2D(-6.f * Scale, 6.f * Scale), Right = Centre + FVector2D(6.f * Scale, 6.f * Scale);
	for (const TPair<FVector2D, FVector2D>& Edge : { TPair<FVector2D, FVector2D>(Tip, Left), TPair<FVector2D, FVector2D>(Left, Centre + FVector2D(0.f, 3.f * Scale)),
		TPair<FVector2D, FVector2D>(Centre + FVector2D(0.f, 3.f * Scale), Right), TPair<FVector2D, FVector2D>(Right, Tip) })
	{
		FCanvasLineItem Line(Edge.Key, Edge.Value);
		Line.SetColor(Arrow);
		Line.LineThickness = 2.5f * Scale;
		Canvas->DrawItem(Line);
	}
	if (!bOnTestPad)
	{
		DrawTextAt(Mode->GetPlace().Title, false, 10.f * Scale, X + 8.f * Scale, Y + 6.f * Scale, WithAlpha(Dim, Alpha));
	}
}

void AOsdsHUD::DrawLoadingScreen(const AOsdsGameMode* Mode)
{
	const double NowS = FPlatformTime::Seconds();
	const AOsdsPlayerController* Controller = Cast<AOsdsPlayerController>(PlayerOwner);
	const bool bPad = Controller && Controller->IsUsingGamepad();
	if (!Mode || !Mode->IsWorldDrive() || Mode->IsDriveReady())
	{
		if (!bLoadingShown || !LoadingScreen.IsValid()) return;
		// The picture goes in a third of a second, so the drive does not jump at the player. Not in a film shot, and not
		// for a player who wants no movement.
		constexpr double GoS = 0.35;
		if (LoadingDoneS < 0.0) LoadingDoneS = NowS;
		const double Gone = (NowS - LoadingDoneS) / GoS;
		if (!Mode || !Mode->IsWorldDrive() || Gone >= 1.0 || FOsdsFilmCamera::IsOn() || !FOsdsLoadingScreen::HasMotion())
		{
			bLoadingShown = false;
			LoadingScreen.Reset();
			return;
		}
		LoadingScreen->Draw(Canvas, *Mode, bPad, false, NowS, static_cast<float>(1.0 - Gone));
		return;
	}
	const FString& Title = Mode->GetPlace().Title;
	if (!bLoadingShown || !LoadingScreen.IsValid() || LoadingTitle != Title || LoadingDoneS >= 0.0)
	{
		if (!LoadingScreen.IsValid()) LoadingScreen = MakeShared<FOsdsLoadingScreen>();
		LoadingScreen->Begin(NowS);
		LoadingTitle = Title;
		LoadingDoneS = -1.0;
		RallyWish.Begin();
		LoadingRallyLastS = -1.0;
		LoadingRally.Reset(static_cast<uint32>(FPlatformTime::Cycles()));
		bLoadingShown = true;
	}
	// The loading game takes the dial's place only when the player plays it, and gives it back after a while.
	const bool bGame = RallyWish.Step(RallyAxis(), NowS);
	LoadingScreen->Draw(Canvas, *Mode, bPad, bGame, NowS, 1.f);
	if (bGame)
	{
		const FOsdsLoadingScreen::FPage Page = FOsdsLoadingScreen::FPage::Fit(Canvas->ClipX, Canvas->ClipY);
		const FBox2f Court = FOsdsLoadingScreen::GameBox();
		DrawLoadingRally(Page.S * 1080.f / 900.f, Page.X0 + Court.Min.X * Page.S, Page.X0 + Court.Max.X * Page.S, Page.Y0 + Court.Min.Y * Page.S, Page.Y0 + Court.Max.Y * Page.S);
	}
	else LoadingRallyLastS = -1.0;
}

void AOsdsHUD::DrawLoading(float Scale)
{
	const AOsdsGameMode* Mode = GetWorld() ? GetWorld()->GetAuthGameMode<AOsdsGameMode>() : nullptr;
	if (FOsdsLoadingScreen::IsOn())
	{
		DrawLoadingScreen(Mode);
		return;
	}
	if (!Mode || !Mode->IsWorldDrive() || Mode->IsDriveReady())
	{
		// The game closes with the loading screen; the next load starts a new match.
		bLoadingShown = false;
		return;
	}
	if (!bLoadingShown)
	{
		bLoadingShown = true;
		LoadingFraction = 0.f;
		LoadingRally.Reset(static_cast<uint32>(FPlatformTime::Cycles()));
		LoadingRallyLastS = -1.0;
	}
	FCanvasTileItem Shade(FVector2D(0.f, 0.f), FVector2D(Canvas->ClipX, Canvas->ClipY), FLinearColor(Ink.R, Ink.G, Ink.B, 0.92f));
	Shade.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Shade);
	// A sheet of carbon over the whole screen, and a plate of smoked metal for the words and the bar.
	OsdsUiPanel::Draw(Canvas, OsdsUiPanel::EStyle::Carbon, -8.f * Scale, -8.f * Scale, Canvas->ClipX + 16.f * Scale, Canvas->ClipY + 16.f * Scale, 0.f, 0.8f, Scale);
	const FString Title = FString::Printf(TEXT("Loading %s…"), *Mode->GetPlace().Title);
	const FVector2D Size = MeasureText(Title, true, 30.f * Scale);
	const float TitleY = Canvas->ClipY * 0.12f;
	const float PlateW = FMath::Min(FMath::Max(Size.X + 96.f * Scale, 900.f * Scale), Canvas->ClipX * 0.94f);
	OsdsUiPanel::Draw(Canvas, OsdsUiPanel::EStyle::Smoked, (Canvas->ClipX - PlateW) * 0.5f, TitleY - 26.f * Scale, PlateW, 132.f * Scale, 14.f * Scale, 1.f, Scale);
	DrawTextAt(Title, true, 30.f * Scale, (Canvas->ClipX - Size.X) * 0.5f, TitleY, Paper);
	const int32 Tiles = Mode->GetStreamer() ? FMath::Min(Mode->GetStreamer()->NumTiles(), 9) : 0;
	const AOsdsGameMode::FLoading Loading = Mode->GetLoading();
	const AOsdsPlayerController* Controller = Cast<AOsdsPlayerController>(PlayerOwner);
	const bool bPad = Controller && Controller->IsUsingGamepad();
	const FString Sub = Loading.bCanDrive
		? FString::Printf(TEXT("Sharpening the ground · %d of %d%s  ·  %s: drive now"), Loading.Photos, Loading.PhotosTotal,
			Loading.SecondsLeft >= 1.0 ? *FString::Printf(TEXT(" · about %d s left"), FMath::CeilToInt(Loading.SecondsLeft)) : TEXT(""), TEXT("Enter or A"))
		: FString::Printf(TEXT("%s  ·  %s to choose another place"), *OsdsStartCover::Doing(Loading.Parts, Tiles),
			*OsdsControls::Fill(bPad ? TEXT("{pad:ToggleAtlas}") : TEXT("{key:FindPlace} or {key:ToggleAtlas}")));
	const FVector2D SubSize = MeasureText(Sub, false, 14.f * Scale);
	DrawTextAt(Sub, false, 14.f * Scale, (Canvas->ClipX - SubSize.X) * 0.5f, TitleY + 48.f * Scale, Dim);
	// The bar never runs backwards: more photographs can join while it counts.
	LoadingFraction = FMath::Max(LoadingFraction, Loading.Fraction);
	const float BarW = PlateW - 96.f * Scale, BarH = 8.f * Scale, BarX = (Canvas->ClipX - BarW) * 0.5f, BarY = TitleY + 78.f * Scale;
	auto Bar = [this, BarX, BarY, BarH](float Width, const FLinearColor& Colour)
	{
		if (Width < 1.f) return;
		FCanvasTileItem Tile(FVector2D(BarX, BarY), FVector2D(Width, BarH), Colour);
		Tile.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Tile);
	};
	Bar(BarW, FLinearColor(Paper.R, Paper.G, Paper.B, 0.18f));
	Bar(BarW * LoadingFraction, Lime);
	DrawLoadingRally(Scale, Canvas->ClipX * 0.15f, Canvas->ClipX * 0.85f, TitleY + 122.f * Scale, Canvas->ClipY * 0.92f);
}

double AOsdsHUD::RallyAxis() const
{
	const APlayerController* PC = PlayerOwner.Get();
	if (!PC) return 0.0;
	if (PC->IsInputKeyDown(EKeys::S) || PC->IsInputKeyDown(EKeys::Down) || PC->IsInputKeyDown(EKeys::Gamepad_DPad_Down)) return -1.0;
	if (PC->IsInputKeyDown(EKeys::W) || PC->IsInputKeyDown(EKeys::Up) || PC->IsInputKeyDown(EKeys::Gamepad_DPad_Up)) return 1.0;
	return PC->GetInputAnalogKeyState(EKeys::Gamepad_LeftY);
}

void AOsdsHUD::DrawLoadingRally(float Scale, float RangeLeft, float RangeRight, float Top, float Bottom)
{
	using R = FOsdsLoadingRally;
	// The frame time in real seconds: the world may be paused or slowed while it loads.
	const double NowS = FPlatformTime::Seconds();
	const double FrameS = LoadingRallyLastS < 0.0 ? 0.0 : NowS - LoadingRallyLastS;
	LoadingRallyLastS = NowS;
	// Up is +Y in the model and up on the screen.
	LoadingRally.Advance(FrameS, RallyAxis());

	// The court: as wide as fits the space, 16 x 9 units.
	const float Space = FMath::Max(Bottom - Top - 64.f * Scale, 60.f);
	const float Unit = FMath::Min(Space / float(2.0 * R::HalfWidthM), (RangeRight - RangeLeft) / float(2.0 * R::HalfLengthM));
	const float W = Unit * float(2.0 * R::HalfLengthM), H = Unit * float(2.0 * R::HalfWidthM);
	const float X0 = (RangeLeft + RangeRight - W) * 0.5f, Y0 = Top + 58.f * Scale; // room for the score over the kerb
	auto ToScreen = [&](double X, double Y) { return FVector2D(X0 + (X + R::HalfLengthM) * Unit, Y0 + (R::HalfWidthM - Y) * Unit); };
	auto Rect = [&](const FVector2D& P, const FVector2D& S, const FLinearColor& C)
	{
		FCanvasTileItem Tile(P, S, C);
		Tile.BlendMode = SE_BLEND_Translucent;
		Canvas->DrawItem(Tile);
	};

	// Asphalt, red and white kerbs, the dashed centre line.
	Rect(FVector2D(X0, Y0), FVector2D(W, H), FLinearColor(0.045f, 0.047f, 0.05f, 1.f));
	const float KerbH = FMath::Max(Unit * 0.18f, 3.f);
	const int32 Blocks = 16;
	for (int32 k = 0; k < Blocks; ++k)
	{
		const FLinearColor C = k % 2 ? Paper : Signal;
		Rect(FVector2D(X0 + W * k / Blocks, Y0 - KerbH), FVector2D(W / Blocks, KerbH), C);
		Rect(FVector2D(X0 + W * k / Blocks, Y0 + H), FVector2D(W / Blocks, KerbH), C);
	}
	for (int32 k = 0; k < 9; ++k)
	{
		Rect(FVector2D(X0 + W * 0.5f - Unit * 0.04f, Y0 + H * (k + 0.25f) / 9.f), FVector2D(Unit * 0.08f, H * 0.5f / 9.f), FLinearColor(0.75f, 0.75f, 0.7f, 0.5f));
	}

	// The cars, seen from above, nose up: drawn as SVG (data/art/ui/make_rally_car.py), shown from its PNG scaled
	// once to this screen's size. The body fills 160 x 400 of the 200 x 440 picture.
	auto Car = [&](int32 Index, double CenterX, double CenterY, const FLinearColor& Body)
	{
		const FVector2D Bat(float(2.0 * R::BatHalfWidthM) * Unit, float(2.0 * R::BatHalfLengthM) * Unit);
		const FVector2D Sz(Bat.X * 200.f / 160.f, Bat.Y * 440.f / 400.f);
		const FVector2D C = ToScreen(CenterX, CenterY);
		const FIntPoint Px(FMath::Max(FMath::RoundToInt32(Sz.X), 8), FMath::Max(FMath::RoundToInt32(Sz.Y), 8));
		if (RallyCarPx != Px)
		{
			RallyCarPx = Px;
			RallyCars.Reset();
			for (const TCHAR* File : { TEXT("rally-car-lime.png"), TEXT("rally-car-amber.png") })
			{
				FImage Full, Fit;
				UTexture2D* Texture = nullptr;
				if (FImageUtils::LoadImage(*FPaths::Combine(FPaths::ProjectDir(), TEXT("data/art/ui"), File), Full))
				{
					FImageCore::ResizeImageAllocDest(Full, Fit, Px.X, Px.Y, ERawImageFormat::BGRA8, EGammaSpace::sRGB);
					Texture = FImageUtils::CreateTexture2DFromImage(Fit);
				}
				RallyCars.Add(Texture);
			}
		}
		if (UTexture2D* Texture = RallyCars.IsValidIndex(Index) ? RallyCars[Index].Get() : nullptr; Texture && Texture->GetResource())
		{
			FCanvasTileItem Tile(FVector2D(FMath::RoundToFloat(C.X - Px.X * 0.5f), FMath::RoundToFloat(C.Y - Px.Y * 0.5f)), Texture->GetResource(), FVector2D(Px.X, Px.Y), FLinearColor::White);
			Tile.BlendMode = SE_BLEND_Translucent;
			Canvas->DrawItem(Tile);
			return;
		}
		Rect(C - Bat * 0.5f, Bat, Body); // no picture: a plain bat
	};
	Car(0, -R::BatXM, LoadingRally.PlayerY(), RallyGreen);
	Car(1, R::BatXM, LoadingRally.AiY(), Amber);

	// The tyre: a black ring round a grey hub.
	if (LoadingRally.IsInPlay())
	{
		const FVector2D C = ToScreen(LoadingRally.Ball().X, LoadingRally.Ball().Y);
		const float Rad = float(R::BallRadiusM) * Unit;
		FCanvasNGonItem Tyre(C, FVector2D(Rad, Rad), 20, FLinearColor(0.01f, 0.01f, 0.01f, 1.f));
		Canvas->DrawItem(Tyre);
		FCanvasNGonItem Hub(C, FVector2D(Rad * 0.45f, Rad * 0.45f), 12, FLinearColor(0.55f, 0.56f, 0.57f, 1.f));
		Canvas->DrawItem(Hub);
	}

	// The score over each car's half, the result between matches, the hint under the court.
	const float ScorePt = 26.f * Scale;
	const FString Left = FString::FromInt(LoadingRally.PlayerScore()), Right = FString::FromInt(LoadingRally.AiScore());
	DrawTextAt(Left, true, ScorePt, X0 + W * 0.25f - MeasureText(Left, true, ScorePt).X * 0.5f, Top - 4.f * Scale, RallyGreen);
	DrawTextAt(Right, true, ScorePt, X0 + W * 0.75f - MeasureText(Right, true, ScorePt).X * 0.5f, Top - 4.f * Scale, Amber);
	const FString Name = TEXT("TYRE RALLY");
	DrawTextAt(Name, true, 12.f * Scale, X0 + (W - MeasureText(Name, true, 12.f * Scale).X) * 0.5f, Top + 6.f * Scale, Dim);
	if (LoadingRally.IsBetweenMatches())
	{
		const FString Won = LoadingRally.LastMatchWinner() > 0 ? TEXT("You win") : TEXT("The other car wins");
		const FVector2D WonSize = MeasureText(Won, true, 24.f * Scale);
		DrawTextAt(Won, true, 24.f * Scale, X0 + (W - WonSize.X) * 0.5f, Y0 + (H - WonSize.Y) * 0.5f, Paper);
	}
	const FString Hint = LoadingRally.IsAttract() ? TEXT("Left stick, W and S or the arrows: play while the place loads") : TEXT("First to 5");
	const FVector2D HintSize = MeasureText(Hint, false, 12.f * Scale);
	DrawTextAt(Hint, false, 12.f * Scale, (RangeLeft + RangeRight - HintSize.X) * 0.5f, Y0 + H + KerbH + 10.f * Scale, Dim);
}
