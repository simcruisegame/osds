// Copyright OSDS contributors. All Rights Reserved.

// World Sense without Unreal: sense_test <repo> . Returns non-zero on any failure.
// Hand-made lots, 10,000 random lots against every law, the same bytes twice and with the rows shuffled, broken packs, the
// shipped pack, and (when lab/sense/golden/net.tsv is there) the seeds, inputs and answers the Python side wrote.

#include "sense_checks.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <sstream>

static int Bad = 0, Good = 0;
static void Check(bool bOk, const std::string& What)
{
	if (bOk) { ++Good; return; }
	++Bad;
	if (Bad < 60) std::printf("FAILED: %s\n", What.c_str());
}

static std::string ReadAll(const std::string& Path)
{
	std::ifstream F(Path, std::ios::binary);
	std::stringstream S;
	S << F.rdbuf();
	return S.str();
}

static std::vector<Vec> Box(double X0, double Y0, double X1, double Y1) { return { { X0, Y0 }, { X1, Y0 }, { X1, Y1 }, { X0, Y1 } }; }

struct Flat : Ask
{
	double SlopeX = 0.0, SlopeY = 0.0, StepAtX = 1e9, StepM = 0.0;
	bool bNever = false;
	const char* Under = "ground.lawn";
	const char* GroundAt(Vec) const override { return Under; }
	bool MayStand(Vec, double) const override { return !bNever; }
	double GroundZ(Vec P) const override { return 100.0 + SlopeX * P.X + SlopeY * P.Y + (P.X > StepAtX ? StepM : 0.0); }
};

static int AddHouse(TileIn& T, std::vector<Vec> Ring, bool bHome = true)
{
	BuildingIn B;
	B.Ring = std::move(Ring); B.HeightM = 6.0; B.bHome = bHome;
	T.Buildings.push_back(B);
	return static_cast<int>(T.Buildings.size()) - 1;
}
static void Drive(TileIn& T, int Row, double X, double Y0, double Y1)
{
	T.Buildings[static_cast<size_t>(Row)].bDrive = true;
	T.Buildings[static_cast<size_t>(Row)].DriveC = { X, 0.5 * (Y0 + Y1) };
	T.Drives.push_back({ { X, 0.5 * (Y0 + Y1) }, { 0.0, 1.0 }, Y1 - Y0, 3.2 });
}
static TileIn Street(double Side = 600.0)
{
	TileIn T;
	T.TileX = 16816; T.TileY = 24357; T.Side = Side;
	T.Roads.push_back({ { 0.0, 100.0 }, { Side, 100.0 }, 6.0, 6.0, true }); // along y = 100, 6 m to the back of the walk
	return T;
}

struct Rand
{
	uint64_t S;
	double U() { S = SeedOf(static_cast<int64_t>(S), 7, "rand"); return UnitOf(S); }
	double In(double A, double B) { return A + (B - A) * U(); }
};

