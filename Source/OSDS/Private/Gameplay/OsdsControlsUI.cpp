// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsControlsUI.h"

#include "Gameplay/OsdsDriveHints.h"
#include "Gameplay/OsdsPauseMenu.h"
#include "Gameplay/OsdsUiPanel.h"

#include "Fonts/FontMeasure.h"
#include "Framework/Application/SlateApplication.h"
#include "HAL/PlatformTime.h"
#include "Rendering/DrawElements.h"
#include "Widgets/Layout/SBorder.h"
#include "Widgets/Layout/SBox.h"
#include "Widgets/Layout/SScrollBox.h"
#include "Widgets/Layout/SWidgetSwitcher.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/SOverlay.h"
#include "Widgets/Text/STextBlock.h"

/** The drawn controller and keyboard. Plain shapes, no maker's marks. */
namespace OsdsControlsPaint
{
	/** The picture's own size, pixels at 1080p. */
	constexpr float PictureW = 828.f;
	constexpr float PictureH = 420.f;
	/** Pages narrower than this have no room for the picture beside a readable list (16:10 is 1728). */
	constexpr float NarrowBelow = 1700.f;
	/** The panel at the right: the picture and the words, or the words alone. */
	float PanelWidth(bool bNarrow) { return bNarrow ? 480.f : PictureW + 60.f; }

	struct FPen
	{
		const FGeometry& G;
		FSlateWindowElementList& Out;
		int32 Layer;

		void Box(float X, float Y, float W, float H, float Radius, const FLinearColor& Fill, const FLinearColor& Edge, int32 Up) const
		{
			FSlateDrawElement::MakeBox(Out, Layer + Up, G.ToPaintGeometry(FVector2f(W, H), FSlateLayoutTransform(FVector2f(X, Y))),
				OsdsTheme::RoundedBrush(Fill, Radius, Edge, 2.f), ESlateDrawEffect::None, FLinearColor::White);
		}
		void Dot(float X, float Y, float Radius, const FLinearColor& Fill, const FLinearColor& Edge, int32 Up) const
		{
			Box(X - Radius, Y - Radius, 2.f * Radius, 2.f * Radius, Radius, Fill, Edge, Up);
		}
		/** Words at X (Along 0: from there, 0.5: about it, 1: up to it), Y the middle. Returns their width. */
		float Say(const FString& Words, OsdsTheme::EWeight Weight, float Px, float X, float Y, float Along, const FLinearColor& Color, int32 Up) const
		{
			const FSlateFontInfo Face = OsdsTheme::Font(Weight, Px);
			const auto Size = FSlateApplication::Get().GetRenderer()->GetFontMeasureService()->Measure(Words, Face);
			const float W = static_cast<float>(Size.X), H = static_cast<float>(Size.Y);
			FSlateDrawElement::MakeText(Out, Layer + Up, G.ToPaintGeometry(FVector2f(W + 2.f, H), FSlateLayoutTransform(FVector2f(X - Along * W, Y - 0.5f * H))),
				Words, Face, ESlateDrawEffect::None, Color);
			return W;
		}
		void Line(float X0, float Y0, float X1, float Y1, const FLinearColor& Color, float Thickness, int32 Up) const
		{
			const TArray<FVector2f> Points = { FVector2f(X0, Y0), FVector2f(X1, Y1) };
			FSlateDrawElement::MakeLines(Out, Layer + Up, G.ToPaintGeometry(), Points, ESlateDrawEffect::None, Color, true, Thickness);
		}
	};

	/** A button of the picture: where it is, and its label's side and line. */
	struct FPart
	{
		FKey Key;
		const TCHAR* Label;
		float X, Y;
		bool bRight;
		int32 Line;
	};

	const TArray<FPart>& Parts()
	{
		static const TArray<FPart> All = {
			{ EKeys::Gamepad_LeftTriggerAxis, TEXT("LT"), 318.f, 46.f, false, 0 },
			{ EKeys::Gamepad_LeftShoulder, TEXT("LB"), 318.f, 88.f, false, 1 },
			{ EKeys::Gamepad_Special_Left, TEXT("View"), 382.f, 152.f, false, 2 },
			{ EKeys::Gamepad_LeftX, TEXT("Stick"), 318.f, 186.f, false, 3 },
			{ EKeys::Gamepad_LeftThumbstick, TEXT("Stick click"), 318.f, 186.f, false, 4 },
			{ EKeys::Gamepad_DPad_Up, TEXT("Up"), 364.f, 238.f, false, 5 },
			{ EKeys::Gamepad_DPad_Left, TEXT("Left"), 340.f, 262.f, false, 6 },
			{ EKeys::Gamepad_DPad_Down, TEXT("Down"), 364.f, 286.f, false, 7 },
			{ EKeys::Gamepad_DPad_Right, TEXT("Right"), 388.f, 262.f, false, 8 },
			{ EKeys::Gamepad_RightTriggerAxis, TEXT("RT"), 510.f, 46.f, true, 0 },
			{ EKeys::Gamepad_RightShoulder, TEXT("RB"), 510.f, 88.f, true, 1 },
			{ EKeys::Gamepad_Special_Right, TEXT("Menu"), 446.f, 152.f, true, 2 },
			{ EKeys::Gamepad_FaceButton_Top, TEXT("Y"), 510.f, 158.f, true, 3 },
			{ EKeys::Gamepad_FaceButton_Right, TEXT("B"), 538.f, 186.f, true, 4 },
			{ EKeys::Gamepad_FaceButton_Left, TEXT("X"), 482.f, 186.f, true, 5 },
			{ EKeys::Gamepad_FaceButton_Bottom, TEXT("A"), 510.f, 214.f, true, 6 },
			{ EKeys::Gamepad_RightX, TEXT("Stick"), 464.f, 262.f, true, 7 },
			{ EKeys::Gamepad_RightThumbstick, TEXT("Stick click"), 464.f, 262.f, true, 8 },
		};
		return All;
	}

