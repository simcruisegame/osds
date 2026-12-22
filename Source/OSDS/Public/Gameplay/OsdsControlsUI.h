// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsControls.h"
#include "Gameplay/OsdsUiTheme.h"
#include "Widgets/DeclarativeSyntaxSupport.h"
#include "Widgets/SCompoundWidget.h"

class SScrollBox;

/**
 * Settings > Controls: what every button does, for the controller and for the keyboard, with a picture of each,
 * and the place to change them. Choose a line, press A or Enter, press the new button. LB and RB (Q and E) turn
 * from one device to the other. It reads and writes OsdsControls, so a change counts at once.
 */
class OSDS_API SOsdsControlsPage : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SOsdsControlsPage) : _bPad(true) {}
		/** Opens on the controller's side. */
		SLATE_ARGUMENT(bool, bPad)
		SLATE_EVENT(FSimpleDelegate, OnBack)
		/** "Show the start card". */
		SLATE_EVENT(FSimpleDelegate, OnShowCard)
	SLATE_END_ARGS()

	/** How long a line waits for its new button. */
	static constexpr float WaitSeconds = 5.f;

	void Construct(const FArguments& InArgs);
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FReply OnAnalogValueChanged(const FGeometry& MyGeometry, const FAnalogInputEvent& InAnalogInputEvent) override;
	virtual FReply OnFocusReceived(const FGeometry& MyGeometry, const FFocusEvent& InFocusEvent) override;
	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FNavigationReply OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent) override;
	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;

	/** The wait for a button, in real time (Tick calls it; a test may). */
	void Advance(float DeltaS);
	OsdsControls::EDevice GetView() const { return View; }
	int32 NumLines() const { return Lines[ViewIndex()].Num(); }
	int32 GetSelected() const { return Selected[ViewIndex()]; }
	/** The row of OsdsControls::Rows on the chosen line; LineReset or LineCard for the last two. */
	int32 GetSelectedLine() const { return Lines[ViewIndex()][GetSelected()]; }
	bool IsWaiting() const { return WaitLeft > 0.f; }
	/** The words under the picture: what happened, or what A does on this line. */
	FString GetStatus() const;
	TSharedPtr<SWidget> GetLineWidget(int32 Index) const;
	static TArray<OsdsTheme::FHint> GetPadHints();

	static constexpr int32 LineReset = -1;
	static constexpr int32 LineCard = -2;

private:
	int32 ViewIndex() const { return static_cast<int32>(View); }
	TSharedRef<SWidget> BuildList(OsdsControls::EDevice Device);
	void SetView(OsdsControls::EDevice Device);
	void Select(int32 Index);
	void Choose();
	void Take(const FKey& Key);
	void SyncFocus();
	/** The row whose keys the picture shows in amber. */
	int32 MarkedRow() const { return GetSelectedLine() >= 0 ? GetSelectedLine() : INDEX_NONE; }

	OsdsControls::EDevice View = OsdsControls::EDevice::Pad;
	TArray<int32> Lines[2];
	TArray<TSharedPtr<SWidget>> LineWidgets[2];
	TSharedPtr<SScrollBox> Scrolls[2];
	int32 Selected[2] = { 0, 0 };
	float WaitLeft = 0.f;
	/** "Put all back" was pressed once: the next press does it. */
	bool bAsked = false;
	FString Message;
	bool bFocusDirty = true;
	bool bSyncing = false;
	OsdsTheme::FStickRepeat Stick;
	FSimpleDelegate OnBack;
	FSimpleDelegate OnShowCard;
};

/**
 * The first drive's card: the few controls that matter, for the device in the player's hands (it follows a change),
 * before the car may move. A or Enter closes it.
 */
class OSDS_API SOsdsControlsCard : public SCompoundWidget
{
public:
	SLATE_BEGIN_ARGS(SOsdsControlsCard) {}
		SLATE_EVENT(FSimpleDelegate, OnClose)
	SLATE_END_ARGS()

	/** Presses in the card's first moment were meant for the screen before it. */
	static constexpr float DeafSeconds = 0.4f;

	struct FLine
	{
		FString Words;
		FString Keys;
	};
	/** The card's lines, with the player's keys of now. */
	static TArray<FLine> LinesFor(OsdsControls::EDevice Device);

	void Construct(const FArguments& InArgs);
	virtual FReply OnKeyDown(const FGeometry& MyGeometry, const FKeyEvent& InKeyEvent) override;
	virtual FReply OnMouseButtonDown(const FGeometry& MyGeometry, const FPointerEvent& MouseEvent) override;
	virtual FNavigationReply OnNavigation(const FGeometry& MyGeometry, const FNavigationEvent& InNavigationEvent) override;
	virtual bool SupportsKeyboardFocus() const override { return true; }
	virtual const FSlateBrush* GetFocusBrush() const override { return nullptr; }
	virtual void Tick(const FGeometry& AllottedGeometry, const double InCurrentTime, const float InDeltaTime) override;
	/** The card's age, in real time (Tick calls it; a test may). */
	void Advance(float DeltaS) { Age += DeltaS; }

private:
	void Close();

	float Age = 0.f;
	bool bClosed = false;
	FSimpleDelegate OnClose;
};
