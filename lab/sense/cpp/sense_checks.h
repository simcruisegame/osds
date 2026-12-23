// Copyright OSDS contributors. All Rights Reserved.

#pragma once

// What sense_test and sense_audit share: the result as bytes, and every law tested again from the outside.

#include "OsdsSenseCore.h"

#include <cstring>

using namespace OsdsSenseCore;

/** Everything that came out, without row numbers. */
inline std::string Bytes(const TileIn& T, const Result& R)
{
	std::string S;
	auto Add = [&S](double V) { char B[8]; std::memcpy(B, &V, 8); S.append(B, 8); };
	auto Home = [&](int Row) { const BuildingIn& B = T.Buildings[static_cast<size_t>(Row)]; Add(B.C.X); Add(B.C.Y); };
	for (const PanelOut& P : R.Panels) { Add(P.A.X); Add(P.A.Y); Add(P.B.X); Add(P.B.Y); Add(P.Za); Add(P.Zb); Add(P.HeightM); Add(P.ClassAt); Add(P.bGate); Add(P.bLast); Add(P.Seed); Add(P.RunM); Home(P.Row); }
	for (const ThingOut& G : R.Things) { S += G.Draw + G.Why; Add(G.P.X); Add(G.P.Y); Add(G.Front.X); Add(G.Front.Y); Add(G.Z); Home(G.Row); }
	for (int i = 0; i < static_cast<int>(No::Count); ++i) Add(R.Refused[i]);
	Add(R.Asked); Add(R.Fenced); Add(R.Lost); Add(R.Scenes); Add(R.Tris); Add(R.Bays); Add(R.Dropped); Add(R.WantFence);
	return S;
}

/** Every law, tested again from the outside. Returns the breaks and the first one's name. */
inline int Breaks(const Pack& P, const TileIn& T, const Result& R, std::string& First)
{
	int N = 0;
	auto Break = [&](const std::string& What) { if (N++ == 0) First = What; };
	auto RoadGap = [&](Vec A, Vec B) { double M = 1e9; for (const RoadIn& D : T.Roads) M = Least(M, SegmentToSegment(A, B, D.A, D.B) - Least(D.HalfLeft, D.HalfRight)); return M; };
	auto InDrive = [&](Vec Q, double Pad)
	{
		for (const BoxIn& D : T.Drives)
		{
			const Vec E = Q - D.C;
			if (std::fabs(Dot(E, D.Along)) < 0.5 * D.Len + Pad && std::fabs(Cross(D.Along, E)) < 0.5 * D.Wid + Pad) return true;
		}
		return false;
	};
	for (const PanelOut& W : R.Panels)
	{
		const double Len = Length(W.B - W.A);
		if (Len > Most(P.Of(Law::RunMax), P.Of(Law::Panel) + 0.3) + 1e-6 || Len < 0.01) Break("a panel of " + std::to_string(Len) + " m");
		if (std::fabs(W.Zb - W.Za) > P.Of(Law::PanelStepMax) * std::ceil(Len / P.Of(Law::Panel)) + 1e-9) Break("a panel over the step");
		for (const std::vector<Vec>& Ln : T.Lines) for (size_t i = 0; i + 1 < Ln.size(); ++i) { double S; if (Crossing(W.A, W.B, Ln[i], Ln[i + 1], S) && S * Len > 0.021 && (1.0 - S) * Len > 0.021) Break("a panel through a mapped line at " + std::to_string(S * Len) + " of " + std::to_string(Len) + " m, gate " + std::to_string(W.bGate)); }
		if (RoadGap(W.A, W.B) < 0.0) Break("a panel on a road");
		const int Steps = 8 + static_cast<int>(3.0 * Len);
		for (int k = 0; k <= Steps; ++k)
		{
			const Vec Q = W.A + (W.B - W.A) * (static_cast<double>(k) / Steps);
			if (Q.X < 0.0 || Q.Y < 0.0 || Q.X > T.Side || Q.Y > T.Side) Break("a panel off the tile");
			if (InDrive(Q, 0.0)) Break("a panel on a drive");
			for (const std::vector<Vec>& G : T.Water) if (InRing(G, Q)) Break("a panel in water");
			// A finger's width: a return ends on its own wall.
			for (const BuildingIn& B : T.Buildings) if (B.MinHeightM <= 2.0 && InRing(B.Ring, Q))
			{
				double In = 1e9;
				for (size_t i = 0; i < B.Ring.size(); ++i) In = Least(In, PointToSegment(Q, B.Ring[i], B.Ring[(i + 1) % B.Ring.size()]));
				if (In > 0.03) Break("a panel in a building, " + std::to_string(In) + " m deep");
			}
		}
	}
	for (size_t i = 0; i < R.Things.size(); ++i)
	{
		const ThingOut& G = R.Things[i];
		for (const BuildingIn& B : T.Buildings) if (B.MinHeightM <= 2.0 && RingToPoint(B.Ring, G.P) < G.RadiusM - 1e-6) Break(G.Draw + " in a building");
		if (RoadGap(G.P, G.P) < G.RadiusM) Break(G.Draw + " on a road");
		if (InDrive(G.P, 0.0)) Break(G.Draw + " on a drive");
		for (const std::vector<Vec>& W : T.Water) if (InRing(W, G.P)) Break(G.Draw + " in water");
		for (const std::vector<Vec>& Ln : T.Lines) for (size_t k = 0; k + 1 < Ln.size(); ++k) if (PointToSegment(G.P, Ln[k], Ln[k + 1]) < G.RadiusM + P.Of(Law::MappedGap) - 1e-6) Break(G.Draw + " in a mapped line");
		if (G.Draw == "code:shed") for (size_t j = 0; j < i; ++j) if (R.Things[j].Draw == G.Draw && Length(R.Things[j].P - G.P) < 2.0 * G.RadiusM + P.Of(Law::ShedApart) - 1e-6) Break("two sheds side by side");
		for (size_t j = 0; j < i; ++j) if (Length(R.Things[j].P - G.P) < G.RadiusM + R.Things[j].RadiusM - 1e-6) Break(G.Draw + " in " + R.Things[j].Draw);
		for (const PanelOut& W : R.Panels) if (PointToSegment(G.P, W.A, W.B) < G.RadiusM) Break(G.Draw + " in a fence");
		if (G.Rel == Relation::NearMember)
		{
			bool bPartner = false;
			for (const ThingOut& O : R.Things) bPartner |= &O != &G && O.Row == G.Row && Length(O.P - G.P) < Most(2.0, O.RadiusM + G.RadiusM + 0.11) + 1e-6;
			if (!bPartner) Break(G.Draw + " without its partner");
		}
	}
	for (const HomeOut& H : R.Homes)
	{
		if (H.Things > static_cast<int>(P.Of(Law::ThingsPerHome))) Break("too many things at a home");
		if (!H.bFenced) for (const PanelOut& W : R.Panels) if (W.Row == H.Row) Break("panels of a home without a fence");
	}
	if (R.Tris > P.Of(Law::FenceTrisPerTile)) Break("too many fence triangles");
	if (static_cast<double>(R.Things.size()) > P.Of(Law::ThingsPerTile)) Break("too many things");
	if (R.Asked > static_cast<int>(P.Of(Law::AsksPerTile))) Break("too many questions");
	return N;
}