	void Controller(const FPen& Pen, int32 Marked)
	{
		using namespace OsdsTheme;
		const FLinearColor Shell(0.045f, 0.05f, 0.055f, 1.f), Part(0.16f, 0.175f, 0.19f, 1.f), Edge = Mist().CopyWithNewOpacity(0.7f);
		const FLinearColor Ink(FColor(0x10, 0x14, 0x16));
		auto IsMarked = [Marked](const FKey& Key) { return Marked != INDEX_NONE && OsdsControls::RowOfKey(Key) == Marked; };
		auto Paint = [&](const FKey& Key, const FLinearColor& Fill) { return IsMarked(Key) ? Amber() : Fill; };

		// The grips under the body, then the body.
		Pen.Box(262.f, 150.f, 92.f, 236.f, 44.f, Shell, Edge, 0);
		Pen.Box(474.f, 150.f, 92.f, 236.f, 44.f, Shell, Edge, 0);
		Pen.Box(262.f, 112.f, 304.f, 206.f, 58.f, Shell, Edge, 0);
		Pen.Box(290.f, 26.f, 56.f, 40.f, 12.f, Paint(EKeys::Gamepad_LeftTriggerAxis, Part), Edge, 1);
		Pen.Box(482.f, 26.f, 56.f, 40.f, 12.f, Paint(EKeys::Gamepad_RightTriggerAxis, Part), Edge, 1);
		Pen.Box(278.f, 76.f, 80.f, 24.f, 9.f, Paint(EKeys::Gamepad_LeftShoulder, Part), Edge, 1);
		Pen.Box(470.f, 76.f, 80.f, 24.f, 9.f, Paint(EKeys::Gamepad_RightShoulder, Part), Edge, 1);

		// The labels' lines, under the buttons.
		for (const FPart& P : Parts())
		{
			const float LabelY = 22.f + 47.f * P.Line;
			Pen.Line(P.bRight ? 596.f : 232.f, LabelY, P.X, P.Y, IsMarked(P.Key) ? Amber() : Mist().CopyWithNewOpacity(0.4f), IsMarked(P.Key) ? 3.f : 1.5f, 1);
		}

		// Sticks: the ring steers or looks, the cap clicks.
		for (const bool bRight : { false, true })
		{
			const float X = bRight ? 464.f : 318.f, Y = bRight ? 262.f : 186.f;
			Pen.Dot(X, Y, 31.f, Paint(bRight ? EKeys::Gamepad_RightX : EKeys::Gamepad_LeftX, Part), Edge, 2);
			Pen.Dot(X, Y, 18.f, Paint(bRight ? EKeys::Gamepad_RightThumbstick : EKeys::Gamepad_LeftThumbstick, Shell), Edge, 2);
		}
		for (const FPart& P : Parts())
		{
			const bool bWay = P.Key == EKeys::Gamepad_DPad_Up || P.Key == EKeys::Gamepad_DPad_Down || P.Key == EKeys::Gamepad_DPad_Left || P.Key == EKeys::Gamepad_DPad_Right;
			if (bWay) Pen.Box(P.X - 12.f, P.Y - 12.f, 24.f, 24.f, 4.f, Paint(P.Key, Part), Edge, 2);
		}
		Pen.Dot(382.f, 152.f, 11.f, Paint(EKeys::Gamepad_Special_Left, Part), Edge, 2);
		Pen.Dot(446.f, 152.f, 11.f, Paint(EKeys::Gamepad_Special_Right, Part), Edge, 2);
		const TPair<FKey, FLinearColor> Faces[] = { { EKeys::Gamepad_FaceButton_Bottom, PadA() }, { EKeys::Gamepad_FaceButton_Right, PadB() },
			{ EKeys::Gamepad_FaceButton_Left, PadX() }, { EKeys::Gamepad_FaceButton_Top, PadY() } };
		for (const TPair<FKey, FLinearColor>& Face : Faces)
		{
			const FPart* P = Parts().FindByPredicate([&Face](const FPart& In) { return In.Key == Face.Key; });
			if (!P) continue;
			Pen.Dot(P->X, P->Y, 16.f, Face.Value, IsMarked(Face.Key) ? Amber() : Edge, 2);
			Pen.Say(P->Label, EWeight::Black, 19.f, P->X, P->Y, 0.5f, Ink, 3);
		}
		for (const bool bRight : { false, true })
		{
			const FKey Trigger = bRight ? EKeys::Gamepad_RightTriggerAxis : EKeys::Gamepad_LeftTriggerAxis, Bumper = bRight ? EKeys::Gamepad_RightShoulder : EKeys::Gamepad_LeftShoulder;
			Pen.Say(bRight ? TEXT("RT") : TEXT("LT"), EWeight::Black, 18.f, bRight ? 510.f : 318.f, 46.f, 0.5f, IsMarked(Trigger) ? Ink : White(), 3);
			Pen.Say(bRight ? TEXT("RB") : TEXT("LB"), EWeight::Black, 16.f, bRight ? 510.f : 318.f, 88.f, 0.5f, IsMarked(Bumper) ? Ink : White(), 3);
		}

		// What each one does now.
		for (const FPart& P : Parts())
		{
			const float LabelY = 22.f + 47.f * P.Line;
			const int32 Does = OsdsControls::RowOfKey(P.Key);
			const bool bStick = P.Key == EKeys::Gamepad_LeftX || P.Key == EKeys::Gamepad_RightX;
			const FString Words = Does != INDEX_NONE ? OsdsControls::Rows()[Does].Short : bStick ? FString(TEXT("Look around")) : FString(TEXT("Not used"));
			const FLinearColor Color = IsMarked(P.Key) ? Amber() : Does != INDEX_NONE || bStick ? White() : Mist().CopyWithNewOpacity(0.6f);
			const FString Label(P.Label);
			if (P.bRight)
			{
				const float W = Pen.Say(Label, EWeight::Black, 18.f, 604.f, LabelY, 0.f, Mist(), 3);
				Pen.Say(Words, EWeight::SemiBold, 18.f, 604.f + W + 9.f, LabelY, 0.f, Color, 3);
			}
			else
			{
				const float W = Pen.Say(Label, EWeight::Black, 18.f, 224.f, LabelY, 1.f, Mist(), 3);
				Pen.Say(Words, EWeight::SemiBold, 18.f, 224.f - W - 9.f, LabelY, 1.f, Color, 3);
			}
		}
	}