/** A made-up neighbourhood: a few streets at an angle, alleys, crooked houses, garages, a pond. */
static TileIn RandomTile(uint64_t Seed)
{
	Rand R{ Seed };
	TileIn T;
	T.TileX = 10000 + static_cast<int64_t>(Seed % 9000); T.TileY = 22000 + static_cast<int64_t>(Seed % 4000); T.Side = R.In(400.0, 560.0);
	const double Turn = R.In(-0.6, 0.6), Mid = 0.5 * T.Side;
	const Vec U{ std::cos(Turn), std::sin(Turn) }, V{ -U.Y, U.X };
	auto At = [&](double X, double Y) { return Vec{ Mid, Mid } + U * (X - Mid) + V * (Y - Mid); };
	const double Pitch = R.In(55.0, 110.0), Lot = R.In(9.0, 30.0), Set = R.In(9.0, 20.0);
	const bool bAlley = R.U() < 0.3, bCross = R.U() < 0.6;
	for (double Y = 10.0; Y < T.Side; Y += Pitch)
	{
		T.Roads.push_back({ At(-100.0, Y), At(T.Side + 100.0, Y + R.In(-10.0, 10.0)), R.In(4.0, 7.0), R.In(4.0, 7.0), true });
		if (bAlley) T.Roads.push_back({ At(-100.0, Y + 0.5 * Pitch), At(T.Side + 100.0, Y + 0.5 * Pitch), 2.5, 2.5, false });
		for (const double Way : { -1.0, 1.0 }) for (double X = 5.0; X < T.Side; X += Lot)
		{
			if (R.U() < 0.08) continue;
			const double W = Least(Lot - (R.U() < 0.25 ? 0.4 : R.In(1.5, 6.0)), R.In(7.0, 16.0)), D = R.In(8.0, 14.0), Tilt = R.In(-0.1, 0.1);
			const Vec C = At(X + 0.5 * Lot, Y + Way * (Set + 0.5 * D)), Ux{ std::cos(Turn + Tilt), std::sin(Turn + Tilt) }, Vx{ -Ux.Y, Ux.X };
			std::vector<Vec> Ring{ C - Ux * (0.5 * W) - Vx * (0.5 * D), C + Ux * (0.5 * W) - Vx * (0.5 * D), C + Ux * (0.5 * W) + Vx * (0.5 * D), C - Ux * (0.5 * W) + Vx * (0.5 * D) };
			if (R.U() < 0.4) { const Vec Q = C + Ux * (0.1 * W) + Vx * (0.1 * D); Ring = { Ring[0], Ring[1], C + Ux * (0.5 * W) + Vx * (0.1 * D), Q, C + Ux * (0.1 * W) + Vx * (0.5 * D), Ring[3] }; }
			if (R.U() < 0.5) std::reverse(Ring.begin(), Ring.end());
			const int Row = AddHouse(T, Ring);
			if (R.U() < 0.5)
			{
				const Vec Dc = At(X + 0.5 * Lot + 0.3 * W, Y + Way * 0.5 * (Set + 5.0));
				T.Buildings[static_cast<size_t>(Row)].bDrive = true;
				T.Buildings[static_cast<size_t>(Row)].DriveC = Dc;
				T.Drives.push_back({ Dc, V, Set - 5.5, 3.2 });
			}
			if (R.U() < 0.3) { const Vec G = At(X + R.In(3.0, 8.0), Y + Way * (Set + D + R.In(5.0, 12.0))); AddHouse(T, { G - U * 2.5 - V * 3.0, G + U * 2.5 - V * 3.0, G + U * 2.5 + V * 3.0, G - U * 2.5 + V * 3.0 }, false); }
		}
	}
	if (bCross) T.Roads.push_back({ At(0.6 * T.Side, -100.0), At(0.6 * T.Side, T.Side + 100.0), 5.0, 5.0, true });
	// Streets that fork at small angles: only some pairs of them make a junction (the audit found an answer that hung on the order).
	if (R.U() < 0.5) for (const double Bend : { 0.3, 0.6 }) T.Roads.push_back({ At(100.0, 10.0), At(100.0, 10.0) + (U * std::cos(Bend) + V * std::sin(Bend)) * 180.0, 4.0, 4.0, true });
	if (R.U() < 0.5) { const Vec W = At(R.In(80.0, 300.0), R.In(80.0, 300.0)); T.Water.push_back({ W, W + U * 30.0, W + U * 35.0 + V * 25.0, W + V * 20.0 }); }
	// Pools, and mapped lines at every angle.
	for (int k = 0; k < 6; ++k) { const Vec W = At(R.In(40.0, 360.0), R.In(40.0, 360.0)); T.Water.push_back({ W, W + U * 8.0, W + U * 8.0 + V * 4.0, W + V * 4.0 }); }
	for (int k = 0; k < 8; ++k) { const Vec W = At(R.In(20.0, 380.0), R.In(20.0, 380.0)); const double A = R.In(0.0, 6.28), L = R.In(5.0, 60.0); const Vec E = W + Vec{ std::cos(A), std::sin(A) } * L; T.Lines.push_back({ W, E, E + V * 9.0 }); }
	if (R.U() < 0.3) T.Place.Add("region:southwest", 1.0);
	Prepare(T);
	return T;
}

/** What Unreal's ground plan would add: refuses at random, but the same everywhere for the same point. */
struct Rough : Flat { bool MayStand(Vec P, double) const override { return DrawAt(std::llround(P.X * 10.0), std::llround(P.Y * 10.0), "rough") > 0.02; } };

