// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsPhysicsView.h"

#include "CanvasItem.h"
#include "Engine/Canvas.h"
#include "Engine/Font.h"
#include "Engine/World.h"
#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsDriveHud.h"
#include "Gameplay/OsdsFilmCamera.h"
#include "Gameplay/OsdsHUD.h"
#include "Gameplay/OsdsHudTextLog.h"
#include "Gameplay/OsdsPhysicsViewRules.h"
#include "Gameplay/OsdsPlayerCameraManager.h"
#include "Gameplay/OsdsPreferences.h"
#include "Gameplay/OsdsSpeedUnits.h"
#include "HAL/IConsoleManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Rendering/SlateRenderer.h"
#include "SceneView.h"
#include "Vehicle/OsdsVehicle.h"
#include "Vehicle/OsdsVehicleMovementComponent.h"
#include "Vehicle/OsdsVehicleSim.h"

using namespace OsdsPhysicsViewRules;

DEFINE_LOG_CATEGORY_STATIC(LogOsdsPhysicsView, Log, All);

static TAutoConsoleVariable<int32> CVarHudPhysics(
	TEXT("osds.Hud.Physics"), 0,
	TEXT("The physics view (key P): the forces on your car, drawn over it. 0: off, 1: on, 2: on, and the legend stays."));

namespace
{
	// Sizes on the drawing (estimates, by eye): they scale real newtons to metres and never change a number.
	/** The grip ring of a tyre at the reference load, and the load bar's height there (m). */
	constexpr double RingM = 0.62, BarM = 0.8;
	/** The total force and the air's forces are drawn at these shares of the tyres' and the bars' scale. */
	constexpr double TotalScale = 0.6, AirScale = 0.6;
	/** How far outside the tyre's middle the load bar stands (cm). */
	constexpr double BarOutCm = 34.0;
	/** Smoothing of the drawing only (s): arrows, and the slower numbers. */
	constexpr double ArrowS = 0.07, NumberS = 0.3;
	constexpr int32 MinRingSteps = 16, MaxRingSteps = 32;
	/** Pixels a metre (at 1080p) below which labels would cover the car. */
	constexpr float LabelMinPxPerM = 38.f;
	constexpr double LegendS = 10.0;
	constexpr float InsetPxPerM = 78.f;

	FLinearColor Faded(FLinearColor C, float Alpha) { C.A *= Alpha; return C; }
	FLinearColor Dark(float Alpha) { return FLinearColor(0.004f, 0.005f, 0.007f, Alpha); }

	FSlateFontInfo FontOf(float ScaledPx)
	{
		return FSlateFontInfo(OsdsHudFonts::Get(OsdsTheme::EWeight::Bold), FMath::Max(1.f, FMath::RoundToFloat(ScaledPx * 0.75f)));
	}
}

bool FOsdsPhysicsView::IsOn()
{
	return CVarHudPhysics.GetValueOnGameThread() > 0;
}

void FOsdsPhysicsView::SetOn(bool bOn, bool bRemember)
{
	int32 Value = bOn ? 1 : 0;
	// -OsdsPhysicsView (or =2, =0) on the command line wins over the remembered choice; the film tool sets it.
	if (!bRemember)
	{
		if (FParse::Param(FCommandLine::Get(), TEXT("OsdsPhysicsView"))) Value = 1;
		FParse::Value(FCommandLine::Get(), TEXT("-OsdsPhysicsView="), Value);
	}
	CVarHudPhysics->Set(Value, ECVF_SetByCode);
	if (bRemember) OsdsPreferences::SetInt(TEXT("physics_view"), Value);
}

// ------------------------------------------------------------------ the numbers