	struct FCap
	{
		FKey Key;
		const TCHAR* Label;
		float X, Row, W;
	};

	/** The keys of a US keyboard, in units of one key (15 across, 6 rows). */
	const TArray<FCap>& Caps()
	{
		static const TArray<FCap> All = []()
		{
			TArray<FCap> Out;
			auto Run = [&Out](float X, float KeyRow, std::initializer_list<TPair<FKey, const TCHAR*>> Keys)
			{
				for (const TPair<FKey, const TCHAR*>& K : Keys) { Out.Add({ K.Key, K.Value, X, KeyRow, 1.f }); X += 1.f; }
			};
			using P = TPair<FKey, const TCHAR*>;
			Run(0.f, 0.f, { P(EKeys::Escape, TEXT("Esc")) });
			Run(2.f, 0.f, { P(EKeys::F1, TEXT("F1")), P(EKeys::F2, TEXT("F2")), P(EKeys::F3, TEXT("F3")), P(EKeys::F4, TEXT("F4")), P(EKeys::F5, TEXT("F5")), P(EKeys::F6, TEXT("F6")),
				P(EKeys::F7, TEXT("F7")), P(EKeys::F8, TEXT("F8")), P(EKeys::F9, TEXT("F9")), P(EKeys::F10, TEXT("F10")), P(EKeys::F11, TEXT("F11")), P(EKeys::F12, TEXT("F12")) });
			Run(0.f, 1.f, { P(EKeys::Tilde, TEXT("`")), P(EKeys::One, TEXT("1")), P(EKeys::Two, TEXT("2")), P(EKeys::Three, TEXT("3")), P(EKeys::Four, TEXT("4")), P(EKeys::Five, TEXT("5")),
				P(EKeys::Six, TEXT("6")), P(EKeys::Seven, TEXT("7")), P(EKeys::Eight, TEXT("8")), P(EKeys::Nine, TEXT("9")), P(EKeys::Zero, TEXT("0")), P(EKeys::Hyphen, TEXT("-")), P(EKeys::Equals, TEXT("=")) });
			Out.Add({ EKeys::BackSpace, TEXT("Back"), 13.f, 1.f, 2.f });
			Out.Add({ EKeys::Tab, TEXT("Tab"), 0.f, 2.f, 1.5f });
			Run(1.5f, 2.f, { P(EKeys::Q, TEXT("Q")), P(EKeys::W, TEXT("W")), P(EKeys::E, TEXT("E")), P(EKeys::R, TEXT("R")), P(EKeys::T, TEXT("T")), P(EKeys::Y, TEXT("Y")), P(EKeys::U, TEXT("U")),
				P(EKeys::I, TEXT("I")), P(EKeys::O, TEXT("O")), P(EKeys::P, TEXT("P")), P(EKeys::LeftBracket, TEXT("[")), P(EKeys::RightBracket, TEXT("]")) });
			Out.Add({ EKeys::Backslash, TEXT("\\"), 13.5f, 2.f, 1.5f });
			Out.Add({ EKeys::CapsLock, TEXT("Caps"), 0.f, 3.f, 1.75f });
			Run(1.75f, 3.f, { P(EKeys::A, TEXT("A")), P(EKeys::S, TEXT("S")), P(EKeys::D, TEXT("D")), P(EKeys::F, TEXT("F")), P(EKeys::G, TEXT("G")), P(EKeys::H, TEXT("H")), P(EKeys::J, TEXT("J")),
				P(EKeys::K, TEXT("K")), P(EKeys::L, TEXT("L")), P(EKeys::Semicolon, TEXT(";")), P(EKeys::Apostrophe, TEXT("'")) });
			Out.Add({ EKeys::Enter, TEXT("Enter"), 12.75f, 3.f, 2.25f });
			Out.Add({ EKeys::LeftShift, TEXT("Shift"), 0.f, 4.f, 1.75f });
			Run(1.75f, 4.f, { P(EKeys::Z, TEXT("Z")), P(EKeys::X, TEXT("X")), P(EKeys::C, TEXT("C")), P(EKeys::V, TEXT("V")), P(EKeys::B, TEXT("B")), P(EKeys::N, TEXT("N")), P(EKeys::M, TEXT("M")),
				P(EKeys::Comma, TEXT(",")), P(EKeys::Period, TEXT(".")), P(EKeys::Slash, TEXT("/")) });
			Out.Add({ EKeys::RightShift, TEXT("Shift"), 11.75f, 4.f, 1.25f });
			Run(13.f, 4.f, { P(EKeys::Up, TEXT("Up")) });
			Out.Add({ EKeys::LeftControl, TEXT("Ctrl"), 0.f, 5.f, 1.5f });
			Out.Add({ EKeys::LeftAlt, TEXT("Alt"), 1.5f, 5.f, 1.5f });
			Out.Add({ EKeys::SpaceBar, TEXT("Space"), 3.f, 5.f, 6.f });
			Out.Add({ EKeys::RightAlt, TEXT("Alt"), 9.f, 5.f, 1.5f });
			Out.Add({ EKeys::RightControl, TEXT("Ctrl"), 10.5f, 5.f, 1.5f });
			Run(12.f, 5.f, { P(EKeys::Left, TEXT("Left")), P(EKeys::Down, TEXT("Down")), P(EKeys::Right, TEXT("Right")) });
			return Out;
		}();
		return All;
	}

