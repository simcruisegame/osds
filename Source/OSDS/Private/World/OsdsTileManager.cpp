// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsTileManager.h"

#include "World/OsdsTileBuilder.h"

namespace
{
	double GapToTile(const FVector2d& P, const FIntPoint& Tile)
	{
		const FVector2d Lo(Tile.X, Tile.Y), Hi(Tile.X + 1.0, Tile.Y + 1.0);
		const FVector2d Clamped(FMath::Clamp(P.X, Lo.X, Hi.X), FMath::Clamp(P.Y, Lo.Y, Hi.Y));
		return FVector2d::Distance(P, Clamped);
	}
}

uint32 FOsdsTileManager::Reset()
{
	++Generation;
	Resident.Reset();
	Kept.Reset();
	InFlight.Reset();
	RetryAt.Reset();
	FailedAt.Reset();
	Failures.Reset();
	Road.Reset();
	RoadLine.Reset();
	RoadArrival.Reset();
	Held.Reset();
	bHasFocus = false;
	return Generation;
}

void FOsdsTileManager::SetFocus(const FVector2d& FocusTileCoord, const FVector2d& PredictedTileCoord)
{
	Focus = FocusTileCoord;
	Predicted = PredictedTileCoord;
	FocusTile = FIntPoint(FMath::FloorToInt(Focus.X), FMath::FloorToInt(Focus.Y));
	bHasFocus = true;
	if (!Held.IsEmpty())
	{
		bool bNear = false;
		for (const FIntPoint& T : Held) bNear |= FMath::Max(FMath::Abs(T.X - FocusTile.X), FMath::Abs(T.Y - FocusTile.Y)) <= HeldLeaveTiles;
		if (!bNear) Held.Reset(); // the car has left the track
	}
	// The route: the tiles the line from the car to where it will be (the streamer's look-ahead,
	// speed x (2 x load time + 4 s)) crosses, out to MaxRouteReach tiles from the car's tile. At
	// highway speed the ring alone starts the tile after next only when the car enters a tile: too
	// late when a tile takes longer to load than to cross. The line grows with speed, so at 250 km/h
	// and 8 s loads it reaches three tiles out.
	Route.Reset();
	Route.Add(FocusTile);
	const int32 Reach = FMath::Max(MaxRouteReach, RingRadius + 1);
	const double Len = FVector2d::Distance(Focus, Predicted);
	if (LayRoadRoute(Len, Reach)) return;
	const int32 Steps = FMath::Clamp(FMath::CeilToInt(Len / 0.05), 0, 256);
	for (int32 k = 1; k <= Steps; ++k)
	{
		const FVector2d P = FMath::Lerp(Focus, Predicted, static_cast<double>(k) / Steps);
		const FIntPoint Tile(FMath::FloorToInt(P.X), FMath::FloorToInt(P.Y));
		if (FMath::Max(FMath::Abs(Tile.X - FocusTile.X), FMath::Abs(Tile.Y - FocusTile.Y)) > Reach) break;
		Route.Add(Tile);
	}
}