void FOsdsPhysicsView::Sample(const AOsdsVehicle& Car, double Dt)
{
	const UOsdsVehicleMovementComponent* Movement = Car.GetVehicleMovement();
	FOsdsVehicleTelemetry T;
	Movement->CopyTelemetry(T);
	if (T.Wheels.Num() != 4) return;
	const bool bNew = Of.Get() != &Car;
	Of = &Car;
	// The car's fixed sizes: once a second is enough (a new tune), and the physics thread is not held up for them.
	ShapeS -= Dt;
	if (bNew || ShapeS <= 0.0)
	{
		ShapeS = 1.0;
		Movement->ReadPhysicsState([&](const FOsdsVehicleSim& Sim)
		{
			for (int32 i = 0; i < 4; ++i) MountsCm[i] = Sim.GetMountLocalM(i) * 100.0;
			CentreOfMassCm = Sim.GetCenterOfMassLocalM() * 100.0;
			TireRadiusM = Sim.GetTireRadiusM();
		});
	}
	const FOsdsCarDefinition& Def = Movement->GetCarDefinition();
	MassKg = Def.MassKg;
	const double DownArea = Def.DownforceAreaM2ByAxle.Num() == 2 ? Def.DownforceAreaM2ByAxle[0] + Def.DownforceAreaM2ByAxle[1] : 0.0;
	RefLoadN = ReferenceLoadN(MassKg, DownArea);
	// The ring's scale: the tyre model's side friction at the reference load.
	RefGripN = RefLoadN * FMath::Clamp(Def.TmeasyPeakMuY, 0.6, 2.5);

	// The physics is read as it is and never changed here. Only what is drawn follows it through a short filter
	// (ArrowS, NumberS), because a bar that jumps with every stone in the road cannot be read. The forces are
	// filtered in the car's and the wheel's own axes, so a spinning car does not make its arrows lag behind.
	auto Go = [Dt, bNew](double& Now, double Target, double TimeS) { Now = bNew ? Target : Follow(Now, Target, Dt, TimeS); };
	for (int32 i = 0; i < 4; ++i)
	{
		const FOsdsWheelTelemetry& In = T.Wheels[i];
		FWheel& W = Wheels[i];
		const double On = In.bContact ? 1.0 : 0.0;
		Go(W.ForwardN, In.LongitudinalForceN * On, ArrowS);
		Go(W.SideN, In.LateralForceN * On, ArrowS);
		Go(W.LimitForwardN, In.LimitForwardN * On, ArrowS);
		Go(W.LimitSideN, In.LimitSideN * On, ArrowS);
		Go(W.LoadN, In.LoadN * On, ArrowS);
		Go(W.SlipDeg, In.SlipAngleDeg * On, ArrowS);
		Go(W.Share, On * LimitShare(In.LongitudinalForceN, In.LateralForceN, In.LimitForwardN, In.LimitSideN,
			In.SlipRatio, In.PeakSlipRatio, In.SlipAngleDeg, In.PeakSlipAngleDeg), ArrowS);
		Go(W.ShownLoadN, In.LoadN * On, NumberS);
		Go(W.ShownSlipDeg, FMath::Abs(In.SlipAngleDeg) * On, NumberS);
		Go(W.ShownTreadC, In.TreadC, NumberS);
		Go(W.Normal.X, In.bContact ? In.ContactNormal.X : 0.0, ArrowS);
		Go(W.Normal.Y, In.bContact ? In.ContactNormal.Y : 0.0, ArrowS);
		Go(W.Normal.Z, In.bContact ? In.ContactNormal.Z : 1.0, ArrowS);
		ContactDropCm[i] = In.SuspensionLengthCm + TireRadiusM * 100.0;
		SteerDeg[i] = In.SteerAngleDeg;
		WeightOnWheelN[i] = 0.5 * MassKg * 9.80665 * (i < 2 ? Def.FrontWeightFraction : 1.0 - Def.FrontWeightFraction);
	}
	const FQuat Turn = Car.GetActorQuat();
	const FVector Total = Turn.UnrotateVector(T.TotalForceN), Drag = Turn.UnrotateVector(T.DragForceN);
	for (int32 a = 0; a < 3; ++a)
	{
		Go(TotalLocalN[a], Total[a], ArrowS * 1.5);
		Go(DragLocalN[a], Drag[a], ArrowS);
	}
	// The size of the drawn arrow, so the number and the arrow agree on a bumpy road.
	ShownTotalN = TotalLocalN.Size();
	Go(ShownDragN, T.DragForceN.Size(), NumberS);
	Go(DragShare, T.DragShare, NumberS);
	const double Down[2] = { T.DownforceFrontN, T.DownforceRearN };
	for (int32 a = 0; a < 2; ++a)
	{
		Go(DownforceN[a], Down[a], ArrowS);
		Go(ShownDownforceN[a], Down[a], NumberS);
	}
}

// ------------------------------------------------------------------ drawing

bool FOsdsPhysicsView::Project(const FVector& World, FVector2D& Out) const
{
	if (bInset)
	{
		// From behind and above, in the car's own axes, so the panel does not turn with the road.
		const FVector L = InsetBody.InverseTransformPositionNoScale(World) / 100.0;
		const double PxPerM = P(InsetPxPerM);
		Out = InsetCentre + FVector2D(L.Y * PxPerM, -(L.X + L.Z) * PxPerM * 0.62);
		return true;
	}
	const FVector S = Canvas->Project(World, false);
	Out = FVector2D(S.X, S.Y);
	return S.Z > 0.0 && FMath::Abs(Out.X) < 20000.0 && FMath::Abs(Out.Y) < 20000.0;
}

