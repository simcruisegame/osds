// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsFamousRoads.h"

namespace OsdsFamousRoads
{
	namespace
	{
		FOsdsRouteStop Stop(const TCHAR* Title, double Lon, double Lat)
		{
			FOsdsRouteStop S;
			S.Title = Title;
			S.Lon = Lon;
			S.Lat = Lat;
			return S;
		}

		FOsdsFamousRoad Road(const TCHAR* Id, const TCHAR* Title, const TCHAR* Note, const FOsdsPlace& Start, TArray<FOsdsRouteStop> Stops, double Miles)
		{
			FOsdsFamousRoad R;
			R.Id = Id;
			R.Title = Title;
			R.Note = Note;
			R.Start = Start;
			R.Stops = MoveTemp(Stops);
			R.LengthMi = Miles;
			return R;
		}

		double Metres(double LonA, double LatA, double LonB, double LatB)
		{
			return FVector2d((LonB - LonA) * 111320.0 * FMath::Cos(FMath::DegreesToRadians(LatA)), (LatB - LatA) * 110574.0).Size();
		}
	}

	const TArray<FOsdsFamousRoad>& All()
	{
		// Lengths are the router's (helper/route.mjs) on the OpenStreetMap roads, November 2026.
		static const TArray<FOsdsFamousRoad> List = {
			Road(TEXT("road:ocean-drive"), TEXT("Ocean Drive, Miami Beach"), TEXT("Art Deco hotels and the beach, from Lummus Park to Collins Park"),
				OsdsPlaces::Fallback(),
				{ Stop(TEXT("Collins Park"), -80.1290, 25.7930) }, 1.3),
			Road(TEXT("road:tail-of-the-dragon"), TEXT("Tail of the Dragon, US 129"), TEXT("318 curves in 11 miles, from Deals Gap to the Tabcat Creek bridge"),
				FOsdsPlace::Make(-83.9208, 35.4740, TEXT("Deals Gap · US 129, NC/TN")),
				{ Stop(TEXT("Tabcat Creek bridge"), -83.98870, 35.52013) }, 10.8),
			Road(TEXT("road:big-sur"), TEXT("Big Sur, California 1"), TEXT("Cliffs over the Pacific, from Bixby Creek Bridge to Big Sur"),
				FOsdsPlace::Make(-121.9020, 36.3716, TEXT("Bixby Creek Bridge · CA 1"), TEXT("Cabrillo Highway")),
				{ Stop(TEXT("Big Sur"), -121.7838, 36.2465) }, 13.2),
			Road(TEXT("road:monument-valley"), TEXT("Monument Valley, US 163"), TEXT("The straight road to the buttes, from Forrest Gump Point"),
				FOsdsPlace::Make(-109.990814, 37.101444, TEXT("Forrest Gump Point · US 163, UT"), FString(), 230.0),
				{ Stop(TEXT("Monument Valley"), -110.08301, 37.05853) }, 6.2),
		};
		return List;
	}

	const FOsdsFamousRoad* Find(const FString& Id)
	{
		return All().FindByPredicate([&](const FOsdsFamousRoad& R) { return R.Id == Id; });
	}

	const FOsdsFamousRoad* OfRoute(const TArray<FOsdsRouteStop>& Stops)
	{
		// The car is put on the road nearest the start: up to a mile from the point where the road is hard to stand on (estimate).
		constexpr double StartReachM = 1600.0, StopReachM = 5.0;
		if (Stops.Num() < 2) return nullptr;
		return All().FindByPredicate([&](const FOsdsFamousRoad& R)
		{
			if (Stops.Num() != R.Stops.Num() + 1 || Metres(R.Start.Lon, R.Start.Lat, Stops[0].Lon, Stops[0].Lat) > StartReachM) return false;
			for (int32 i = 0; i < R.Stops.Num(); ++i)
			{
				if (Metres(R.Stops[i].Lon, R.Stops[i].Lat, Stops[i + 1].Lon, Stops[i + 1].Lat) > StopReachM) return false;
			}
			return true;
		});
	}