bool FOsdsTileManager::LayRoadRoute(double LengthTiles, int32 Reach)
{
	RoadLine.Reset();
	RoadArrival.Reset();
	if (Road.Num() < 2 || LengthTiles <= 0.05) return false;
	// Where the car is along it: the nearest point of its pieces. The list may be a second old.
	int32 At = 0;
	double Best = TNumericLimits<double>::Max();
	FVector2d From = Road[0];
	for (int32 i = 0; i + 1 < Road.Num(); ++i)
	{
		const FVector2d D = Road[i + 1] - Road[i];
		const double T = D.SizeSquared() > 0.0 ? FMath::Clamp(FVector2d::DotProduct(Focus - Road[i], D) / D.SizeSquared(), 0.0, 1.0) : 0.0;
		const FVector2d P = Road[i] + D * T;
		const double Gap = FVector2d::Distance(P, Focus);
		if (Gap < Best) { Best = Gap; At = i; From = P; }
	}
	if (Best > 0.25) return false; // about 100 m off it: not this road any more
	constexpr double Step = 0.05;
	double Along = 0.0;
	RoadArrival.Add(FocusTile, 0.0);
	RoadLine.Add(Focus);
	auto Walk = [&](const FVector2d& A, const FVector2d& B)
	{
		const int32 Steps = FMath::Clamp(FMath::CeilToInt(FVector2d::Distance(A, B) / Step), 1, 256);
		const double Each = FVector2d::Distance(A, B) / Steps;
		for (int32 k = 1; k <= Steps; ++k)
		{
			const FVector2d P = FMath::Lerp(A, B, static_cast<double>(k) / Steps);
			const FIntPoint Tile(FMath::FloorToInt(P.X), FMath::FloorToInt(P.Y));
			if (FMath::Max(FMath::Abs(Tile.X - FocusTile.X), FMath::Abs(Tile.Y - FocusTile.Y)) > Reach) return false;
			Along += Each;
			if (Along > LengthTiles + Step) return false;
			RoadLine.Add(P);
			if (!Route.Contains(Tile)) RoadArrival.Add(Tile, Along);
			Route.Add(Tile);
		}
		return true;
	};
	bool bOn = Walk(From, Road[At + 1]);
	for (int32 i = At + 1; bOn && i + 1 < Road.Num(); ++i) bOn = Walk(Road[i], Road[i + 1]);
	if (bOn && Along < LengthTiles)
	{
		// The next stretch is in a tile that is not built: that is the very tile to ask for.
		FVector2d Way = FVector2d::ZeroVector;
		for (int32 i = Road.Num() - 1; i > 0 && Way.IsNearlyZero(); --i) Way = (Road[i] - Road[i - 1]).GetSafeNormal();
		if (!Way.IsNearlyZero()) Walk(Road.Last(), Road.Last() + Way * (LengthTiles - Along));
	}
	return true;
}

bool FOsdsTileManager::IsNearRoute(const FIntPoint& Tile, double Margin) const
{
	if (Route.Contains(Tile)) return true;
	const int32 Reach = FMath::Max(MaxRouteReach, RingRadius + 1);
	if (FMath::Max(FMath::Abs(Tile.X - FocusTile.X), FMath::Abs(Tile.Y - FocusTile.Y)) > Reach + 1) return false;
	if (!RoadLine.IsEmpty())
	{
		for (const FVector2d& P : RoadLine) if (GapToTile(P, Tile) <= Margin) return true;
		return false;
	}
	const double Len = FVector2d::Distance(Focus, Predicted);
	const int32 Steps = FMath::Clamp(FMath::CeilToInt(Len / 0.1), 1, 128);
	for (int32 k = 0; k <= Steps; ++k)
	{
		if (GapToTile(FMath::Lerp(Focus, Predicted, static_cast<double>(k) / Steps), Tile) <= Margin) return true;
	}
	return false;
}

bool FOsdsTileManager::IsWanted(const FIntPoint& Tile, int32 Slack) const
{
	if (!bHasFocus) return false;
	if (Held.Contains(Tile)) return true;
	const int32 Reach = RingRadius + Slack;
	if (FMath::Abs(Tile.X - FocusTile.X) <= Reach && FMath::Abs(Tile.Y - FocusTile.Y) <= Reach) return true;
	// A route tile, or one within half a tile of the route line (the heading wavers).
	if (Slack > 0) return IsNearRoute(Tile, 0.5);
	if (Route.Contains(Tile)) return true;
	const int32 Far = FMath::Max(MaxRouteReach, RingRadius + 1);
	return FMath::Max(FMath::Abs(Tile.X - FocusTile.X), FMath::Abs(Tile.Y - FocusTile.Y)) <= Far
		&& FVector2d::Distance(Focus, Predicted) > 0.05 && IsNearRoute(Tile, RouteSide);
}