	void Keyboard(const FPen& Pen, int32 Marked)
	{
		using namespace OsdsTheme;
		const FLinearColor Free(0.045f, 0.05f, 0.055f, 1.f), Edge = Mist().CopyWithNewOpacity(0.35f), Ink(FColor(0x10, 0x14, 0x16));
		const float Unit = PictureW / 15.f, Tall = 62.f;
		for (const FCap& Cap : Caps())
		{
			const int32 Does = Cap.Key == EKeys::Escape ? OsdsControls::FindRow(TEXT("ToggleAtlas"), OsdsControls::EDevice::Keyboard) : OsdsControls::RowOfKey(Cap.Key);
			const bool bUsed = Does != INDEX_NONE, bMarked = bUsed && Does == Marked;
			const FLinearColor Light(0.72f, 0.75f, 0.78f, 1.f);
			Pen.Box(Cap.X * Unit + 2.f, 12.f + Cap.Row * Tall + 2.f, Cap.W * Unit - 4.f, Tall - 4.f, 7.f, bMarked ? Amber() : bUsed ? Light : Free, Edge, 1);
			const FString Label(Cap.Label);
			Pen.Say(Label, EWeight::Bold, Label.Len() > 1 ? 16.f : 21.f, (Cap.X + 0.5f * Cap.W) * Unit, 12.f + (Cap.Row + 0.5f) * Tall, 0.5f,
				bUsed ? Ink : Mist().CopyWithNewOpacity(0.6f), 2);
		}
	}
}

/** One line of the list: the words, and the key on a small plate at the right. */
class SOsdsControlLine : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SOsdsControlLine) : _Width(800.f) {}
		SLATE_ARGUMENT(FString, Words)
		SLATE_ATTRIBUTE(FText, Keys)
		SLATE_ATTRIBUTE(bool, Focused)
		SLATE_ATTRIBUTE(bool, Waiting)
		SLATE_ATTRIBUTE(float, Width)
		SLATE_EVENT(FSimpleDelegate, OnHover)
		SLATE_EVENT(FSimpleDelegate, OnClick)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs)
	{
		Focused = InArgs._Focused;
		OnHover = InArgs._OnHover;
		OnClick = InArgs._OnClick;
		const TAttribute<bool> F = Focused, W = InArgs._Waiting;
		ChildSlot
		[
			SNew(SBox).HeightOverride(48.f).WidthOverride_Lambda([Width = InArgs._Width]() { return FOptionalSize(Width.Get()); })
			[
				SNew(SBorder).Padding(FMargin(22.f, 0.f)).VAlign(VAlign_Center)
				.BorderImage_Lambda([F]() { return OsdsUiPanel::Brush(F.Get() ? OsdsUiPanel::EStyle::Aluminium : OsdsUiPanel::EStyle::Carbon, 8.f); })
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)
					[
						SNew(STextBlock).Text(FText::FromString(InArgs._Words)).Font(OsdsTheme::Font(OsdsTheme::EWeight::Bold, 24.f))
						.ColorAndOpacity_Lambda([F]() { return FSlateColor(F.Get() ? OsdsTheme::Engraved() : OsdsTheme::White()); })
					]
					+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(14.f, 0.f, 0.f, 0.f)
					[
						SNew(STextBlock).Text(InArgs._Keys).Font(OsdsTheme::Font(OsdsTheme::EWeight::Black, 24.f))
						.ColorAndOpacity_Lambda([F, W]()
						{
							return FSlateColor(W.Get() ? FLinearColor(FColor(0x9A, 0x2A, 0x12)) : F.Get() ? OsdsTheme::Engraved() : OsdsTheme::Amber());
						})
					]
				]
			]
		];
	}

	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override
	{
		if (MouseEvent.GetEffectingButton() != EKeys::LeftMouseButton) return FReply::Unhandled();
		OnClick.ExecuteIfBound();
		return FReply::Handled();
	}
	OSDS_FOCUSABLE_ROW()

private:
	TAttribute<bool> Focused;
	FSimpleDelegate OnHover;
	FSimpleDelegate OnClick;
};

// ====================================================================== the page