void FOsdsPhysicsView::Triangle(const FVector2D& A, const FVector2D& B, const FVector2D& C, const FLinearColor& Ca, const FLinearColor& Cb, const FLinearColor& Cc)
{
	FCanvasUVTri& T = Tris.AddDefaulted_GetRef();
	T.V0_Pos = A; T.V1_Pos = B; T.V2_Pos = C;
	T.V0_UV = T.V1_UV = T.V2_UV = FVector2D::ZeroVector;
	T.V0_Color = Ca; T.V1_Color = Cb; T.V2_Color = Cc;
}

void FOsdsPhysicsView::Box(const FVector2D& Lo, const FVector2D& Hi, const FLinearColor& Color)
{
	Triangle(Lo, FVector2D(Hi.X, Lo.Y), Hi, Color, Color, Color);
	Triangle(Lo, Hi, FVector2D(Lo.X, Hi.Y), Color, Color, Color);
}

void FOsdsPhysicsView::Line(const FVector2D& A, const FVector2D& B, float Width, const FLinearColor& Color)
{
	const FVector2D D = (B - A).GetSafeNormal();
	if (D.IsNearlyZero()) return;
	const FVector2D N(-D.Y, D.X);
	const FVector2D In = N * FMath::Max(Width * 0.5 - 0.5, 0.0), Out = N * (Width * 0.5 + 0.5);
	const FLinearColor Clear = Faded(Color, 0.f);
	Triangle(A + In, B + In, B - In, Color, Color, Color);
	Triangle(A + In, B - In, A - In, Color, Color, Color);
	Triangle(A + Out, B + Out, B + In, Clear, Clear, Color);
	Triangle(A + Out, B + In, A + In, Clear, Color, Color);
	Triangle(A - In, B - In, B - Out, Color, Color, Clear);
	Triangle(A - In, B - Out, A - Out, Color, Clear, Clear);
}

void FOsdsPhysicsView::Arrow(const FVector& From, const FVector& To, float Width, const FLinearColor& Color)
{
	FVector2D A, B;
	if (!Project(From, A) || !Project(To, B)) return;
	const double Length = FVector2D::Distance(A, B);
	if (Length < 3.0) return;
	const FVector2D Way = (B - A) / Length, N(-Way.Y, Way.X);
	const double Head = FMath::Min<double>(Width * 2.6, Length * 0.6), Half = Head * 0.62;
	const double Shaft = FMath::Min<double>(Width, Head * 0.45);
	const FVector2D Neck = B - Way * Head;
	for (int32 Pass = 0; Pass < 2; ++Pass)
	{
		const double Rim = Pass == 0 ? P(2.5f) : 0.0;
		const FLinearColor C = Pass == 0 ? Dark(0.6f) : Color;
		Line(A - Way * Rim, Neck + Way, static_cast<float>(Shaft + 2.0 * Rim), C);
		const FVector2D Tip = B + Way * Rim * 1.8, L = Neck - Way * Rim + N * (Half + Rim * 1.4), R = Neck - Way * Rim - N * (Half + Rim * 1.4);
		Triangle(Tip, L, R, C, C, C);
		Line(Tip, L, 1.f, C);
		Line(Tip, R, 1.f, C);
	}
}

void FOsdsPhysicsView::Flush()
{
	if (Tris.IsEmpty()) return;
	FCanvasTriangleItem Item(Tris, GWhiteTexture);
	Item.BlendMode = SE_BLEND_Translucent;
	Canvas->DrawItem(Item);
	Tris.Reset();
}

FVector2D FOsdsPhysicsView::Measure(const FString& In, float Px) const
{
	if (!FSlateApplication::IsInitialized()) return FVector2D::ZeroVector;
	// The same few numbers come back all the time: measure each once for a size.
	const int32 Size = FMath::RoundToInt32(P(Px) * 4.f);
	if (const FVector2D* Known = Measured.Find({ In, Size })) return *Known;
	if (Measured.Num() > 600) Measured.Reset();
	return Measured.Add({ In, Size }, FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(In, FontOf(P(Px)), 1.f));
}

void FOsdsPhysicsView::Text(const FString& In, float Px, float CentreX, float Y, const FLinearColor& Color)
{
	OsdsHudTextLog::Note(In);
	const float Left = CentreX - Measure(In, Px).X * 0.5f;
	FCanvasTextItem Item(FVector2D(FMath::RoundToFloat(Left), FMath::RoundToFloat(Y)), FText::FromString(In), FontOf(P(Px)), Color);
	Canvas->DrawItem(Item);
}