TArray<FOsdsTileJobTicket> FOsdsTileManager::TakeRequests(double NowSeconds)
{
	TArray<FOsdsTileJobTicket> Out;
	if (!bHasFocus) return Out;
	struct FCandidate { FIntPoint Tile; double Score; bool bRoute; };
	TArray<FCandidate> Candidates;
	const double Len = FVector2d::Distance(Focus, Predicted);
	const FVector2d Toward = RoadLine.IsEmpty() ? Predicted : RoadLine.Last();
	auto Usable = [&](const FIntPoint& Tile)
	{
		if (Resident.Contains(Tile) || InFlight.Contains(Tile)) return false;
		const double* When = RetryAt.Find(Tile);
		if (!When || *When <= NowSeconds) return true;
		const double* Last = bRetryRouteSoon && Route.Contains(Tile) ? FailedAt.Find(Tile) : nullptr;
		return Last && NowSeconds >= *Last + RetryDelaySeconds;
	};
	for (const FIntPoint& Tile : Route)
	{
		// Route tiles by arrival: the gap from the car along the line.
		if (!Usable(Tile)) continue;
		const double* Arrival = RoadArrival.Find(Tile); // round a bend the tile met next may not be the nearest
		Candidates.Add({ Tile, Arrival ? *Arrival : GapToTile(Focus, Tile), true });
	}
	for (int32 dy = -RingRadius; dy <= RingRadius; ++dy)
	for (int32 dx = -RingRadius; dx <= RingRadius; ++dx)
	{
		const FIntPoint Tile = FocusTile + FIntPoint(dx, dy);
		if (Route.Contains(Tile) || !Usable(Tile)) continue;
		// Drive.gd: 40 % the gap from the car, 60 % from where it will be.
		Candidates.Add({ Tile, GapToTile(Focus, Tile) * 0.4 + GapToTile(Toward, Tile) * 0.6, false });
	}
	const int32 Far = FMath::Max(MaxRouteReach, RingRadius + 1);
	for (int32 dy = -Far; Len > 0.05 && dy <= Far; ++dy)
	for (int32 dx = -Far; dx <= Far; ++dx)
	{
		const FIntPoint Tile = FocusTile + FIntPoint(dx, dy);
		if (FMath::Max(FMath::Abs(dx), FMath::Abs(dy)) <= RingRadius || Route.Contains(Tile) || Held.Contains(Tile) || !Usable(Tile)) continue;
		if (IsWanted(Tile, 0)) Candidates.Add({ Tile, 100.0 + GapToTile(Focus, Tile), false });
	}
	for (const FIntPoint& Tile : Held)
	{
		const bool bInRing = FMath::Max(FMath::Abs(Tile.X - FocusTile.X), FMath::Abs(Tile.Y - FocusTile.Y)) <= RingRadius;
		if (bInRing || Route.Contains(Tile) || !Usable(Tile)) continue;
		// After everything round the car, nearest first.
		Candidates.Add({ Tile, 1000.0 + GapToTile(Focus, Tile), false });
	}
	Candidates.Sort([](const FCandidate& A, const FCandidate& B) { return A.bRoute != B.bRoute ? A.bRoute : A.Score < B.Score; });
	// While moving, tiles off the route may hold all but one load slot, and route tiles may take
	// RouteExtraSlots more: the road ahead always loads (OSDS.World.TileManager.HighwayLookAhead:
	// with two slots and one extra, every tile is ready 4 s before the car at 130 km/h and 2 s
	// before it at 320 km/h with 8 s loads, on any heading; the side tiles follow).
	const bool bMoving = Len > 0.05;
	int32 OffRoute = 0;
	for (const TPair<FIntPoint, uint64>& F : InFlight) OffRoute += Route.Contains(F.Key) ? 0 : 1;
	for (const FCandidate& C : Candidates)
	{
		if (InFlight.Num() >= MaxInFlight + (bMoving && C.bRoute ? FMath::Max(RouteExtraSlots, 0) : 0)) continue;
		if (bMoving && !C.bRoute && MaxInFlight > 1 && OffRoute >= MaxInFlight - 1) continue;
		// Edge neighbours off the route never build at the same time: the later one reads the
		// earlier one's seam contract (FOsdsSeamEnd), so a seam has one section. Route
		// tiles may: an uncontracted seam end is pinned to an absolute height from the shared
		// ground (52e9779, OSDS.World.SlopedSeam: the sides meet within 1 cm).
		bool bNeighbourBusy = false;
		for (const FIntPoint Step : { FIntPoint(1, 0), FIntPoint(-1, 0), FIntPoint(0, 1), FIntPoint(0, -1) })
		{
			bNeighbourBusy |= InFlight.Contains(C.Tile + Step);
		}
		if (bNeighbourBusy && !C.bRoute) continue;
		FOsdsTileJobTicket Ticket;
		Ticket.Tile = C.Tile;
		Ticket.Generation = Generation;
		Ticket.Serial = NextSerial++;
		InFlight.Add(C.Tile, Ticket.Serial);
		Out.Add(Ticket);
		OffRoute += C.bRoute ? 0 : 1;
	}
	return Out;
}