	bool MakeGate(const FOsdsFamousRoad& Famous, const TArray<FVector2D>& RouteLonLat, const TArray<FOsdsLapSplit>& Lines, FOsdsLapGate& Out)
	{
		constexpr double LineReachM = 15.0;    // estimate: a kept line further than this from the route is another road
		constexpr double EndPartM = 2000.0;    // the lines are looked for on the first and the last part of the route only
		constexpr double ShortestM = 500.0;
		// The route in metres about the road's start, with no point twice.
		const double Kx = 111320.0 * FMath::Cos(FMath::DegreesToRadians(Famous.Start.Lat)), Ky = 110574.0;
		auto ToM = [&](double Lon, double Lat) { return FVector2d((Lon - Famous.Start.Lon) * Kx, (Lat - Famous.Start.Lat) * Ky); };
		auto ToLonLat = [&](const FVector2d& P) { return FVector2d(Famous.Start.Lon + P.X / Kx, Famous.Start.Lat + P.Y / Ky); };
		TArray<FVector2d> Pts;
		TArray<double> Cum;
		for (const FVector2D& LL : RouteLonLat)
		{
			const FVector2d P = ToM(LL.X, LL.Y);
			if (Pts.Num() > 0 && FVector2d::Distance(Pts.Last(), P) < 0.05) continue;
			Cum.Add(Pts.Num() > 0 ? Cum.Last() + FVector2d::Distance(Pts.Last(), P) : 0.0);
			Pts.Add(P);
		}
		if (Pts.Num() < 2) return false;
		const double Total = Cum.Last();
		auto Nearest = [&](const FVector2d& P, double FromM, double ToM_, double& OutAlongM)
		{
			double Best = TNumericLimits<double>::Max();
			for (int32 i = 0; i + 1 < Pts.Num(); ++i)
			{
				if (Cum[i + 1] < FromM || Cum[i] > ToM_) continue;
				const FVector2d AB = Pts[i + 1] - Pts[i];
				const double U = FMath::Clamp(FVector2d::DotProduct(P - Pts[i], AB) / AB.SizeSquared(), 0.0, 1.0);
				const double D = FVector2d::Distance(P, Pts[i] + AB * U);
				if (D < Best)
				{
					Best = D;
					OutAlongM = FMath::Lerp(Cum[i], Cum[i + 1], U);
				}
			}
			return Best;
		};
		auto At = [&](double AlongM)
		{
			AlongM = FMath::Clamp(AlongM, 0.0, Total);
			int32 i = 0;
			while (i + 2 < Pts.Num() && Cum[i + 1] < AlongM) ++i;
			return FMath::Lerp(Pts[i], Pts[i + 1], (AlongM - Cum[i]) / (Cum[i + 1] - Cum[i]));
		};
		double FromM = 0.0, ToEndM = Total - LineBeforeM;
		const bool bKept = Lines.Num() == 2;
		if (bKept)
		{
			if (Nearest(ToM(Lines[0].Lon, Lines[0].Lat), 0.0, EndPartM, FromM) > LineReachM
				|| Nearest(ToM(Lines[1].Lon, Lines[1].Lat), Total - EndPartM, Total, ToEndM) > LineReachM) return false;
		}
		else
		{
			Nearest(FVector2d::ZeroVector, 0.0, EndPartM, FromM);
			FromM += LineAheadM;
		}
		if (ToEndM - FromM < ShortestM) return false;
		// A line lies across the road as it runs over 10 m there.
		auto LineAt = [&](double AlongM)
		{
			const FVector2d LL = ToLonLat(At(AlongM)), Dir = At(AlongM + 5.0) - At(AlongM - 5.0);
			FOsdsLapSplit L;
			L.Lon = LL.X;
			L.Lat = LL.Y;
			L.BearingDeg = FMath::Fmod(FMath::RadiansToDegrees(FMath::Atan2(Dir.X, Dir.Y)) + 360.0, 360.0);
			return L;
		};
		// The kept start line itself, to the last digit: the ghost's path is measured from it.
		const FOsdsLapSplit Start = bKept ? Lines[0] : LineAt(FromM);
		Out = FOsdsLapGate();
		Out.TrackId = Famous.Id;
		Out.OriginLon = Start.Lon;
		Out.OriginLat = Start.Lat;
		Out.BearingDeg = Start.BearingDeg;
		Out.HalfWidthM = 10.0;  // estimate: the route runs down the middle of a two-way road, or of one side of a wide one
		Out.LapLengthM = ToEndM - FromM;
		Out.Finish = bKept ? Lines[1] : LineAt(ToEndM);
		Out.Course.Add(ToLonLat(At(FromM)));
		for (int32 i = 0; i < Pts.Num(); ++i) if (Cum[i] > FromM && Cum[i] < ToEndM) Out.Course.Add(ToLonLat(Pts[i]));
		Out.Course.Add(ToLonLat(At(ToEndM)));
		return true;
	}
}