void FOsdsPhysicsView::DrawCar(const FTransform& Body)
{
	const FVector Up = Body.GetUnitAxis(EAxis::Z), Right = Body.GetUnitAxis(EAxis::Y), Forward = Body.GetUnitAxis(EAxis::X);
	const FVector Mass = Body.TransformPositionNoScale(CentreOfMassCm);
	FVector2D Middle, Above;
	if (!Project(Mass, Middle)) return;
	FVector Eye = FVector::ZeroVector;
	double PxPerM = P(InsetPxPerM);
	if (!bInset)
	{
		if (!Canvas->SceneView) return;
		Eye = Canvas->SceneView->ViewLocation;
		// A metre across the line of sight at the car.
		const FVector Across = ((Mass - Eye) ^ FVector::UpVector).GetSafeNormal(UE_SMALL_NUMBER, Right);
		PxPerM = Project(Mass + Across * 100.0, Above) ? FVector2D::Distance(Middle, Above) : 0.0;
	}
	Pen = FMath::Clamp(static_cast<float>(PxPerM) / P(120.f), 0.6f, 1.5f) * Scale;
	const bool bLabels = !bInset && PxPerM > P(LabelMinPxPerM);
	const EOsdsSpeedUnits Units = OsdsSpeedUnits::Get();
	const double RingCmPerN = 100.0 * RingM / RefGripN, BarCmPerN = 100.0 * BarM / RefLoadN;

	struct FAt { FVector Contact, Fwd, Side, Normal; bool bDown = false; };
	FAt At[4];
	for (int32 i = 0; i < 4; ++i)
	{
		const FWheel& W = Wheels[i];
		FAt& G = At[i];
		// Under the tyre as the car is drawn this frame, not at the physics step's own point: the two differ by
		// the step's age, and the rings would shake against the car.
		G.Normal = W.Normal.GetSafeNormal(UE_SMALL_NUMBER, FVector::UpVector);
		G.Contact = Body.TransformPositionNoScale(MountsCm[i]) - Up * ContactDropCm[i] + G.Normal * 2.0;
		const FVector Heading = Forward.RotateAngleAxis(SteerDeg[i], Up);
		G.Fwd = (Heading - G.Normal * (Heading | G.Normal)).GetSafeNormal();
		G.Side = (G.Normal ^ G.Fwd).GetSafeNormal();
		if ((G.Side | Right) < 0.0) G.Side = -G.Side;
		G.bDown = W.LoadN > 30.0;
	}
	if (bInset)
	{
		// The car as a plain outline over its wheels.
		const double F = MountsCm[0].X + 75.0, B = MountsCm[2].X - 75.0, H = FMath::Abs(MountsCm[0].Y) + 8.0;
		const FVector Corners[4] = { FVector(F, -H, 0.0), FVector(F, H, 0.0), FVector(B, H, 0.0), FVector(B, -H, 0.0) };
		for (int32 k = 0; k < 4; ++k)
		{
			FVector2D P0, P1;
			Project(Body.TransformPositionNoScale(Corners[k]), P0);
			Project(Body.TransformPositionNoScale(Corners[(k + 1) % 4]), P1);
			Line(P0, P1, P(2.f), Faded(EdgeLine(), 0.45f));
		}
	}
	// The rings: the most each tyre can give, in every direction.
	double RingPx[4] = {};
	FVector2D GroundPx[4];
	bool bSeen[4] = {};
	for (int32 i = 0; i < 4; ++i)
	{
		const FWheel& W = Wheels[i];
		const FAt& G = At[i];
		bSeen[i] = Project(G.Contact, GroundPx[i]);
		if (!bSeen[i] || !G.bDown) continue;
		const FLinearColor Edge = W.Share >= AtLimit ? LimitRed() : EdgeLine();
		FVector2D Last;
		bool bLast = false;
		// A bigger ring on the screen takes more corners to look round.
		const int32 RingSteps = FMath::Clamp(FMath::RoundToInt32(12.0 + FMath::Max(W.LimitForwardN, W.LimitSideN) * RingCmPerN / 100.0 * PxPerM / Scale / 7.0), MinRingSteps, MaxRingSteps);
		for (int32 k = 0; k <= RingSteps; ++k)
		{
			const double T = UE_DOUBLE_TWO_PI * k / RingSteps, C = FMath::Cos(T), S = FMath::Sin(T);
			const double R = LimitToward(C, S, W.LimitForwardN, W.LimitSideN) * RingCmPerN;
			FVector2D Now;
			const bool bNow = Project(G.Contact + (G.Fwd * C + G.Side * S) * R, Now);
			if (bNow && bLast)
			{
				Triangle(GroundPx[i], Last, Now, Dark(0.28f), Dark(0.28f), Dark(0.28f));
				// The dark rim: no soft edge of its own, the shade inside and the line hide it.
				const FVector2D D = (Now - Last).GetSafeNormal(), N = FVector2D(-D.Y, D.X) * 3.0 * Pen;
				Triangle(Last + N, Now + N, Now - N, Dark(0.35f), Dark(0.35f), Dark(0.35f));
				Triangle(Last + N, Now - N, Last - N, Dark(0.35f), Dark(0.35f), Dark(0.35f));
				Line(Last, Now, 3.2f * Pen, Edge);
			}
			if (bNow) RingPx[i] = FMath::Max(RingPx[i], FVector2D::Distance(Now, GroundPx[i]));
			Last = Now;
			bLast = bNow;
		}
		// The slip angle: the wedge between where the wheel points and where it goes.
		const float Fade = static_cast<float>(FMath::SmoothStep(1.5, 4.0, FMath::Abs(W.SlipDeg)));
		if (Fade > 0.01f)
		{
			const double R = 0.8 * W.LimitForwardN * RingCmPerN;
			const int32 Steps = FMath::Clamp(FMath::CeilToInt32(FMath::Abs(W.SlipDeg) / 6.0), 1, 16);
			const FLinearColor Fill = Faded(EdgeLine(), 0.32f * Fade), Side = Faded(EdgeLine(), 0.7f * Fade);
			FVector2D From;
			bool bFrom = Project(G.Contact + G.Fwd * R, From);
			if (bFrom) Line(GroundPx[i], From, 2.f * Pen, Side);
			for (int32 k = 1; k <= Steps; ++k)
			{
				const double T = FMath::DegreesToRadians(W.SlipDeg * k / Steps);
				FVector2D To;
				const bool bTo = Project(G.Contact + (G.Fwd * FMath::Cos(T) + G.Side * FMath::Sin(T)) * R, To);
				if (bFrom && bTo) Triangle(GroundPx[i], From, To, Fill, Fill, Fill);
				if (k == Steps && bTo) Line(GroundPx[i], To, 2.f * Pen, Side);
				From = To;
				bFrom = bTo;
			}
		}
	}
	// The load bars, with a mark at the car's parked load, and the grip arrows over them.
	for (int32 i = 0; i < 4; ++i)
	{
		if (!bSeen[i]) continue;
		const FWheel& W = Wheels[i];
		const FAt& G = At[i];
		const FVector Foot = G.Contact + Right * ((i & 1) ? BarOutCm : -BarOutCm);
		FVector2D P0, P1, P2;
		if (Project(Foot, P0) && Project(Foot + Up * (W.LoadN * BarCmPerN), P1) && Project(Foot + Up * (WeightOnWheelN[i] * BarCmPerN), P2))
		{
			const FVector2D Along = (P2 - P0).GetSafeNormal();
			const FVector2D Across(-Along.Y, Along.X);
			Line(P0, (P1 - P0).SizeSquared() > (P2 - P0).SizeSquared() ? P1 + Along * P(2.f) : P2, 15.f * Pen, Dark(0.5f));
			if (G.bDown) Line(P0, P1, 10.f * Pen, EdgeLine());
			Line(P2 - Across * 13.0 * Pen, P2 + Across * 13.0 * Pen, 3.5f * Pen, LaneAmber());
		}
		if (G.bDown) Arrow(G.Contact, G.Contact + (G.Fwd * W.ForwardN + G.Side * W.SideN) * RingCmPerN, 9.f * Pen, ShareColor(W.Share));
	}
	auto Add = [&](int32 Key, const FVector& World, const FVector2D& Way, double Gap) -> FPlate*
	{
		FVector2D Px;
		if (!bLabels || !Project(World, Px)) return nullptr;
		if (Px.X < 0.0 || Px.Y < 0.0 || Px.X > Canvas->ClipX || Px.Y > Canvas->ClipY) return nullptr;
		FPlate& Plate = Plates.AddDefaulted_GetRef();
		Plate.Key = Key;
		Plate.Anchor = Px;
		Plate.Way = Way;
		Plate.Gap = Gap;
		Plate.Depth = FVector::Dist(World, Eye);
		return &Plate;
	};
	// The air: downforce pushes on each axle, drag pulls at the tail.
	const double RoofCm = CentreOfMassCm.Z + 75.0;
	for (int32 a = 0; a < 2; ++a)
	{
		if (DownforceN[a] < MinAirN) continue;
		const FVector To = Body.TransformPositionNoScale(FVector(MountsCm[a * 2].X, 0.0, RoofCm));
		const FVector From = To + Up * (DownforceN[a] * BarCmPerN * AirScale);
		Arrow(From, To, 10.f * Pen, SkyBlue());
	}
	if (DragLocalN.Size() > MinAirN)
	{
		const FVector Tail = Body.TransformPositionNoScale(FVector(MountsCm[2].X - 80.0, 0.0, CentreOfMassCm.Z + 10.0));
		const FVector To = Tail + Body.TransformVectorNoScale(DragLocalN) * (BarCmPerN * AirScale);
		Arrow(Tail, To, 10.f * Pen, SkyBlue());
	}
	// All of it together, at the centre of mass.
	const FVector TotalTo = Mass + Body.TransformVectorNoScale(TotalLocalN) * (RingCmPerN * TotalScale);
	Arrow(Mass, TotalTo, 13.f * Pen, EdgeLine());
	for (const double R : { 9.0, 6.0 })
	{
		const FLinearColor C = R > 7.0 ? Dark(0.7f) : EdgeLine();
		for (int32 k = 0; k < 16; ++k)
		{
			const double T0 = UE_DOUBLE_TWO_PI * k / 16, T1 = UE_DOUBLE_TWO_PI * (k + 1) / 16;
			Triangle(Middle, Middle + FVector2D(FMath::Cos(T0), FMath::Sin(T0)) * R * Pen, Middle + FVector2D(FMath::Cos(T1), FMath::Sin(T1)) * R * Pen, C, C, C);
		}
	}
	// Where the car is on the screen: no label lies on it.
	CarBox = FBox2D(ForceInit);
	for (int32 k = 0; k < 8; ++k)
	{
		const FVector Corner((k & 1) ? MountsCm[0].X + 70.0 : MountsCm[2].X - 70.0, ((k & 2) ? 1.0 : -1.0) * (FMath::Abs(MountsCm[0].Y) + 15.0), (k & 4) ? CentreOfMassCm.Z + 70.0 : 0.0);
		FVector2D Px;
		if (Project(Body.TransformPositionNoScale(Corner), Px)) CarBox += Px;
	}
	FVector2D GroundMiddle;
	const bool bGround = Project((At[0].Contact + At[1].Contact + At[2].Contact + At[3].Contact) * 0.25, GroundMiddle);
	for (int32 i = 0; i < 4; ++i)
	{
		const FWheel& W = Wheels[i];
		if (!bSeen[i] || !At[i].bDown || !bGround) continue;
		// Past the ring, away from the middle of the four tyres on the screen: a far tyre's label goes above it and
		// a near one's below, so from low behind the car a front label does not land on a rear ring.
		FVector2D Away = GroundPx[i] - GroundMiddle;
		Away = FVector2D(Away.X, Away.Y * 2.5).GetSafeNormal();
		if (Away.IsNearlyZero()) Away = FVector2D((i & 1) ? 1.0 : -1.0, 0.0);
		FPlate* Plate = Add(i, At[i].Contact, Away, FMath::Min(RingPx[i], static_cast<double>(P(220.f))) + P(12.f));
		if (!Plate) continue;
		// At the tyre only its load; the rest stands in the list (DrawList), off the car.
		Plate->Rows.Add({ ForceText(W.ShownLoadN, Units), EdgeLine(), 42.f });
	}
}

