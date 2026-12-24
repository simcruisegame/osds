// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsUiTheme.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SCompoundWidget.h"

class SWidgetSwitcher;

/**
 * The pause menu (Menu or Tab; docs/ui/ui-spec.md, mockups 1, 3, 4): four
 * pages, Drive, Your car, Seat & view and Settings, changed with LB and RB
 * (Q and E) from anywhere in the menu. Up and down choose a row, A (Enter)
 * chooses it, left and right change a value, B (Esc) or Menu goes back to the
 * drive. Up from the first row goes onto the tab row: left and right move along
 * it, A or Down opens that page. Every page change lands on the page's first
 * row. The rows only ask: the player controller does each action
 * (AOsdsPlayerController::MenuAction). The pad's place is Slate's focus:
 * the selected row or tab has it, so a mouse resting on the menu cannot move it.
 */
enum class EOsdsMenuRow : uint8
{
	// Drive
	Continue, Restart, WhereTo, PlanRoute, FamousRoads, RaceTracks, Race, RaceSeason, Traffic, Atlas, Quit, SportJet, GetUpdate, Logbook,
	// Your car
	Car, Transmission, Stability, Tune, Lights, Wipers, AddCar,
	// Seat & view
	Lens, HeadMotion, ScreenSize, EyeDistance, Seat,
	// Settings
	Sound, MasterVolume, EngineVolume, WorldVolume, HudLevel, HudMap, TrackHelpers, PhysicsView, SpeedUnits, Rumble, StickSpeed, StickResponse, StickDeadZone, Trigger, Graphics, Upscaler, FrameGen, Season, UpdateCheck, Version, StartScreen,
	KeepPlaces, PlacesSpace, ClearPlaces, CreditsLegal, Controls, WheelSetup,
	TimeOfDay,
	// Not a row: X on the Drive page while a route is on.
	EndRoute,
	Count,
};

/** What a row shows now. */
struct FOsdsMenuValue
{
	FString Text;
	FString Unit;
	/** Slider rows: 0..1 along the track. */
	float Fraction = 0.f;
	/** Slider rows: where the stock value is, < 0 for none. */
	float Stock = -1.f;
	/** Segmented rows: the chosen option. */
	int32 Chosen = 0;
	/** A row whose feature is not in this build yet (it says so and does nothing). */
	bool bUnavailable = false;
};

/** The state the menu shows, asked for every frame. */
struct FOsdsMenuState
{
	FString Place;
	FString Where;
	/** "OSDS 4.4.0", the version this is: on every page. */
	FString Version;
	/** "OSDS 4.5.0 is ready. You have 4.4.0."; empty when there is nothing newer or no answer. */
	FString NewVersion;
	TMap<EOsdsMenuRow, FOsdsMenuValue> Values;
	bool bRoute = false;
	FString RouteTitle;
	FString RouteSummary;
	/** The route's legs and stops in world metres for the card's small map, and the car. */
	TArray<TArray<FVector2D>> RouteLegs;
	TArray<FVector2D> RouteStops;
	FVector2D CarM = FVector2D::ZeroVector;
	bool bPad = true;
};

DECLARE_DELEGATE_RetVal(FOsdsMenuState, FOsdsGetMenuState);
/** A row was chosen (Dir 0) or changed (Dir -1, +1). */
DECLARE_DELEGATE_TwoParams(FOsdsOnMenuAction, EOsdsMenuRow, int32);
DECLARE_DELEGATE_OneParam(FOsdsOnMenuPage, int32);

