// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "Containers/ArrayView.h"
#include "CoreMinimal.h"
#include "Gameplay/OsdsControls.h"
#include "Gameplay/OsdsStartWait.h"
#include "World/OsdsStartProgress.h"

/**
 * The words and counts of the loading screen (osds.Loading.Look), pure, so a test can hold them to the truth: a step is
 * done when the workers have done it for every tile the car waits for, and no part of it is a guess or a clock.
 */
namespace OsdsLoadingSteps
{
	enum EStep : int32 { Map, Ground, Roads, Buildings, Trees, Car, Count };

	struct FStep
	{
		int32 Done = 0, Total = 0;
		bool IsDone() const { return Total > 0 && Done >= Total; }
	};

	struct FSteps
	{
		FStep Steps[Count];
		/** The first step that is not done; Count when all are. */
		int32 Active() const
		{
			for (int32 I = 0; I < Count; ++I) if (!Steps[I].IsDone()) return I;
			return Count;
		}
	};

	/** What the car itself waits for. */
	struct FCarParts
	{
		/** The player's car and the traffic models (FOsdsStartParts); none for the jet. */
		int32 Models = 0, ModelsTotal = 0;
		/** Their pictures are loaded; not counted when there are no models. */
		bool bPictures = false;
		/** It stands on the road. */
		bool bPlaced = false;
	};

	/** TreeModels: -1 when this start has no trees to build, else 0 or 1 for not yet and built. */
	inline FSteps From(const OsdsStartProgress::FCount& Tiles, int32 TreeModels, const FCarParts& Parts)
	{
		FSteps Out;
		Out.Steps[Map] = { Tiles.Map, Tiles.Total };
		Out.Steps[Ground] = { Tiles.Ground, Tiles.Total };
		Out.Steps[Roads] = { Tiles.Roads, Tiles.Total };
		Out.Steps[Buildings] = { Tiles.Buildings, Tiles.Total };
		// Road paint, plants, props and signs are the last part of a tile: with them it stands whole.
		Out.Steps[Trees] = { Tiles.Whole + FMath::Max(TreeModels, 0), Tiles.Total + (TreeModels >= 0 ? 1 : 0) };
		const bool bModels = Parts.ModelsTotal > 0;
		Out.Steps[Car] = { Parts.Models + (bModels && Parts.bPictures ? 1 : 0) + (Parts.bPlaced ? 1 : 0), Parts.ModelsTotal + (bModels ? 1 : 0) + 1 };
		return Out;
	}

	inline const TCHAR* Name(int32 Step, bool bJet)
	{
		static const TCHAR* const Names[Count] = { TEXT("Map"), TEXT("Ground"), TEXT("Roads"), TEXT("Buildings"), TEXT("Trees"), TEXT("Your car and traffic") };
		return Step == Car && bJet ? TEXT("Your jet") : Names[FMath::Clamp(Step, 0, Count - 1)];
	}

	/** "Ocean Drive, Miami Beach, Florida": the first part large, the rest under it. */
	inline void SplitTitle(const FString& Title, FString& OutName, FString& OutWhere)
	{
		OutName = Title;
		OutWhere.Reset();
		int32 At = Title.Find(TEXT(", ")), Skip = 2;
		const int32 Dot = Title.Find(TEXT(" \u00B7 "));
		if (Dot != INDEX_NONE && (At == INDEX_NONE || Dot < At)) { At = Dot; Skip = 3; }
		if (At <= 0) return;
		OutName = Title.Left(At);
		OutWhere = Title.Mid(At + Skip);
	}

	/** One tip: words with "{Action}" where the player's own key or button goes. */
	struct FTip
	{
		const TCHAR* Text;
		bool bKeyboard;
		bool bPad;
	};