void SOsdsControlsPage::Construct(const FArguments& InArgs)
{
	using namespace OsdsTheme;
	using OsdsControls::EDevice;
	OnBack = InArgs._OnBack;
	OnShowCard = InArgs._OnShowCard;
	View = InArgs._bPad ? EDevice::Pad : EDevice::Keyboard;
	const TSharedRef<SWidget> KeyList = BuildList(EDevice::Keyboard);
	const TSharedRef<SWidget> PadList = BuildList(EDevice::Pad);

	auto Side = [this](EDevice Device, const TCHAR* Label)
	{
		return SNew(SOsdsTab).Label(FText::FromString(Label))
			.Current_Lambda([this, Device]() { return View == Device; })
			.Focused_Lambda([]() { return false; })
			.OnClick_Lambda([this, Device]() { SetView(Device); });
	};
	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()[OsdsMenuBackdrop(1.f, true)]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(96.f, 48.f, 0.f, 0.f)
		[
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()[Text(TEXT("Controls"), EWeight::ExtraBold, 44.f, White())]
			+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 4.f, 0.f, 0.f)[Text(TEXT("Pick a line to change its button. Saved on this PC."), EWeight::Regular, 23.f, Mist())]
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Top).Padding(80.f, 142.f, 0.f, 0.f)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot().AutoWidth()[Side(EDevice::Pad, TEXT("Controller"))]
			+ SHorizontalBox::Slot().AutoWidth().Padding(8.f, 0.f, 0.f, 0.f)[Side(EDevice::Keyboard, TEXT("Keyboard"))]
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Fill).Padding(88.f, 222.f, 0.f, 112.f)
		[
			SNew(SWidgetSwitcher).WidgetIndex_Lambda([this]() { return ViewIndex(); })
			+ SWidgetSwitcher::Slot()[KeyList]
			+ SWidgetSwitcher::Slot()[PadList]
		]
		+ SOverlay::Slot().HAlign(HAlign_Right).VAlign(VAlign_Top).Padding(0.f, 150.f, 72.f, 0.f)
		[
			SNew(SBox).WidthOverride_Lambda([this]() { return FOptionalSize(OsdsControlsPaint::PanelWidth(IsNarrow())); })
			[
				SNew(SBorder).BorderImage(OsdsUiPanel::Attr(OsdsUiPanel::EStyle::Carbon, 14.f)).Padding(FMargin(30.f, 26.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight()
					[
						SNew(SOsdsPainted).Size(FVector2D(OsdsControlsPaint::PictureW, OsdsControlsPaint::PictureH))
						.Visibility_Lambda([this]() { return IsNarrow() ? EVisibility::Collapsed : EVisibility::Visible; })
						.OnPaintFn_Lambda([this](const FGeometry& G, FSlateWindowElementList& Out, int32 Layer, const FWidgetStyle&, bool)
						{
							const OsdsControlsPaint::FPen Pen{ G, Out, Layer };
							if (View == EDevice::Pad) OsdsControlsPaint::Controller(Pen, MarkedRow());
							else OsdsControlsPaint::Keyboard(Pen, MarkedRow());
						})
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 20.f, 0.f, 0.f)
					[
						// Two lines high, so the note under it does not jump.
						SNew(SBox).MinDesiredHeight(66.f)
						[
							SNew(STextBlock).AutoWrapText(true).Font(Font(EWeight::Bold, 25.f)).ColorAndOpacity(Amber())
							.Text_Lambda([this]() { return FText::FromString(GetStatus()); })
						]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 12.f, 0.f, 0.f)
					[
						SNew(STextBlock).AutoWrapText(true).Font(Font(EWeight::Regular, 21.f)).ColorAndOpacity(Mist())
						.Text(FText::FromString(TEXT("Esc and the Menu button always open the menu, so you can always get back here. Inside the menus the keys never change. On a wheel, the paddles shift and the clutch pedal is the clutch. Put all back is at the end of the list.")))
					]
				]
			]
		]
		+ SOverlay::Slot().HAlign(HAlign_Left).VAlign(VAlign_Bottom).Padding(96.f, 0.f, 0.f, 44.f)
		[
			// While a line waits, B, LB and RB are new buttons, not Back and the sides: the footer says how to stop instead.
			SNew(SVerticalBox)
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(SBox).Visibility_Lambda([this]() { return IsWaiting() ? EVisibility::Collapsed : EVisibility::Visible; })
				[
					Hints(GetPadHints(), TAttribute<bool>::CreateStatic(&IsPadInUse))
				]
			]
			+ SVerticalBox::Slot().AutoHeight()
			[
				SNew(STextBlock).Font(Font(EWeight::SemiBold, 23.f)).ColorAndOpacity(White())
				.Visibility_Lambda([this]() { return IsWaiting() ? EVisibility::Visible : EVisibility::Collapsed; })
				.Text_Lambda([this]() { return FText::FromString(GetWaitHint()); })
			]
		]
	];
}

TSharedRef<SWidget> SOsdsControlsPage::BuildList(OsdsControls::EDevice Device)
{
	using namespace OsdsTheme;
	const int32 V = static_cast<int32>(Device);
	const TAttribute<float> Width = TAttribute<float>::CreateLambda([this]()
	{
		const float Screen = static_cast<float>(GetCachedGeometry().GetLocalSize().X);
		return Screen > 1.f ? FMath::Clamp(Screen - (88.f + 22.f + 30.f + OsdsControlsPaint::PanelWidth(IsNarrow()) + 72.f), 460.f, 820.f) : 800.f;
	});
	TSharedRef<SVerticalBox> Column = SNew(SVerticalBox);
	auto Header = [&Column](const TCHAR* Words)
	{
		Column->AddSlot().AutoHeight().Padding(4.f, Column->NumSlots() > 0 ? 16.f : 0.f, 0.f, 6.f)[Text(Words, EWeight::SemiBold, 21.f, Mist())];
	};
	auto Add = [this, V, &Column, &Width](int32 Line, const FString& Words, const TAttribute<FText>& Keys)
	{
		const int32 i = Lines[V].Add(Line);
		TSharedRef<SOsdsControlLine> Widget = SNew(SOsdsControlLine).Words(Words).Width(Width).Keys(Keys)
			.Focused_Lambda([this, V, i]() { return Selected[V] == i; })
			.Waiting_Lambda([this, V, i]() { return IsWaiting() && ViewIndex() == V && Selected[V] == i; })
			.OnHover_Lambda([this, V, i]() { if (!bSyncing && !IsWaiting() && ViewIndex() == V && Selected[V] != i) Select(i); })
			.OnClick_Lambda([this, V, i]()
			{
				if (ViewIndex() != V) return;
				// A click while a line waits only stops the wait.
				if (IsWaiting())
				{
					WaitLeft = 0.f;
					Message = TEXT("Nothing changed.");
					return;
				}
				if (Selected[V] != i) Select(i);
				Choose();
			});
		LineWidgets[V].Add(Widget);
		Column->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 5.f)[Widget];
	};
	for (int32 g = 0; g < static_cast<int32>(OsdsControls::EGroup::Count); ++g)
	{
		const OsdsControls::EGroup Group = static_cast<OsdsControls::EGroup>(g);
		Header(OsdsControls::GroupName(Group));
		if (Device == OsdsControls::EDevice::Pad && Group == OsdsControls::EGroup::View)
		{
			Add(LineLook, TEXT("Look around"), TAttribute<FText>::CreateLambda([]()
			{
				return FText::FromString(OsdsControls::RowOfKey(EKeys::Gamepad_RightX) != INDEX_NONE ? TEXT("Left stick") : TEXT("Right stick"));
			}));
		}
		for (int32 r = 0; r < OsdsControls::Rows().Num(); ++r)
		{
			const OsdsControls::FRow& R = OsdsControls::Rows()[r];
			if (R.Device != Device || R.Group != Group) continue;
			const int32 LineIndex = Lines[V].Num();
			Add(r, R.Words, TAttribute<FText>::CreateLambda([this, V, r, LineIndex]()
			{
				if (IsWaiting() && ViewIndex() == V && Selected[V] == LineIndex) return FText::FromString(V == static_cast<int32>(OsdsControls::EDevice::Pad) ? TEXT("Press a button") : TEXT("Press a key"));
				return FText::FromString(OsdsControls::RowKeys(r) + (OsdsControls::IsFixedRow(r) ? TEXT("  (stays)") : TEXT("")));
			}));
		}
	}
	Header(TEXT("More"));
	Add(LineReset, TEXT("Put all back"), TAttribute<FText>::CreateLambda([this]()
	{
		return FText::FromString(bAsked ? TEXT("Press again") : OsdsControls::IsDefault() ? TEXT("Nothing changed yet") : TEXT(""));
	}));
	Add(LineCard, TEXT("Show the start card"), FText::GetEmpty());
	return SAssignNew(Scrolls[V], SScrollBox).ScrollBarVisibility(EVisibility::Collapsed)
		+ SScrollBox::Slot()[Column];
}