void FOsdsPhysicsView::DrawPlates(double Dt)
{
	// The nearest label keeps its place; one behind it moves up until it is clear.
	Plates.Sort([](const FPlate& A, const FPlate& B) { return A.Depth < B.Depth; });
	TArray<FBox2D> Taken;
	TSet<int32> Used;
	TArray<FVector2D, TInlineAllocator<8>> Tops;
	for (const FPlate& Plate : Plates)
	{
		double W = 0.0, H = P(10.f);
		for (const FRow& Row : Plate.Rows)
		{
			// One width for a tyre's lines, whatever the digits.
			W = FMath::Max(W, Measure(OsdsSpeedUnits::Get() == EOsdsSpeedUnits::Mph ? FString(TEXT("0000 lb")) : Row.Text, Row.Px).X);
			H += P(Row.Px + 3.f);
		}
		const FVector2D Half((W + P(22.f)) * 0.5, H * 0.5);
		FVector2D Centre = Plate.Anchor + Plate.Way * (Plate.Gap + FMath::Abs(Plate.Way.X) * Half.X + FMath::Abs(Plate.Way.Y) * Half.Y);
		// Off the car, the shorter way out on the label's own side (not where the car fills the picture: at the wheel).
		const FVector2D CarSize = CarBox.bIsValid ? CarBox.GetSize() : FVector2D::ZeroVector;
		if (CarBox.bIsValid && CarSize.X < 0.6 * Canvas->ClipX && CarSize.Y < 0.6 * Canvas->ClipY && CarBox.Intersect(FBox2D(Centre - Half, Centre + Half)))
		{
			const double X = Plate.Way.X < 0.0 ? CarBox.Min.X - Half.X - P(6.f) : CarBox.Max.X + Half.X + P(6.f);
			const double Y = Plate.Way.Y < 0.0 ? CarBox.Min.Y - Half.Y - P(6.f) : CarBox.Max.Y + Half.Y + P(6.f);
			if (FMath::Abs(X - Centre.X) < FMath::Abs(Y - Centre.Y)) Centre.X = X;
			else Centre.Y = Y;
		}
		Centre.X = FMath::Clamp(Centre.X, Half.X + P(8.f), Canvas->ClipX - Half.X - P(8.f));
		Centre.Y = FMath::Clamp(Centre.Y, Half.Y + P(8.f), Canvas->ClipY - Half.Y - P(8.f));
		for (int32 Try = 0; Try < 8; ++Try)
		{
			const FBox2D Mine(Centre - Half, Centre + Half);
			const FBox2D* Hit = Taken.FindByPredicate([&Mine](const FBox2D& B) { return B.Intersect(Mine); });
			if (!Hit) break;
			Centre.Y = Plate.Way.Y < 0.0 ? Hit->Min.Y - Half.Y - P(5.f) : Hit->Max.Y + Half.Y + P(5.f);
		}
		Taken.Add(FBox2D(Centre - Half, Centre + Half));
		Used.Add(Plate.Key);
		// The label glides to its place beside the car; after a cut it is there at once.
		const FVector2D Want = Centre - Plate.Anchor;
		FVector2D Offset = Want;
		if (const FVector2D* Kept = PlateOffsets.Find(Plate.Key); Kept && !bCut) Offset = FVector2D(Follow(Kept->X, Want.X, Dt, 0.15), Follow(Kept->Y, Want.Y, Dt, 0.15));
		PlateOffsets.Add(Plate.Key, Offset);
		const FVector2D At = Plate.Anchor + Offset;
		Box(At - Half, At + Half, Dark(0.62f));
		Tops.Add(FVector2D(At.X, At.Y - Half.Y + P(5.f)));
	}
	// All the plates in one batch, then all the words.
	Flush();
	for (int32 i = 0; i < Plates.Num(); ++i)
	{
		double Y = Tops[i].Y;
		for (const FRow& Row : Plates[i].Rows)
		{
			Text(Row.Text, Row.Px, static_cast<float>(Tops[i].X), static_cast<float>(Y), Row.Color);
			Y += P(Row.Px + 3.f);
		}
	}
	for (auto It = PlateOffsets.CreateIterator(); It; ++It) if (!Used.Contains(It.Key())) It.RemoveCurrent();
}