	/** Checked against the controls table (OSDS.Gameplay.LoadingScreen.Tips). Stopping distance: speed squared over twice the braking. */
	inline TConstArrayView<FTip> Tips()
	{
		static const FTip All[] = {
			{ TEXT("Off the road or stuck? {Recover} puts you back on it. Hold {Recover} to start again."), true, true },
			{ TEXT("{CycleCamera} changes the camera. Try the driver's seat."), true, true },
			{ TEXT("Brake in a straight line, then turn. A tire that brakes hard has little grip left to steer with."), true, true },
			{ TEXT("{ToggleTransmission} changes between automatic and manual gears."), true, true },
			{ TEXT("Shift for yourself: {ShiftUp} is one gear up, {ShiftDown} is one gear down."), true, true },
			{ TEXT("Twice the speed needs about four times the road to stop. Look far ahead."), true, true },
			{ TEXT("Type any US address: {FindPlace} opens the search."), true, false },
			{ TEXT("Want to go somewhere else? {ToggleAtlas} opens the menu and the map."), false, true },
			{ TEXT("Tires grip best when they are warm. Take the first few turns a little easier."), true, true },
			{ TEXT("{CycleHud} shows more or less on the screen."), true, true },
			{ TEXT("Rain takes grip away. Brake earlier, and be gentle with the wheel and the gas."), true, true },
			{ TEXT("{TogglePhysics} shows the forces on your car while you drive."), true, false },
			{ TEXT("Look where you want to go, not at what you want to miss."), true, true },
		};
		return All;
	}

	/** The tips for one device, in order. */
	inline TArray<int32> TipsFor(bool bPad)
	{
		TArray<int32> Out;
		const TConstArrayView<FTip> All = Tips();
		for (int32 I = 0; I < All.Num(); ++I) if (bPad ? All[I].bPad : All[I].bKeyboard) Out.Add(I);
		return Out;
	}

	/** Seconds one tip stays: time to read the longest twice (18 words at about 4 a second; estimate). */
	constexpr double TipSeconds = 9.0;

	/**
	 * Does the player want the loading game? Only a fresh push starts it: W held since before the screen (it is the gas key
	 * too) or a stick that drifts leaves the map of the roads alone.
	 */
	struct FPlayWish
	{
		static constexpr double Rest = 0.3, Push = 0.5, StaySeconds = 8.0;

		void Begin() { *this = FPlayWish(); }
		/** Once a frame. True while the game is shown: until StaySeconds after the last push. */
		bool Step(double Axis, double NowS)
		{
			const double Size = FMath::Abs(Axis);
			if (Size < Rest) bRested = true;
			if (bRested && Size >= Push) PushedS = NowS;
			return PushedS >= 0.0 && NowS - PushedS < StaySeconds;
		}

	private:
		bool bRested = false;
		double PushedS = -1.0;
	};

	/** A piece of a line: words, or the name of a key. */
	struct FPiece
	{
		FString Text;
		bool bKey = false;
	};

	/** The tip in words and keys; a key without a name gives an empty array (the tip is then left out). */
	inline TArray<FPiece> Pieces(const FString& Tip, bool bPad)
	{
		TArray<FPiece> Out;
		int32 At = 0;
		auto Words = [&Out](const FString& Text)
		{
			TArray<FString> Parts;
			Text.ParseIntoArray(Parts, TEXT(" "));
			for (FString& Part : Parts) Out.Add({ MoveTemp(Part), false });
		};
		while (At < Tip.Len())
		{
			const int32 Open = Tip.Find(TEXT("{"), ESearchCase::CaseSensitive, ESearchDir::FromStart, At);
			const int32 Close = Open == INDEX_NONE ? INDEX_NONE : Tip.Find(TEXT("}"), ESearchCase::CaseSensitive, ESearchDir::FromStart, Open);
			if (Close == INDEX_NONE) break;
			Words(Tip.Mid(At, Open - At));
			const FString Key = OsdsControls::Name(FName(*Tip.Mid(Open + 1, Close - Open - 1)), bPad ? OsdsControls::EDevice::Pad : OsdsControls::EDevice::Keyboard);
			if (Key.IsEmpty()) return {};
			Out.Add({ Key, true });
			At = Close + 1;
		}
		Words(Tip.Mid(At));
		return Out;
	}
}