TArray<OsdsTheme::FHint> SOsdsControlsPage::GetPadHints()
{
	return { { TEXT("D-pad Up Down"), TEXT("Move"), TEXT("Up Down") }, { TEXT("A"), TEXT("Change"), TEXT("Enter") },
		{ TEXT("LB / RB"), TEXT("Controller or keyboard"), TEXT("Q / E") }, { TEXT("B"), TEXT("Back"), TEXT("Esc") } };
}

TSharedPtr<SWidget> SOsdsControlsPage::GetLineWidget(int32 Index) const
{
	const TArray<TSharedPtr<SWidget>>& All = LineWidgets[ViewIndex()];
	return All.IsValidIndex(Index) ? All[Index] : nullptr;
}

bool SOsdsControlsPage::IsNarrow() const
{
	const float Screen = static_cast<float>(GetCachedGeometry().GetLocalSize().X);
	return Screen > 1.f && Screen < OsdsControlsPaint::NarrowBelow;
}

FString SOsdsControlsPage::GetWaitHint() const
{
	if (!OsdsTheme::IsPadInUse()) return TEXT("Esc: cancel");
	return View == OsdsControls::EDevice::Pad ? TEXT("Wait 5 seconds to cancel") : TEXT("Any controller button: cancel");
}

FString SOsdsControlsPage::GetStatus() const
{
	if (!Message.IsEmpty()) return Message;
	const int32 Line = GetSelectedLine();
	const TCHAR* Press = OsdsTheme::IsPadInUse() ? TEXT("A") : TEXT("Enter");
	if (IsWaiting()) return FString::Printf(TEXT("%s: press %s."), *OsdsControls::Rows()[Line].Short, View == OsdsControls::EDevice::Pad
		? TEXT("the new button on the controller. Wait 5 seconds or press Esc to leave it as it is") : TEXT("the new key. Esc leaves it as it is"));
	if (Line == LineReset) return bAsked ? FString::Printf(TEXT("Every control goes back to how it came, on both devices. Press %s again to do it."), Press) : FString(TEXT("Puts every control back to how it came."));
	if (Line == LineCard) return TEXT("Shows the short card of your first drive again.");
	if (Line == LineLook) return TEXT("The stick that does not steer looks around. Change it on the Steer line.");
	const OsdsControls::FRow& R = OsdsControls::Rows()[Line];
	if (OsdsControls::IsFixedRow(Line)) return TEXT("The Menu button always opens the menu.");
	if (R.Action == FName(TEXT("SteerPad"))) return FString::Printf(TEXT("Press %s to steer with the other stick. This one then looks around."), Press);
	if (OsdsControls::IsAnalogRow(Line)) return FString::Printf(TEXT("Press %s to swap the two triggers."), Press);
	if (R.Action == FName(TEXT("Clutch"))) return FString::Printf(TEXT("For Manual with clutch (menu: Your car, Gearbox): hold it, shift, let it go. Press %s to change it."), Press);
	if (R.Slots.Num() > 1)
	{
		const TArray<FOsdsBindingSpec>& Now = OsdsControls::Table();
		return FString::Printf(TEXT("Press %s to change %s. %s stays."), Press, *OsdsControls::KeyName(Now[R.Slots[0]].Key), *OsdsControls::KeyName(Now[R.Slots[1]].Key));
	}
	if (R.Action == FName(TEXT("ToggleTransmission"))) return FString::Printf(TEXT("Press %s to change it. The three gearboxes are in the menu: Your car, Gearbox."), Press);
	return FString::Printf(TEXT("Press %s to change it."), Press);
}

void SOsdsControlsPage::SetView(OsdsControls::EDevice Device)
{
	if (View == Device) return;
	View = Device;
	WaitLeft = 0.f;
	bAsked = false;
	Message.Reset();
	SyncFocus();
}

void SOsdsControlsPage::Select(int32 Index)
{
	Selected[ViewIndex()] = (Index + NumLines()) % NumLines();
	bAsked = false;
	Message.Reset();
	SyncFocus();
}

void SOsdsControlsPage::Choose()
{
	Message.Reset();
	const int32 Line = GetSelectedLine();
	if (Line == LineLook) return;
	if (Line == LineCard)
	{
		OnShowCard.ExecuteIfBound();
	}
	else if (Line == LineReset)
	{
		if (OsdsControls::IsDefault())
		{
			Message = TEXT("Every control is as it came.");
		}
		else if (!bAsked)
		{
			bAsked = true;
		}
		else
		{
			bAsked = false;
			OsdsControls::ResetAll();
			Message = TEXT("Done. Every control is as it came.");
		}
	}
	else if (OsdsControls::IsAnalogRow(Line))
	{
		OsdsControls::SwapAnalog(Line, Message);
	}
	else if (!OsdsControls::IsFixedRow(Line))
	{
		WaitLeft = WaitSeconds;
	}
}