class OSDS_API SOsdsPauseMenu : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SOsdsPauseMenu) : _Page(0), _Row(0) {}
		SLATE_EVENT(FOsdsGetMenuState, GetState)
		SLATE_EVENT(FOsdsOnMenuAction, OnAction)
		SLATE_EVENT(FOsdsOnMenuPage, OnPage)
		SLATE_EVENT(FSimpleDelegate, OnClose)
		SLATE_ARGUMENT(int32, Page)
		/** The row the page opens on (coming back from a screen this menu opened). */
		SLATE_ARGUMENT(int32, Row)
	SLATE_END_ARGS()

	enum class EKind : uint8 { Action, Value, Slider, Segmented };
	struct FRowInfo
	{
		EOsdsMenuRow Row;
		EKind Kind;
		OsdsTheme::EIcon Icon;
		FString Title;
		FString Note;
		/** One plain sentence for the card on the right. */
		FString Help;
	};
	static constexpr int32 NumPages = 4;
	static const TArray<FRowInfo>& Rows(int32 Page);
	/** The Drive page gets a last row "Update OSDS" while a newer release is known. Set before the menu is made. */
	static void SetUpdateOffered(bool bOffered);
	static FString PageName(int32 Page);

	void Construct(const FArguments& InArgs);
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FReply OnAnalogValueChanged(const FGeometry& MyGeometry, const FAnalogInputEvent& InAnalogInputEvent) override;
	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual FReply OnFocusReceived(const FGeometry& MyGeometry, const FFocusEvent& InFocusEvent) override;
	virtual FReply OnMouseMove(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FNavigationReply OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent) override;
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

	/** Pad navigation as the keys do it (tests and scripts). */
	void Navigate(OsdsTheme::ENav Nav);
	int32 GetPage() const { return Page; }
	int32 GetSelected() const { return Selected[Page]; }
	EOsdsMenuRow GetSelectedRow() const { return Rows(Page)[Selected[Page]].Row; }
	/** Open a page on its first row (LB, RB, a tab). */
	void SetPage(int32 InPage);
	const FOsdsMenuState& GetStateNow() const { return State; }
	/** Is the pad on the tab row (and on which tab)? */
	bool IsOnTabs() const { return bTabs; }
	/** The pad hints at the bottom now (they follow the row or tab the pad is on). */
	TArray<OsdsTheme::FHint> GetPadHints() const;
	/** Do the button hints show the pad's buttons (else the keyboard's keys)? */
	bool ShowsPadHints() const { return OsdsTheme::IsPadInUse(); }
	/** Has the tab bar the pad's focus (OSDS.UI.PadNavigation asks this)? */
	bool IsTabBarFocused() const { return bTabs; }
	int32 GetTabCursor() const { return TabCursor; }
	/** The widgets that take the pad's focus (tests). */
	TSharedPtr<SWidget> GetTabWidget(int32 InPage) const { return InPage >= 0 && InPage < NumPages ? TabWidgets[InPage] : nullptr; }
	TSharedPtr<SWidget> GetRowWidget(int32 InPage, int32 Index) const { return InPage >= 0 && InPage < NumPages && RowWidgets[InPage].IsValidIndex(Index) ? RowWidgets[InPage][Index] : nullptr; }
	/** The widget the pad is on now. */
	TSharedPtr<SWidget> GetFocusTarget() const;

private:
	TSharedRef<SWidget> BuildPage(int32 InPage);
	TSharedRef<SWidget> BuildTabs();
	TSharedRef<SWidget> BuildRouteCard();
	TSharedRef<SWidget> BuildHelpCard();
	TSharedRef<SWidget> BuildHints();
	FOsdsMenuValue ValueOf(EOsdsMenuRow Row) const;
	void Choose(int32 Dir);
	/** Move Slate's focus to the selected row or tab (again next frame if it is not on screen yet). */
	void SyncFocus();

	FOsdsGetMenuState GetState;
	FOsdsOnMenuAction OnAction;
	FOsdsOnMenuPage OnPage;
	FSimpleDelegate OnClose;
	FOsdsMenuState State;
	int32 Page = 0;
	int32 Selected[NumPages] = { 0, 0, 0, 0 };
	TSharedPtr<SWidgetSwitcher> Pages;
	TArray<TSharedPtr<SWidget>> RowWidgets[NumPages];
	TSharedPtr<SWidget> TabWidgets[NumPages];
	bool bTabs = false;
	int32 TabCursor = 0;
	bool bFocusDirty = true;
	bool bSyncing = false;
	OsdsTheme::FStickRepeat Stick;
};