void FOsdsPhysicsView::DrawList()
{
	// What belongs to the whole car, in one quiet place at the left, big enough for a phone.
	const EOsdsSpeedUnits Units = OsdsSpeedUnits::Get();
	double SlipDeg = 0.0, TreadC = -100.0;
	for (const FWheel& W : Wheels)
	{
		SlipDeg = FMath::Max(SlipDeg, W.ShownSlipDeg);
		TreadC = FMath::Max(TreadC, W.ShownTreadC);
	}
	TArray<FRow, TInlineAllocator<6>> Rows;
	Rows.Add({ TotalText(ShownTotalN, MassKg), EdgeLine() });
	Rows.Add({ FString::Printf(TEXT("SLIP %.0f\u00B0"), FMath::Min(SlipDeg, 90.0)), EdgeLine() });
	Rows.Add({ TEXT("TYRES ") + TempText(TreadC, Units), EdgeLine() });
	if (ShownDownforceN[0] + ShownDownforceN[1] > 2.0 * MinAirN) Rows.Add({ TEXT("DOWNFORCE ") + ForceText(ShownDownforceN[0] + ShownDownforceN[1], Units), SkyBlue() });
	if (ShownDragN > MinAirN) Rows.Add({ TEXT("DRAG ") + ForceText(ShownDragN, Units), SkyBlue() });
	const FString Wake = WakeText(DragShare);
	if (!Wake.IsEmpty()) Rows.Add({ Wake, LaneAmber() });
	const float Px = 44.f, Step = P(Px + 8.f), Left = P(48.f), Top = P(330.f);
	float Wide = P(400.f);
	for (const FRow& Row : Rows) Wide = FMath::Max<float>(Wide, Measure(Row.Text, Px).X);
	Box(FVector2D(Left, Top), FVector2D(Left + Wide + P(40.f), Top + Rows.Num() * Step + P(18.f)), Dark(0.62f));
	Flush();
	float Y = Top + P(8.f);
	for (const FRow& Row : Rows)
	{
		Text(Row.Text, Px, Left + P(20.f) + Measure(Row.Text, Px).X * 0.5f, Y, Row.Color);
		Y += Step;
	}
}