TArray<FIntPoint> FOsdsTileManager::TakeEvictions()
{
	TArray<FIntPoint> Out;
	Kept.RemoveAll([this](const FIntPoint& Tile) { return !Resident.Contains(Tile) || IsWanted(Tile, 1); });
	for (const FIntPoint& Tile : Resident)
	{
		if (!IsWanted(Tile, 1)) Kept.AddUnique(Tile);
	}
	const int32 Drop = FMath::Max(0, Kept.Num() - FMath::Max(KeepTiles, 0));
	Out.Append(Kept.GetData(), Drop);
	Kept.RemoveAt(0, Drop);
	// Hard bound: past MaxResident, the farthest off the route go first.
	if (Resident.Num() - Out.Num() - Kept.Num() > MaxResident())
	{
		TArray<FIntPoint> InRange;
		for (const FIntPoint& Tile : Resident) if (!Out.Contains(Tile) && !Kept.Contains(Tile)) InRange.Add(Tile);
		InRange.Sort([this](const FIntPoint& A, const FIntPoint& B)
		{
			const bool bA = Route.Contains(A), bB = Route.Contains(B);
			return bA != bB ? bB : (A - FocusTile).SizeSquared() > (B - FocusTile).SizeSquared();
		});
		const int32 Over = InRange.Num() - MaxResident();
		for (int32 i = 0; i < Over; ++i) Out.Add(InRange[i]);
	}
	for (const FIntPoint& Tile : Out) Resident.Remove(Tile);
	return Out;
}

bool FOsdsTileManager::IsCurrent(const FOsdsTileJobTicket& Ticket) const
{
	if (Ticket.Generation != Generation) return false;
	const uint64* Serial = InFlight.Find(Ticket.Tile);
	if (!Serial || *Serial != Ticket.Serial) return false;
	return !Resident.Contains(Ticket.Tile) && IsWanted(Ticket.Tile, 1);
}

bool FOsdsTileManager::Complete(const FOsdsTileJobTicket& Ticket, bool bSucceeded, double NowSeconds)
{
	const bool bCurrent = IsCurrent(Ticket);
	if (Ticket.Generation == Generation)
	{
		const uint64* Serial = InFlight.Find(Ticket.Tile);
		if (Serial && *Serial == Ticket.Serial) InFlight.Remove(Ticket.Tile);
	}
	if (!bCurrent) return false;
	if (!bSucceeded)
	{
		FailedAt.Add(Ticket.Tile, NowSeconds);
		RetryAt.Add(Ticket.Tile, NowSeconds + RetryDelay(++Failures.FindOrAdd(Ticket.Tile)));
		return false;
	}
	RetryAt.Remove(Ticket.Tile);
	FailedAt.Remove(Ticket.Tile);
	Failures.Remove(Ticket.Tile);
	Resident.Add(Ticket.Tile);
	return true;
}

namespace OsdsFallbackGround
{
	double HeightM(const FIntPoint& Tile, TFunctionRef<const FOsdsTileBuild*(const FIntPoint&)> Find, double DefaultM, int32* OutNeighbours)
	{
		double Sum = 0.0;
		int32 Num = 0, Neighbours = 0;
		for (const FIntPoint Step : { FIntPoint(1, 0), FIntPoint(-1, 0), FIntPoint(0, 1), FIntPoint(0, -1) })
		{
			const FOsdsTileBuild* B = Find(Tile + Step);
			if (!B || B->TerrainN <= 0 || B->TerrainHeights.Num() != FMath::Square(B->TerrainN + 1)) continue;
			const int32 N = B->TerrainN;
			++Neighbours;
			// The neighbour's edge that touches this tile (x east, y south; row j, column i).
			for (int32 k = 0; k <= N; ++k)
			{
				const int32 I = Step.X == 1 ? 0 : Step.X == -1 ? N : k;
				const int32 J = Step.Y == 1 ? 0 : Step.Y == -1 ? N : k;
				Sum += B->TerrainHeights[J * (N + 1) + I];
				++Num;
			}
		}
		if (OutNeighbours) *OutNeighbours = Neighbours;
		return Num > 0 ? Sum / Num : DefaultM;
	}
}