/** A short list screen in the same look: famous roads, or what to do with a found place. */
class OSDS_API SOsdsListMenu : public SCompoundWidget
{
public:
	struct FItem
	{
		OsdsTheme::EIcon Icon = OsdsTheme::EIcon::Star;
		FString Title;
		FString Note;
		FString Value;
		bool bCourse = false;
		/** The long text of the row, shown in a card at the right while the row is chosen. A list with one only shows text (Credits and legal). */
		FString Detail;
		/** The card's title, when it is not the row's. */
		FString DetailTitle;
	};
	DECLARE_DELEGATE_OneParam(FOnChoose, int32);
	/** A row, and -1 for Left or 1 for Right. */
	DECLARE_DELEGATE_TwoParams(FOnAdjust, int32, int32);

	SLATE_BEGIN_ARGS(SOsdsListMenu) : _Row(0), _Backdrop(1.f), _bPad(true), _bChooseWithCard(false) {}
		SLATE_ARGUMENT(FString, Title)
		SLATE_ARGUMENT(FString, Help)
		/** In place of Help: a line that changes while the list is up (a download's progress). */
		SLATE_ATTRIBUTE(FText, LiveHelp)
		/** A small line above the pad hints (the race tracks' not-affiliated line). */
		SLATE_ARGUMENT(FString, Footer)
		SLATE_ARGUMENT(TArray<FItem>, Items)
		/** The row chosen when the list opens (a list opened again after one of its rows changed a value). */
		SLATE_ARGUMENT(int32, Row)
		/** How much of the screen, from the left, the dark backdrop takes; less than 1 leaves the world clear beside it. */
		SLATE_ARGUMENT(float, Backdrop)
		SLATE_ARGUMENT(bool, bPad)
		/** The rows have a card and are still choices (the race results): the hint for A stays. */
		SLATE_ARGUMENT(bool, bChooseWithCard)
		SLATE_EVENT(FOnChoose, OnChoose)
		/** Left and Right on a row (the laps of a race). It changes rows with SetItem and does not close the list: a held stick or key goes on. */
		SLATE_EVENT(FOnAdjust, OnAdjust)
		SLATE_EVENT(FSimpleDelegate, OnBack)
	SLATE_END_ARGS()

	void Construct(const FArguments& InArgs);
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FReply OnAnalogValueChanged(const FGeometry& MyGeometry, const FAnalogInputEvent& InAnalogInputEvent) override;
	virtual FReply OnFocusReceived(const FGeometry& MyGeometry, const FFocusEvent& InFocusEvent) override;
	virtual FNavigationReply OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent) override;
	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;
	void Navigate(OsdsTheme::ENav Nav);
	int32 GetSelected() const { return Selected; }
	/** A row's new note and value, shown at once (only in a list with OnAdjust). */
	void SetItem(int32 Index, const FString& Note, const FString& Value);
	const FItem* GetItem(int32 Index) const { return Items.IsValidIndex(Index) ? &Items[Index] : nullptr; }
	/** The pad hints at the bottom. */
	static TArray<OsdsTheme::FHint> GetPadHints();
	int32 NumItems() const { return Items.Num(); }
	TSharedPtr<SWidget> GetRowWidget(int32 Index) const { return RowWidgets.IsValidIndex(Index) ? RowWidgets[Index] : nullptr; }

private:
	void SyncFocus();

	TArray<FItem> Items;
	TArray<TSharedPtr<SWidget>> RowWidgets;
	/** A list longer than the screen scrolls the chosen row into view. */
	TSharedPtr<class SScrollBox> Scroll;
	int32 Selected = 0;
	bool bPad = true;
	bool bFocusDirty = true;
	bool bSyncing = false;
	OsdsTheme::FStickRepeat Stick;
	FOnChoose OnChoose;
	FOnAdjust OnAdjust;
	/** What the rows of a list with OnAdjust show: kept as FText, so an unchanged row is not laid out again. */
	TArray<FText> ShownNotes, ShownValues;
	FSimpleDelegate OnBack;
};

/** The dark gradient behind a menu: over the whole screen, or only its left part (the world stays clear). */
OSDS_API TSharedRef<SWidget> OsdsMenuBackdrop(TAttribute<float> LeftFraction, TAttribute<bool> bBlur);