void FOsdsPhysicsView::DrawLegend()
{
	const TPair<FString, FLinearColor> Items[] = {
		TPair<FString, FLinearColor>(TEXT("RING: GRIP LIMIT"), EdgeLine()), TPair<FString, FLinearColor>(TEXT("ARROW: GRIP USED"), LaneAmber()),
		TPair<FString, FLinearColor>(TEXT("BAR: TYRE LOAD"), EdgeLine()), TPair<FString, FLinearColor>(TEXT("RED: SLIDING"), FLinearColor(FColor(0xFF, 0x7A, 0x6E))) };
	const float Px = 28.f, Gap = P(44.f);
	float W = -Gap;
	for (const auto& Item : Items) W += Measure(Item.Key, Px).X + Gap;
	float X = (Canvas->ClipX - W) * 0.5f;
	// Under the place of the GPS's turn sign.
	const float Y = P(190.f);
	Box(FVector2D(X - P(20.f), Y - P(8.f)), FVector2D(X + W + P(20.f), Y + P(Px + 12.f)), Dark(0.62f));
	Flush();
	for (const auto& Item : Items)
	{
		const float Own = Measure(Item.Key, Px).X;
		Text(Item.Key, Px, X + Own * 0.5f, Y, Item.Value);
		X += Own + Gap;
	}
}