int main(int Argc, char** Argv)
{
	const std::string Repo = Argc > 1 ? Argv[1] : ".";
	// Git may check the file out with CRLF; the checks below want to know which lines they have.
	std::string Text = ReadAll(Repo + "/lab/sense/cpp/test.pack.txt");
	Text.erase(std::remove(Text.begin(), Text.end(), '\r'), Text.end());
	Pack P;
	std::string Why;
	if (!LoadPack(Text.data(), Text.size(), P, Why)) { std::printf("the test pack does not load: %s\n", Why.c_str()); return 1; }

	// ---- the pack
	{
		Check(P.IsA(P.FindClass("line.fence.board"), P.FindClass("line")), "a board fence is a line");
		Check(P.IsA(P.FindClass("line.wall.block"), P.FindClass("line")), "so is a block wall");
		Check(!P.IsA(P.FindClass("line.wall.block"), P.FindClass("line.fence")), "a block wall is no fence");
		Check(!P.IsA(P.FindClass("thing"), P.FindClass("line")), "a thing is no line");
		std::string Crlf;
		for (const char C : Text) { if (C == '\n') Crlf += '\r'; Crlf += C; }
		Pack Q;
		Check(LoadPack(Crlf.data(), Crlf.size(), Q, Why) && Q.Classes.size() == P.Classes.size() && Q.Members.size() == P.Members.size(), "CRLF lines read the same");
		auto Swap = [&Text](const std::string& From, const std::string& To) { std::string S = Text; const size_t At = S.find(From); if (At != std::string::npos) S.replace(At, From.size(), To); return S; };
		const struct { const char* What; std::string T; } Broken[] = {
			{ "an empty file", "" },
			{ "another version", Swap("SENSE\t1", "SENSE\t2") },
			{ "a law missing", Swap("LAW\tpanel_m\t2.4\ttest\n", "") },
			{ "a law nobody knows", Swap("LAW\tpanel_m", "LAW\tpanels_m") },
			{ "a file cut short", Text.substr(0, Text.size() / 2) },
			{ "a wrong count", Swap("END\t", "END\t1") },
			{ "an unknown record", Swap("LAW\tpanel_m", "LAWS\tpanel_m") },
			{ "a number that is none", Swap("LAW\tpanel_m\t2.4", "LAW\tpanel_m\t2,4") },
			{ "shares that do not sum to 1", Swap("board\t0.6", "board\t0.7") },
			{ "a word for no class", Swap("WORD\tkind:yard_grill\tthing", "WORD\tkind:yard_grill\tthong") },
			{ "a member with no class", Swap("MEMBER\tgrill\tthing", "MEMBER\tgrill\tthong") },
			{ "an unknown relation", Swap("against_back_wall", "behind_the_wall") },
			{ "a net with a value missing", Swap("b1\t0.1\t0.2", "b1\t0.1") },
			{ "a zero width panel", Swap("LAW\tpanel_m\t2.4", "LAW\tpanel_m\t0") } };
		for (const auto& B : Broken)
		{
			Pack Q2;
			Why.clear();
			const bool bLoaded = LoadPack(B.T.data(), B.T.size(), Q2, Why);
			Check(!bLoaded && !Why.empty() && Q2.Classes.empty() && Q2.Members.empty(), std::string("refused with a reason: ") + B.What);
		}
	}
	// ---- shares
	{
		Facts None, Dry;
		Dry.Add("region:southwest", 1.0);
		Check(std::fabs(ShareOf(P, "home.fence_kind", "block_wall", None) - 0.1) < 1e-9, "the base share");
		Check(std::fabs(ShareOf(P, "home.fence_kind", "block_wall", Dry) - 1.6 / 2.5) < 1e-9, "a fact multiplies and the sum stays 1");
		Facts Half;
		Half.Add("region:southwest", 0.5);
		Check(std::fabs(ShareOf(P, "home.fence_kind", "block_wall", Half) - 0.85 / 1.75) < 1e-9, "half sure moves it half as far");
		Facts Both = Half;
		Both.Add("region:california", 0.9);
		Check(std::fabs(ShareOf(P, "home.fence_kind", "block_wall", Both) - 0.37 / 1.27) < 1e-9, "two regions are one place: the surest counts, never both");
		Both.Add("area:TXW", 1.0);
		Check(std::fabs(ShareOf(P, "home.fence_kind", "block_wall", Both) - 0.2 / 1.1) < 1e-9, "the state's own number goes before a region's");
		Check(AreaFact("TX", 31.76, -106.49) == "area:TXW" && AreaFact("TX", 30.27, -97.74) == "area:TX" && AreaFact("C2", 32.75, -117.13) == "area:C1S" && AreaFact("C2", 33.95, -117.4) == "area:C2S"
			&& AreaFact("C1", 37.76, -122.44) == "area:C1N" && AreaFact("AK", 61.2, -149.9) == "area:AK" && AreaFact("", 0.0, 0.0).empty(), "the areas by place");
		Check(ShareOf(P, "nobody.asks", "yes", None) == 0.0, "an unknown ask is no");
	}

	Flat Ground;
	std::vector<Lot> Lots;
	Result R;
	std::string First;
	auto Lawful = [&](const Pack& Of, const TileIn& T, const std::string& What) { First.clear(); const int N = Breaks(Of, T, R, First); Check(N == 0, What + ": " + First); };
	auto Go = [&](TileIn& T, unsigned Bits = DoFences | DoThings) { Prepare(T); MakeLots(P, T, Lots); Solve(P, T, Lots, Ground, R, Bits); };
	auto Home = [&](int Row) -> const HomeOut& { for (const HomeOut& H : R.Homes) if (H.Row == Row) return H; static const HomeOut None; return None; };
	auto LotOf = [&](int Row) -> const Lot& { for (const Lot& L : Lots) if (L.Row == Row) return L; static const Lot None; return None; };
	auto MetresNear = [&](Vec A, Vec B, double Reach) { double M = 0.0; for (const PanelOut& W : R.Panels) if (PointToSegment(W.A, A, B) < Reach && PointToSegment(W.B, A, B) < Reach) M += Length(W.B - W.A); return M; };

	// ---- two houses share one fence
	{
		TileIn T = Street();
		const int A = AddHouse(T, Box(200, 115, 212, 125)), B = AddHouse(T, Box(218, 115, 230, 125));
		Go(T, DoFences);
		Check(Lots.size() == 2 && R.Homes.size() == 2, "two lots");
		Check(std::fabs(LotOf(A).At(LotOf(A).Right, 0).X - 215.0) < 1e-9 || std::fabs(LotOf(A).At(LotOf(A).Left, 0).X - 215.0) < 1e-9, "the line is half way");
		if (Home(A).bFenced && Home(B).bFenced)
		{
			const double M = MetresNear({ 215, 110 }, { 215, 150 }, 0.2), Deep = 125.0 + 25.0 - 116.5;
			Check(M > Deep - 0.5 && M < Deep + 0.5, "the shared fence stands once: " + std::to_string(M) + " m of " + std::to_string(Deep));
		}
		else Check(false, "both homes drew a fence (choose another tile if the seed changes)");
		int Gates = 0;
		for (const PanelOut& W : R.Panels) Gates += W.bGate;
		Check(Gates == 2, "one gate each");
		Lawful(P, T, "two houses");
		// No hole between one panel and the next at the corners.
		double Loose = 0.0;
		for (const PanelOut& W : R.Panels) for (const Vec E : { W.A, W.B })
		{
			double Near = 1e9;
			for (const PanelOut& O : R.Panels) if (&O != &W) Near = Least(Near, PointToSegment(E, O.A, O.B));
			for (const BuildingIn& H : T.Buildings) Near = Least(Near, RingToPoint(H.Ring, E));
			Loose = Most(Loose, Near);
		}
		Check(Loose <= P.Of(Law::CornerGapMax), "every end meets a panel or a wall: " + std::to_string(Loose) + " m");
	}
	// ---- row houses
	{
		TileIn T = Street();
		std::vector<int> Rows;
		for (int k = 0; k < 6; ++k) Rows.push_back(AddHouse(T, Box(200 + 6.0 * k, 112, 206 + 6.0 * k, 124)));
		Go(T, DoFences);
		const Lot& L = LotOf(Rows[2]);
		Check(L.bRowLeft && L.bRowRight, "a row house has no side yard");
		int Gates = 0, Front = 0;
		for (const PanelOut& W : R.Panels) if (W.A.X > 200.5 && W.A.X < 235.5) { Gates += W.bGate; Front += Least(W.A.Y, W.B.Y) < 123.9; }
		Check(Front == 0, "no side return between row houses");
		Check(Gates == 0, "and no gate there");
		Check(R.Fenced >= 4, "the back yards of the row are fenced: " + std::to_string(R.Fenced));
		Lawful(P, T, "row houses");
	}
	// ---- a corner lot, an alley behind
	{
		TileIn T = Street();
		T.Roads.push_back({ { 238, 100 }, { 238, 400 }, 5.0, 5.0, true });
		const int A = AddHouse(T, Box(210, 115, 222, 125));
		T.Roads.push_back({ { 0, 145 }, { 600, 145 }, 2.5, 2.5, false });
		Go(T);
		const Lot& L = LotOf(A);
		Check(!L.bLost && Most(L.At(L.Right, 0).X, L.At(L.Left, 0).X) < 233.0 - 1.99, "the corner lot stops 2 m short of the side street's walk");
		Check(L.C.Y + L.End <= 145.0 - 2.5 - 2.0 + 1e-6 && L.End > L.Back + 10.0, "and 2 m short of the alley");
		Lawful(P, T, "a corner lot");
	}
	// ---- a lake behind the house: the lot stops short of its shore
	{
		TileIn T = Street();
		const int A = AddHouse(T, Box(200, 112, 212, 122));
		Go(T);
		const double Dry = LotOf(A).C.Y + LotOf(A).End;
		T.Shores.push_back(Box(150, 135, 280, 220));
		Go(T);
		const double Wet = LotOf(A).C.Y + LotOf(A).End;
		Check(Dry > 135.0 && Wet <= 135.0 - P.Of(Law::WaterClear) + 1e-6, "a shore ends the lot: " + std::to_string(Dry) + " m, then " + std::to_string(Wet));
	}
	// ---- a garage behind the house is no home of its own
	{
		TileIn T = Street();
		const int A = AddHouse(T, Box(200, 112, 212, 122));
		AddHouse(T, Box(202, 132, 211, 139)); // 63 m2: the rule by size calls it a home
		Go(T);
		Check(Lots.size() == 1 && Lots[0].Row == A, "a building behind a building has no lot");
	}
	// ---- a steep slope: steps, then stops
	{
		TileIn T = Street();
		const int A = AddHouse(T, Box(200, 115, 212, 125));
		Ground.SlopeY = 0.15;
		Go(T, DoFences);
		const int OnSlope = R.Bays;
		double Step = 0.0;
		for (const PanelOut& W : R.Panels) Step = Most(Step, std::fabs(W.Zb - W.Za));
		Check(Home(A).bFenced && Step > 0.3, "a fence follows a slope");
		Ground.SlopeY = 0.5;
		Go(T, DoFences);
		Check(R.Bays < OnSlope && R.Refused[static_cast<int>(No::Slope)] > 0, "and stops where it is too steep");
		Lawful(P, T, "a slope");
		Ground.SlopeY = 0.0;
	}
	// ---- the gate is on the drive's side; no shed on a hillside
	{
		TileIn T = Street();
		const int A = AddHouse(T, Box(200, 115, 212, 125));
		Drive(T, A, 202.0, 106.0, 115.0);
		Go(T);
		double GateX = 0.0;
		for (const PanelOut& W : R.Panels) if (W.bGate) GateX = 0.5 * (W.A.X + W.B.X);
		Check(GateX > 0.0 && GateX < 200.0, "the gate is on the drive's side");
		Lawful(P, T, "with a drive");
		Ground.SlopeX = 0.14;
		Go(T);
		for (const ThingOut& G : R.Things) Check(G.Draw != "code:shed", "no shed on a slope of 14 %");
		Ground.SlopeX = 0.0;
	}
	// ---- off the tile: nothing, not half a fence
	{
		TileIn T = Street();
		const int A = AddHouse(T, Box(5, 115, 17, 125));
		Go(T);
		Check(LotOf(A).bLost && !Home(A).bFenced && R.Panels.empty() && R.Lost == 1, "a lot that leaves the tile has no fence");
		for (const ThingOut& G : R.Things) Check(G.Draw != "code:shed", "and no shed");
	}
	// ---- a mapped fence stands already
	{
		TileIn T = Street();
		const int A = AddHouse(T, Box(200, 115, 212, 125));
		Go(T, DoFences);
		const double Before = MetresNear({ 188, 150 }, { 224, 150 }, 0.3);
		T.Lines.push_back({ { 180, 151.5 }, { 240, 151.5 } });
		Go(T, DoFences);
		Check(Home(A).bFenced && Before > 20.0 && MetresNear({ 188, 150 }, { 224, 150 }, 0.3) == 0.0, "no guess beside a mapped fence");
	}
	// ---- a mapped line across the back yards: the lots end at it, and nothing cuts it, whichever way it runs
	{
		for (const std::vector<Vec>& Line : { std::vector<Vec>{ { 150, 138 }, { 330, 138 } }, std::vector<Vec>{ { 150, 150 }, { 230, 128 }, { 330, 148 } }, std::vector<Vec>{ { 208, 120 }, { 206, 160 } } })
		{
			size_t Stood = 0;
			for (int k = 0; k < 40; ++k)
			{
				TileIn T = Street();
				T.TileX += k; // other seeds
				for (int h = 0; h < 6; ++h) AddHouse(T, Box(170 + 20.0 * h, 113, 184 + 20.0 * h, 123));
				T.Lines.push_back(Line);
				Go(T);
				Lawful(P, T, "a mapped line");
				Stood += R.Things.size();
				if (Line.size() == 2 && Line[0].Y == Line[1].Y) for (const Lot& L : Lots) Check(L.C.Y + L.End <= 138.0 + 1e-6, "the lot ends at the mapped line");
			}
			Check(Stood > 200, "and things still stand: " + std::to_string(Stood));
		}
	}
	// ---- a pool is in the yard, not the end of it
	{
		TileIn T = Street();
		const int A = AddHouse(T, Box(200, 112, 212, 122));
		T.Shores.push_back(Box(202, 130, 210, 134));
		Go(T);
		Check(LotOf(A).bPool && LotOf(A).End - LotOf(A).Back > 20.0, "a lot with a pool behind the house");
		T.Shores[0] = Box(150, 135, 280, 220);
		Go(T);
		Check(!LotOf(A).bPool, "a lake is no pool");
	}
	// ---- the country
	{
		TileIn T = Street();
		const int A = AddHouse(T, Box(300, 112, 312, 122));
		for (int k = 0; k < 12; ++k) AddHouse(T, Box(20 + 16.0 * k, 78, 32 + 16.0 * k, 88));
		Go(T);
		Check(LotOf(A).bRural == false || LotOf(A).Row == A, "a lot");
		Check(LotOf(A).bRural && !LotOf(6).bRural, "one house alone is the country, a row of them is not");
	}
	// ---- two houses 2 m apart: a gate at the rear corner, nothing down the gap
	{
		for (int k = 0; k < 20; ++k)
		{
			TileIn T = Street();
			T.TileX += k;
			AddHouse(T, Box(200, 115, 212, 125)); AddHouse(T, Box(214, 115, 226, 125));
			Go(T, DoFences);
			for (const PanelOut& W : R.Panels) Check(!(W.A.X > 211.9 && W.A.X < 214.1 && Least(W.A.Y, W.B.Y) < 124.5), "no fence between two houses 2 m apart");
			Lawful(P, T, "a narrow gap");
		}
	}
	// ---- a garage stands there already; a thing keeps to the ground and the part of the lot its class has
	{
		int With = 0, Without = 0;
		for (int k = 0; k < 40; ++k) for (const bool bGarage : { false, true })
		{
			TileIn T = Street();
			T.TileX += k;
			AddHouse(T, Box(200, 115, 212, 125));
			if (bGarage) AddHouse(T, Box(196, 136, 202, 142), false);
			Go(T);
			for (const ThingOut& G : R.Things) (bGarage ? With : Without) += G.Draw == "code:shed";
		}
		Check(With == 0 && Without > 10, "no guessed shed beside a mapped garage: " + std::to_string(With) + ", " + std::to_string(Without));
		TileIn T = Street();
		for (int h = 0; h < 6; ++h) AddHouse(T, Box(170 + 24.0 * h, 113, 184 + 24.0 * h, 123));
		Ground.Under = "ground.paved";
		Go(T);
		Check(R.Things.empty() && R.Refused[static_cast<int>(No::Class)] > 0, "nothing stands on ground its class does not allow");
		Ground.Under = "ground.lawn";
		Pack Front = P;
		Front.Classes[static_cast<size_t>(Front.FindClass("thing"))].Zones = "front";
		Prepare(T); MakeLots(Front, T, Lots); Solve(Front, T, Lots, Ground, R);
		for (const ThingOut& G : R.Things) Check(G.Draw == "code:shed", "nor in a part of the lot it does not belong in: " + G.Draw);
	}
	// ---- the ground plan says no to all: nothing stands
	{
		TileIn T = Street();
		AddHouse(T, Box(200, 115, 212, 125));
		Ground.bNever = true;
		Go(T);
		Check(R.Things.empty(), "nothing stands where the ground plan says no");
		Ground.bNever = false;
	}

	// ---- 10,000 random lots
	{
		size_t LotsSeen = 0, Panels = 0, Things = 0, Fenced = 0, Scenes = 0;
		int Tiles = 0;
		double Worst = 0.0, Sum = 0.0;
		Rough Rand;
		for (uint64_t Seed = 1; LotsSeen < 10000; ++Seed)
		{
			TileIn T = RandomTile(Seed);
			const auto S0 = std::chrono::steady_clock::now();
			MakeLots(P, T, Lots);
			Solve(P, T, Lots, Rand, R);
			const double Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - S0).count();
			Worst = Most(Worst, Ms); Sum += Ms; ++Tiles;
			LotsSeen += Lots.size(); Panels += R.Panels.size(); Things += R.Things.size(); Fenced += static_cast<size_t>(R.Fenced); Scenes += static_cast<size_t>(R.Scenes);
			Lawful(P, T, "random tile " + std::to_string(Seed));
			const std::string Once = Bytes(T, R);
			std::vector<Lot> Lots2;
			Result R2;
			MakeLots(P, T, Lots2);
			Solve(P, T, Lots2, Rand, R2);
			Check(Bytes(T, R2) == Once, "random tile " + std::to_string(Seed) + ": the same bytes twice");
			TileIn Mixed = T;
			struct Rand_ { uint64_t S; } G{ Seed * 77 + 1 };
			auto Shuffle = [&G](auto& Of) { for (size_t i = Of.size(); i > 1; --i) { G.S = SeedOf(static_cast<int64_t>(G.S), 3, "s"); std::swap(Of[i - 1], Of[G.S % i]); } };
			Shuffle(Mixed.Buildings); Shuffle(Mixed.Roads); Shuffle(Mixed.Drives); Shuffle(Mixed.Water); Shuffle(Mixed.Lines);
			MakeLots(P, Mixed, Lots2);
			Solve(P, Mixed, Lots2, Rand, R2);
			Check(Bytes(Mixed, R2) == Once, "random tile " + std::to_string(Seed) + ": the same with the rows shuffled");
		}
		std::printf("random: %d tiles, %zu lots, %zu fenced, %zu panels, %zu things, %zu scenes; %.1f ms a tile, %.1f at worst (no ground plan)\n", Tiles, LotsSeen, Fenced, Panels, Things, Scenes, Sum / Tiles, Worst);
	}

	// ---- limits are kept
	{
		Pack Small = P;
		Small.Laws[static_cast<int>(Law::FenceTrisPerTile)] = 900.0;
		Small.Laws[static_cast<int>(Law::ThingsPerTile)] = 9.0;
		Small.Laws[static_cast<int>(Law::AsksPerTile)] = 40.0;
		for (uint64_t Seed = 1; Seed < 12; ++Seed)
		{
			const TileIn T = RandomTile(Seed);
			MakeLots(Small, T, Lots);
			Solve(Small, T, Lots, Ground, R);
			Lawful(Small, T, "small limits, tile " + std::to_string(Seed));
		}
	}

	// ---- the net's arithmetic on a net small enough to work out by hand
	{
		TileIn T = Street();
		AddHouse(T, Box(200, 115, 212, 125));
		AddHouse(T, Box(230, 115, 245, 125));
		Prepare(T);
		float F[13];
		Features(T, 0, F);
		Check(std::fabs(F[0] - std::log(120.0)) < 1e-5 && std::fabs(F[1] - std::log(12.0)) < 1e-5 && std::fabs(F[2] - std::log(10.0)) < 1e-5 && std::fabs(F[4] - 1.0) < 1e-5, "area, long, short, fill");
		Check(std::fabs(F[5] - 0.1) < 1e-5 && std::fabs(F[10] - 31.5 / 30.0) < 1e-5 && std::fabs(F[11] - 4.0) < 1e-5, "one neighbour 31.5 m away, none much bigger");
		double Raw[3], Q[3];
		const double Prior[2] = { 0.15, 0.85 };
		Check(NetRaw(P, "roof", F, Raw) && std::fabs(Raw[0] + Raw[1] - 1.0) < 1e-9, "odds sum to 1");
		Check(NetAnswer(P, "roof", F, Prior, Q) && std::fabs(Q[0] + Q[1] - 1.0) < 2e-3 && Q[1] * 1024.0 == std::floor(Q[1] * 1024.0), "answers are whole 1024ths");
		Check(!NetRaw(P, "use", F, Raw) && UseOf(P, F, true) == -1, "a net that is off answers nothing");
		Pack Off = P;
		Off.Nets.clear();
		Check(PitchedChance(Off, F, 0.85) == 0.85, "no net: today's chance");
	}

	// ---- the shipped pack
	const std::string Shipped = ReadAll(Repo + "/data/knowledge/sense/sense.pack.txt");
	Pack Real;
	if (Shipped.empty()) std::printf("no shipped pack yet\n");
	else
	{
		const bool bReal = LoadPack(Shipped.data(), Shipped.size(), Real, Why);
		Check(bReal, "the shipped pack loads: " + Why);
		if (bReal) std::printf("shipped pack: %zu classes, %zu words, %zu asks, %zu members, %zu scenes, nets:%s%s\n", Real.Classes.size(), Real.Words.size(), Real.Asks.size(), Real.Members.size(), Real.Scenes.size(),
			Real.FindNet("use") && Real.FindNet("use")->Enabled ? " use" : "", Real.FindNet("roof") && Real.FindNet("roof")->Enabled ? " roof" : "");
		size_t N = 0;
		for (uint64_t Seed = 1; bReal && Seed < 30; ++Seed)
		{
			const TileIn T = RandomTile(Seed);
			MakeLots(Real, T, Lots);
			Solve(Real, T, Lots, Ground, R);
			N += R.Panels.size();
			Lawful(Real, T, "shipped pack, tile " + std::to_string(Seed));
		}
	}

	// ---- a whole tract: the fences seen are the share in the book
	if (!Real.Asks.empty())
	{
		const struct { const char* Area; double LotM; } Tracts[] = { { "area:AZ", 17.0 }, { "area:NV", 15.0 }, { "area:C2S", 16.0 }, { "area:IL", 11.0 }, { "area:TX", 19.0 }, { "area:ME", 30.0 } };
		for (const auto& Tr : Tracts)
		{
			size_t Homes = 0;
			int Fenced = 0, Block = 0, Worst = 0;
			for (int k = 0; k < 4; ++k)
			{
				TileIn T;
				T.TileX = 12340 + 7 * k; T.TileY = 26400 + 5 * k; T.Side = 510.0;
				for (double Y = 20.0; Y < 480.0; Y += 81.0)
				{
					T.Roads.push_back({ { 0.0, Y }, { 510.0, Y }, 6.4, 6.4, true });
					for (double X = 1.0; X + Tr.LotM < 509.0; X += Tr.LotM) for (const double Way : { -1.0, 1.0 })
					{
						const double Y0 = Y + Way * 12.5, Y1 = Y + Way * 27.0;
						AddHouse(T, Box(X + 1.7, Least(Y0, Y1), X + Tr.LotM - 1.8, Most(Y0, Y1)));
					}
				}
				T.Place.Add(Tr.Area, 1.0);
				Prepare(T); MakeLots(Real, T, Lots); Solve(Real, T, Lots, Ground, R, DoFences);
				Check(R.Dropped == 0 || Lots.size() > 400, std::string("no home of a tract loses its fence to the limit, ") + Tr.Area);
				Lawful(Real, T, "a tract");
				for (const Lot& L : Lots) Homes += !L.bLost && L.bBack;
				for (const HomeOut& H : R.Homes) { Fenced += H.bFenced; Block += H.bFenced && H.Kind == "block_wall"; }
				Worst = std::max(Worst, R.Tris);
			}
			Facts Here;
			Here.Add(Tr.Area, 1.0);
			const double Seen = static_cast<double>(Fenced) / Most(1.0, static_cast<double>(Homes)), Book = ShareOf(Real, "home.back_fence", "yes", Here);
			std::printf("tract %s: %zu homes in 4 tiles, %.0f %% fenced, the book says %.0f %%; block walls %.0f %% of fences, the book %.0f %%; %d triangles at most a tile\n", Tr.Area, Homes, 100.0 * Seen, 100.0 * Book,
				100.0 * Block / Most(1.0, static_cast<double>(Fenced)), 100.0 * ShareOf(Real, "home.fence_kind", "block_wall", Here), Worst);
			Check(std::fabs(Seen - Book) <= 0.05, std::string("the fenced share is the book's, ") + Tr.Area);
		}
		// Every area has its own number: none falls to the bare base row unless its number is the same.
		for (const char* Ask_ : { "home.back_fence", "home.fence_front", "home.fence_kind", "home.condenser" })
		{
			const AskRow& A = Real.Asks[static_cast<size_t>(Real.AskAt.at(Ask_))];
			for (const char* Area : { "AL","AK","AZ","AR","CO","CT","DE","DC","FL","GA","HI","ID","IL","IN","IA","KS","KY","LA","ME","MD","MA","MI","MN","MS","MO","MT","NE","NV","NH","NJ","NM","NY","NC","ND","OH","OK","OR","PA","RI","SC","SD","TN","TX","TXW","UT","VT","VA","WA","WV","WI","WY","C1N","C1S","C2N","C2S" })
			{
				Facts F;
				F.Add(std::string("area:") + Area, 1.0);
				F.Add("region:southwest", 1.0);
				Check(PlaceFact(A, F) == std::string("area:") + Area, std::string(Ask_) + " knows " + Area);
			}
		}
	}
	// ---- the net may not turn a small home into a shed
	if (Real.FindNet("use") && Real.FindNet("use")->Enabled)
	{
		for (double W = 5.0; W < 12.0; W += 0.5) for (const bool bRule : { true, false })
		{
			TileIn T = Street();
			const int A = AddHouse(T, Box(200, 115, 200 + W, 124));
			for (int k = 0; k < 8; ++k) AddHouse(T, Box(240 + 15.0 * k, 115, 250 + 15.0 * k, 127));
			Prepare(T);
			float F[13];
			Features(T, A, F);
			const int Use = UseHere(Real, T, A, F, bRule);
			Check(Use != 1 || W * 9.0 < 45.0, "a building of " + std::to_string(W * 9.0) + " m2 with no larger one near is no outbuilding");
		}
	}

	// ---- the golden file (contract, part 6)
	{
		std::ifstream G(Repo + "/lab/sense/golden/net.tsv");
		if (!G) std::printf("no golden file yet: seeds, inputs and answers are not compared\n");
		else
		{
			std::unordered_map<std::string, TileIn> Cases;
			std::unordered_map<std::string, std::vector<std::pair<int, int>>> RowsOf; // file row, our row
			std::string Line;
			int Seeds = 0, Inputs = 0, Answers = 0;
			double WorstF = 0.0, WorstP = 0.0;
			while (std::getline(G, Line))
			{
				if (!Line.empty() && Line.back() == '\r') Line.pop_back();
				if (Line.empty() || Line[0] == '#') continue;
				std::vector<std::string_view> F;
				Detail::Split(Line, '\t', F);
				auto Num = [&F](size_t I) { double V = 0.0; if (I < F.size()) Detail::Number(F[I], V); return V; };
				if (F[0] == "T") { TileIn T; T.Side = Num(2); Cases[std::string(F[1])] = T; }
				else if (F[0] == "B")
				{
					TileIn& T = Cases[std::string(F[1])];
					BuildingIn B;
					B.MinHeightM = Num(3);
					std::vector<std::string_view> Ps, Xy;
					Detail::Split(F[4], ';', Ps);
					for (const std::string_view S : Ps) { Detail::Split(S, ',', Xy); Vec V; Detail::Number(Xy[0], V.X); Detail::Number(Xy[1], V.Y); B.Ring.push_back(V); }
					RowsOf[std::string(F[1])].emplace_back(static_cast<int>(Num(2)), static_cast<int>(T.Buildings.size()));
					T.Buildings.push_back(B);
					Prepare(T);
				}
				else if (F[0] == "F" || F[0] == "P")
				{
					const std::string Case(F[1]);
					int Row = -1;
					for (const auto& Q : RowsOf[Case]) if (Q.first == static_cast<int>(Num(2))) Row = Q.second;
					float In[13];
					Features(Cases[Case], Row, In);
					if (F[0] == "F")
					{
						++Inputs;
						for (size_t i = 0; i < 13; ++i) { const double D = std::fabs(In[i] - Num(3 + i)); WorstF = Most(WorstF, D); Check(D <= 1e-3, "golden input " + Case + " " + std::to_string(Row) + " " + FeatureNames[i] + ": ours " + std::to_string(In[i]) + ", theirs " + std::to_string(Num(3 + i))); }
					}
					else
					{
						double Raw[3] = {};
						const NetRow* Net = Real.FindNet(F[3]);
						if (!Net || !Net->Enabled) continue;
						++Answers;
						NetRaw(Real, F[3], In, Raw);
						for (size_t i = 0; i < static_cast<size_t>(Net->Out); ++i) { const double D = std::fabs(Raw[i] - Num(4 + i)); WorstP = Most(WorstP, D); Check(D <= 1e-3, "golden answer " + Case + " " + std::to_string(Row)); }
					}
				}
				else if (F[0] == "H")
				{
					++Seeds;
					const Vec W = WorldOf(Num(1), Num(2), Num(3), { Num(4), Num(5) });
					const double U = DrawAt(std::llround(W.X), std::llround(W.Y), F[6]);
					Check(std::fabs(U - Num(7)) < 1.5e-6, "golden seed " + std::string(F[6]) + ": ours " + std::to_string(U) + ", theirs " + std::string(F[7]));
				}
			}
			std::printf("golden: %d seeds, %d input rows (worst %.6f), %d answer rows (worst %.6f)\n", Seeds, Inputs, WorstF, Answers, WorstP);
			Check(Seeds > 0 && Inputs > 0, "the golden file has seeds and inputs");
		}
	}
	std::printf("%d checks passed, %d failed\n", Good, Bad);
	return Bad ? 1 : 0;
}