void SOsdsControlsPage::Take(const FKey& Key)
{
	TakenKey = Key;
	// Esc stops the wait. So does the controller while a key is asked for: it has no key to give.
	if (Key == EKeys::Escape || (View == OsdsControls::EDevice::Keyboard && Key.IsGamepadKey()))
	{
		WaitLeft = 0.f;
		Message = TEXT("Nothing changed.");
		return;
	}
	const OsdsControls::EAssign Result = OsdsControls::Assign(GetSelectedLine(), Key, Message);
	// A key that does not fit: the words say why, and the line waits on for what is left of its 5 seconds.
	if (Result != OsdsControls::EAssign::Reserved && Result != OsdsControls::EAssign::WrongKind) WaitLeft = 0.f;
}

void SOsdsControlsPage::Advance(float DeltaS)
{
	if (!IsWaiting()) return;
	WaitLeft -= DeltaS;
	if (WaitLeft <= 0.f)
	{
		WaitLeft = 0.f;
		Message = TEXT("Nothing changed.");
	}
}

FReply SOsdsControlsPage::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	using OsdsTheme::ENav;
	const FKey Key = InKeyEvent.GetKey();
	if (IsWaiting())
	{
		// The press that began the wait may still be held.
		if (!InKeyEvent.IsRepeat()) Take(Key);
		return FReply::Handled();
	}
	if (!InKeyEvent.IsRepeat()) TakenKey = FKey();
	else if (Key == TakenKey) return FReply::Handled();
	const ENav Nav = OsdsTheme::NavOf(Key);
	const bool bMove = Nav == ENav::Up || Nav == ENav::Down;
	// Only the moves repeat: a new button still held must not choose the line again.
	if (InKeyEvent.IsRepeat() && !bMove) return FReply::Handled();
	switch (Nav)
	{
	case ENav::None: return FReply::Unhandled();
	case ENav::Up: Select(GetSelected() - 1); break;
	case ENav::Down: Select(GetSelected() + 1); break;
	case ENav::Accept: Choose(); break;
	case ENav::PrevPage: case ENav::NextPage:
		SetView(View == OsdsControls::EDevice::Pad ? OsdsControls::EDevice::Keyboard : OsdsControls::EDevice::Pad);
		break;
	case ENav::Back: case ENav::Menu: OnBack.ExecuteIfBound(); break;
	default: break;
	}
	return FReply::Handled();
}

FReply SOsdsControlsPage::OnAnalogValueChanged(const FGeometry& MyGeometry, const FAnalogInputEvent& InAnalogInputEvent)
{
	const FKey Key = InAnalogInputEvent.GetKey();
	if (!OsdsTheme::IsLeftStick(Key)) return FReply::Unhandled();
	const OsdsTheme::ENav Nav = OsdsTheme::StickNav(Key, InAnalogInputEvent.GetAnalogValue(), Stick, FPlatformTime::Seconds());
	if (IsWaiting()) return FReply::Handled();
	if (Nav == OsdsTheme::ENav::Up) Select(GetSelected() - 1);
	else if (Nav == OsdsTheme::ENav::Down) Select(GetSelected() + 1);
	return FReply::Handled();
}

FReply SOsdsControlsPage::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (IsWaiting())
	{
		WaitLeft = 0.f;
		Message = TEXT("Nothing changed.");
	}
	return FReply::Handled();
}

void SOsdsControlsPage::SyncFocus()
{
	if (bSyncing) return;
	TGuardValue<bool> Guard(bSyncing, true);
	const TSharedPtr<SWidget> Line = GetLineWidget(GetSelected());
	const TSharedPtr<SScrollBox>& Scroll = Scrolls[ViewIndex()];
	if (Scroll.IsValid() && Line.IsValid())
	{
		// The first line brings its group's name with it.
		if (GetSelected() == 0) Scroll->ScrollToStart();
		else Scroll->ScrollDescendantIntoView(Line, false, EDescendantScrollDestination::IntoView, 40.f);
	}
	bFocusDirty = !OsdsTheme::FocusPad(Line);
}

FReply SOsdsControlsPage::OnFocusReceived(const FGeometry& MyGeometry, const FFocusEvent& InFocusEvent)
{
	bFocusDirty = true;
	const TSharedPtr<SWidget> Target = GetLineWidget(GetSelected());
	return Target.IsValid() ? FReply::Handled().SetUserFocus(Target.ToSharedRef(), EFocusCause::SetDirectly, false) : FReply::Handled();
}

FNavigationReply SOsdsControlsPage::OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent)
{
	return FNavigationReply::Stop();
}

void SOsdsControlsPage::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	Advance(InDeltaTime);
	if (bFocusDirty || !HasFocusedDescendants()) SyncFocus();
}

// ====================================================================== the first drive's card

TArray<SOsdsControlsCard::FLine> SOsdsControlsCard::LinesFor(OsdsControls::EDevice Device)
{
	using namespace OsdsControls;
	TArray<FLine> Out;
	auto Add = [&Out, Device](const TCHAR* Action)
	{
		const int32 Found = FindRow(Action, Device);
		if (Found == INDEX_NONE) return;
		// "View" alone reads like a setting.
		const FKey Key = Table()[Rows()[Found].Slots[0]].Key;
		const bool bNamed = Key == EKeys::Gamepad_Special_Left || Key == EKeys::Gamepad_Special_Right;
		Out.Add({ Rows()[Found].Words, RowKeys(Found) + (bNamed ? TEXT(" button") : TEXT("")) });
	};
	if (Device == EDevice::Pad)
	{
		for (const TCHAR* Action : { TEXT("ThrottlePad"), TEXT("BrakePad"), TEXT("SteerPad") }) Add(Action);
	}
	else
	{
		Add(TEXT("ThrottleKey"));
		Add(TEXT("BrakeKey"));
		Out.Add({ TEXT("Steer"), FString::Printf(TEXT("%s and %s"), *OsdsControls::Name(TEXT("SteerKey"), Device, true), *OsdsControls::Name(TEXT("SteerKey"), Device)) });
	}
	for (const TCHAR* Action : { TEXT("ParkingBrake"), TEXT("Recover"), TEXT("CycleCamera"), TEXT("ToggleAtlas") }) Add(Action);
	return Out;
}