void FOsdsPhysicsView::Draw(AOsdsHUD& Hud)
{
	const double Began = FPlatformTime::Seconds();
	Canvas = Hud.Canvas;
	const UWorld* World = Hud.GetWorld();
	const AOsdsVehicle* Car = Cast<AOsdsVehicle>(Hud.PlayerOwner ? Hud.PlayerOwner->GetPawn() : nullptr);
	if (!Canvas || !World || !Car || !Car->GetVehicleMovement()) return;
	Scale = Canvas->ClipY / 1080.f;
	// Game time: 0 in a pause (the picture holds), and the film's even step.
	const double Dt = World->IsPaused() ? 0.0 : World->GetDeltaSeconds();
	OnForS += Dt;
	Sample(*Car, Dt);
	const double Sampled = FPlatformTime::Seconds();
	const FTransform Body(Car->GetActorQuat(), Car->GetActorLocation());

	const AOsdsPlayerCameraManager* Camera = Cast<AOsdsPlayerCameraManager>(Hud.PlayerOwner->PlayerCameraManager);
	const bool bFilmAngle = FOsdsFilmCamera::IsOn() && !FOsdsFilmCamera::IsPlayerView();
	bInset = !bFilmAngle && Camera && (Camera->GetShownView() == EOsdsView::Driver || Camera->GetShownView() == EOsdsView::Hood);
	if (bInset)
	{
		InsetBody = Body;
		InsetCentre = FVector2D(P(250.f), Canvas->ClipY * 0.5 - P(10.f));
		const FVector2D Half(P(205.f), P(200.f));
		Box(InsetCentre - Half, InsetCentre + Half, Dark(0.62f));
	}
	else if (Canvas->SceneView)
	{
		// A cut: the eye jumped against the car.
		const FVector EyeLocal = Body.InverseTransformPositionNoScale(FVector(Canvas->SceneView->ViewLocation));
		bCut = FVector::Dist(EyeLocal, LastEyeLocal) > 400.0;
		LastEyeLocal = EyeLocal;
	}
	Plates.Reset();
	DrawCar(Body);
	Flush();
	const double Drawn = FPlatformTime::Seconds();
	DrawPlates(Dt);
	if (!bInset) DrawList();
	if (CVarHudPhysics.GetValueOnGameThread() >= 2 || (!bFilmAngle && OnForS < LegendS)) DrawLegend();

	const double Ms = (FPlatformTime::Seconds() - Began) * 1000.0;
	CostSumMs += Ms;
	SampleSumMs += (Sampled - Began) * 1000.0;
	ShapesSumMs += (Drawn - Sampled) * 1000.0;
	CostMaxMs = FMath::Max(CostMaxMs, Ms);
	++CostFrames;
	CostLogS += Dt;
	if (CostLogS >= 5.0)
	{
		UE_LOG(LogOsdsPhysicsView, Display, TEXT("PHYSVIEW cost on the game thread: mean %.3f ms (reading %.3f, shapes %.3f, labels %.3f), most %.3f ms over %d frames"),
			CostSumMs / CostFrames, SampleSumMs / CostFrames, ShapesSumMs / CostFrames, (CostSumMs - SampleSumMs - ShapesSumMs) / CostFrames, CostMaxMs, CostFrames);
		CostSumMs = SampleSumMs = ShapesSumMs = CostMaxMs = CostLogS = 0.0;
		CostFrames = 0;
	}
}
