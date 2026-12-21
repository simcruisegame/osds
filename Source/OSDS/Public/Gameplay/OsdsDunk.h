// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "UObject/StrongObjectPtr.h"

class APlayerController;
class UMaterialInstanceDynamic;
class UMaterialInterface;
class UPostProcessComponent;

/**
 * The car drove into a lake (4.2; the Owner's idea): the view goes under water, the game says that cars don't swim,
 * the car is put back on the road, and the water runs off the screen.
 */
class OSDS_API FOsdsDunk
{
public:
	/** Deep enough to drown in (m of water over the bed under the car), and for how long before it counts. */
	static constexpr double DeepM = 0.45;
	static constexpr double CountsAfterS = 1.0;
	/** Under water until the car is put back, then this long to dry. */
	static constexpr double UnderS = 2.6;
	static constexpr double DryS = 1.5;

	enum class EEvent : uint8 { None, Sank, PutBack };
	/** One frame. Sank: say it; PutBack: put the car on the road. */
	EEvent Step(double DepthM, double Dt);
	/** The car was put down somewhere else: under water no more. A screen already drying goes on drying. */
	void CarPlaced();
	void Sink() { if (Phase == 0) WetS = CountsAfterS; }
	/** 0 to 1: how far under, and how wet the screen is. */
	float Under() const;
	float Wet() const;

	/** Shows it on the player's view; nothing is drawn (and nothing costs) on a dry screen. */
	void Show(APlayerController& Player);
	static UMaterialInterface* GetMaterial();

private:
	int32 Phase = 0; // 0 dry, 1 under water, 2 back on the road and drying
	double WetS = 0.0, PhaseS = 0.0;
	TStrongObjectPtr<UMaterialInstanceDynamic> Screen;
	TWeakObjectPtr<UPostProcessComponent> View;
};