void SOsdsControlsCard::Construct(const FArguments& InArgs)
{
	using namespace OsdsTheme;
	using OsdsControls::EDevice;
	OnClose = InArgs._OnClose;
	EnsurePadWatcher();
	bShownPad = IsPadInUse();
	auto Side = [bWheel = InArgs._bWheel](EDevice Device)
	{
		TSharedRef<SVerticalBox> Column = SNew(SVerticalBox);
		if (bWheel && Device == EDevice::Keyboard)
		{
			Column->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 18.f)
			[
				SNew(STextBlock).AutoWrapText(true).Font(Font(EWeight::Regular, 24.f)).ColorAndOpacity(Mist())
				.Text(FText::FromString(TEXT("Your wheel and pedals steer, go and brake. The paddles change gear. Other controls are on the keyboard.")))
			];
		}
		for (const FLine& Line : LinesFor(Device))
		{
			Column->AddSlot().AutoHeight().Padding(0.f, 0.f, 0.f, 12.f)
			[
				SNew(SHorizontalBox)
				+ SHorizontalBox::Slot().FillWidth(1.f).VAlign(VAlign_Center)[Text(Line.Words, EWeight::SemiBold, 30.f, White())]
				+ SHorizontalBox::Slot().AutoWidth().VAlign(VAlign_Center).Padding(24.f, 0.f, 0.f, 0.f)[Text(Line.Keys, EWeight::Black, 30.f, Amber())]
			];
		}
		Column->AddSlot().AutoHeight().Padding(0.f, 6.f, 0.f, 0.f)
		[
			SNew(STextBlock).AutoWrapText(true).Font(Font(EWeight::Regular, 24.f)).ColorAndOpacity(Mist())
			.Text(FText::FromString(OsdsDriveHintText::ManualHelp(Device == EDevice::Pad ? EOsdsDriveDevice::Pad : bWheel ? EOsdsDriveDevice::Wheel : EOsdsDriveDevice::Keyboard)))
		];
		return Column;
	};
	const TSharedRef<SWidget> KeySide = Side(EDevice::Keyboard);
	const TSharedRef<SWidget> PadSide = Side(EDevice::Pad);
	ChildSlot
	[
		SNew(SOverlay)
		+ SOverlay::Slot()[OsdsMenuBackdrop(1.f, true)]
		+ SOverlay::Slot().HAlign(HAlign_Center).VAlign(VAlign_Center)
		[
			SNew(SBox).WidthOverride(860.f)
			[
				SNew(SBorder).BorderImage(OsdsUiPanel::Attr(OsdsUiPanel::EStyle::Carbon, 14.f)).Padding(FMargin(48.f, 38.f))
				[
					SNew(SVerticalBox)
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 0.f, 0.f, 22.f)[Text(TEXT("How to drive"), EWeight::ExtraBold, 48.f, White())]
					+ SVerticalBox::Slot().AutoHeight()
					[
						// It follows the device in the player's hands.
						SNew(SWidgetSwitcher).WidgetIndex_Lambda([this]() { return bShownPad ? 1 : 0; })
						+ SWidgetSwitcher::Slot()[KeySide]
						+ SWidgetSwitcher::Slot()[PadSide]
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 14.f, 0.f, 0.f)
					[
						Text(TEXT("Change them any time in Settings > Controls"), EWeight::Regular, 24.f, Mist())
					]
					+ SVerticalBox::Slot().AutoHeight().Padding(0.f, 26.f, 0.f, 0.f)
					[
						TextOf(InArgs._bFromPage ? PadOrKeys(TEXT("Press A to go back"), TEXT("Press Enter to go back"))
							: PadOrKeys(TEXT("Press A to drive"), TEXT("Press Enter to drive")), EWeight::ExtraBold, 32.f, White())
					]
				]
			]
		]
	];
}

void SOsdsControlsCard::Close()
{
	if (bClosed) return;
	bClosed = true;
	OnClose.ExecuteIfBound();
}

bool SOsdsControlsCard::TurnTo(bool bPad)
{
	if (bPad == bShownPad) return false;
	bShownPad = bPad;
	Age = 0.f;
	return true;
}

FReply SOsdsControlsCard::OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent)
{
	using OsdsTheme::ENav;
	// The player picked up the other device: they have not seen its buttons yet.
	if (!InKeyEvent.IsRepeat() && TurnTo(InKeyEvent.GetKey().IsGamepadKey())) return FReply::Handled();
	const ENav Nav = OsdsTheme::NavOf(InKeyEvent.GetKey());
	if (Age >= DeafSeconds && !InKeyEvent.IsRepeat() && (Nav == ENav::Accept || Nav == ENav::Back || Nav == ENav::Menu)) Close();
	return FReply::Handled();
}

FReply SOsdsControlsCard::OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent)
{
	if (!TurnTo(false) && Age >= DeafSeconds) Close();
	return FReply::Handled();
}

FNavigationReply SOsdsControlsCard::OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent)
{
	return FNavigationReply::Stop();
}

void SOsdsControlsCard::Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime)
{
	SCompoundWidget::Tick(AllottedGeometry, InCurrentTime, InDeltaTime);
	Advance(InDeltaTime);
	bShownPad = OsdsTheme::IsPadInUse();
	// Back from another window the game's viewport takes the focus and the mouse, and it hears nothing under a menu.
	if (!HasAnyUserFocusOrFocusedDescendants() && FSlateApplication::IsInitialized())
	{
		if (FSlateApplication::Get().IsActive()) FSlateApplication::Get().ReleaseAllPointerCapture();
		OsdsTheme::FocusPad(AsShared());
	}
}
