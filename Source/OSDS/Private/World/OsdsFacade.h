// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * A small facade grammar for big walls (osds.World.FacadeGrammar): a wall is a base, a shaft of floors by bays, and a cap,
 * and each is written out as strips of trim that stand a few centimetres proud. The panes themselves stay in the shader
 * (ADR 0006), so a wall costs tens of quads, never more than its budget.
 *
 * The idea is the shape grammar of Unreal's PCG plugin; the plugin itself does not fit. In UE 5.8 its graphs do run in a
 * packaged game, but they are scheduled from the game thread (UPCGSubsystem::Tick, 5 ms a frame), each needs an actor
 * or component as its source, and the mesh spawner runs its execute phase on the main thread only
 * (FPCGStaticMeshSpawnerElement::CanExecuteOnlyOnMainThread) and leaves instanced components, not the one mesh a tile draws.
 * Our tiles are built whole on a worker. The part of the grammar we need is the few rules below.
 *
 * Sizes are (estimate) unless a source is named.
 */
namespace OsdsFacade
{
	/** osds.World.FacadeGrammar. */
	OSDS_API bool IsOn();

	struct FWall
	{
		double LenM = 0.0;
		double RiseM = 0.0;      // the ground to the wall's top, parapet included
		double StoreyM = 3.1;
		int32 Rows = 0;          // whole storeys with windows
		double BayM = 2.8, WindowM = 1.4; // the shader's window grid, centred on the wall
		int32 SeedBin = 0;
		int32 Share = 9;         // ninths of the bays with a window (OsdsWindowRole)
		bool bStreet = false;    // a street faces it
		bool bBack = false;
		bool bParty = false;     // another building stands against it
		bool bShopFront = false; // the ground storey is shop glass, with signs over it
		bool bSignAtTop = false; // letters close under the wall's top: the cap stays a thin edge above them
		bool bWorks = false;     // a warehouse or factory
		bool bMasonry = false;   // brick or stone
		int32 Era = 1;           // 0 before 1945, 1 to 1975, 2 later
		double Door0 = -1.0, Door1 = -1.0; // a door's span along the wall, none under 0
		uint32 Hash = 0;         // the building's, so its walls match
		int32 MaxQuads = 150;
		bool bDepth = false;     // osds.World.WallDepth 2: brick heads and stained sills are in the shader, works get a base and frame lines
		/** Per bay from FirstBay: the lowest window rows the ground hides (OsdsWallDepth::RowsUnderGround). Empty: none. */
		TArray<uint8> Hidden;
		int32 FirstBay = 0;
		int32 HiddenRows(int32 Bay) const { return Hidden.IsValidIndex(Bay - FirstBay) ? Hidden[Bay - FirstBay] : 0; }
	};

	enum class EPart : uint8 { Cap, Belt, Pier, Course, Head, Sill, DockDoor, DockFrame, Downspout };

	/** A strip on the wall: metres along it and above the ground, and how far it stands out. */
	struct FPart
	{
		double S0 = 0.0, S1 = 0.0, Z0 = 0.0, Z1 = 0.0, OutM = 0.0;
		EPart Part = EPart::Belt;
		bool bSides = false, bTop = false, bUnder = false;
		int32 Quads() const { return 1 + (bSides ? 2 : 0) + (bTop ? 1 : 0) + (bUnder ? 1 : 0); }
	};

	/** The wall's parts, the most telling first; never over MaxQuads, never over a pane (dock doors apart) or the door. */
	OSDS_API void Plan(const FWall& Wall, TArray<FPart>& Out);

	/** How much of a big building's wall has windows, in ninths: blank where a neighbour stands against it. */
	OSDS_API int32 WindowShare(bool bStreet, bool bBack, bool bParty, double HeightM);
}
