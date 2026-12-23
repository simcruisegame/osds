// Copyright OSDS contributors. All Rights Reserved.

// World Sense on real places, without Unreal: sense_audit <pack> <folder of tiles (.tsv)> <folder for pictures> [name x y span]
// Reads the audit tiles of lab/sense/py (contract, part 7), works out lots, fences and things, tests every law from the
// outside, runs again with the rows shuffled, and draws the block with the most fences from above. Returns non-zero when a
// law is broken or an order matters.
//
// The tiles carry no driveways and no graph recipe, so both are made up here: a home is a building used as one, or an
// unused outline of 60 to 350 m2 under 10 m; a drive leads to one end of every home 10 m or more back from its street.

#include "sense_checks.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>

struct Flat : Ask { bool MayStand(Vec, double) const override { return true; } double GroundZ(Vec) const override { return 0.0; } };

static std::string ReadAll(const std::string& Path) { std::ifstream F(Path, std::ios::binary); std::stringstream S; S << F.rdbuf(); return S.str(); }
static double Num(std::string_view S) { double V = 0.0; Detail::Number(S, V); return V; }
static std::vector<Vec> Points(std::string_view S)
{
	std::vector<Vec> Out;
	std::vector<std::string_view> Ps, Xy;
	Detail::Split(S, ';', Ps);
	for (const std::string_view Q : Ps) { Detail::Split(Q, ',', Xy); if (Xy.size() == 2) Out.push_back({ Num(Xy[0]), Num(Xy[1]) }); }
	return Out;
}

struct Tile { TileIn In; std::string Name, Metro, Region; int HomesUsed = 0; };

static bool ReadTile(const std::string& Path, Tile& T)
{
	std::ifstream F(Path);
	std::string Line;
	std::vector<std::string_view> C;
	while (std::getline(F, Line))
	{
		if (!Line.empty() && Line.back() == '\r') Line.pop_back();
		if (Line.empty() || Line[0] == '#') continue;
		Detail::Split(Line, '\t', C);
		if (C[0] == "TILE" && C.size() >= 9) { T.In.TileX = static_cast<int64_t>(Num(C[2])); T.In.TileY = static_cast<int64_t>(Num(C[3])); T.In.Side = Num(C[6]); T.Metro = C[7]; T.Region = C[8]; }
		else if (C[0] == "FACT" && C.size() >= 3) T.In.Place.Add(std::string(C[1]), Num(C[2]));
		else if (C[0] == "B" && C.size() >= 8)
		{
			BuildingIn B;
			B.MinHeightM = Num(C[2]); B.HeightM = Num(C[3]); B.Storeys = static_cast<int>(Num(C[4]));
			B.Ring = Points(C[7]);
			if (B.Ring.size() > 1 && Length(B.Ring.front() - B.Ring.back()) < 1e-6) B.Ring.pop_back();
			double Area; Vec M;
			AreaAndMiddle(B.Ring, Area, M);
			const std::string_view U = C[5];
			const bool bNamed = U == "house" || U == "detached" || U == "residential" || U == "semidetached_house" || U == "terrace" || U == "bungalow" || U == "cabin" || U == "duplex" || U == "single_family" || U == "farmhouse" || U == "home" || U == "static_caravan";
			B.bHome = B.HeightM <= 14.0 && (bNamed || ((U == "-" || U == "yes") && Area < 350.0 && B.HeightM <= 10.0));
			T.In.Buildings.push_back(std::move(B));
		}
		else if (C[0] == "S" && C.size() >= 6)
		{
			const std::vector<Vec> P = Points(C[5]);
			const bool bService = C[4] == "1", bFast = C[2].substr(0, 8) == "motorway" || C[2].substr(0, 5) == "trunk";
			const double Half = Num(C[3]) + (bService ? 0.5 : 2.4); // the kerb and a walk (estimate)
			for (size_t i = 0; i + 1 < P.size(); ++i) T.In.Roads.push_back({ P[i], P[i + 1], Half, Half, !bService && !bFast && C[2] != "path" && C[2] != "track" });
		}
		else if (C[0] == "W" && C.size() >= 3) T.In.Water.push_back(Points(C[2]));
		else if (C[0] == "M" && C.size() >= 4) T.In.Lines.push_back(Points(C[3]));
	}
	if (T.In.Side <= 0.0) return false;
	const bool bDense = T.In.Place.Sure("district:dense_core") >= 0.5 || T.In.Place.Sure("recipe:deco") >= 0.5;
	for (BuildingIn& B : T.In.Buildings) B.bCanHaveFence = !bDense;
	Prepare(T.In);
	return true;
}

/** Drives as the street furniture lays them: 3 to 3.6 m wide to one end of the front wall. */
static void MakeDrives(TileIn& T, const std::vector<Lot>& Lots)
{
	for (const Lot& L : Lots)
	{
		const double U = DrawAt(L.Gx, L.Gy, "audit.drive"), W = 3.0 + 0.6 * DrawAt(L.Gx, L.Gy, "audit.wide");
		if (L.Front < 10.0 || L.A1 - L.A0 < 5.0) continue;
		const double A = U < 0.5 ? L.A0 + 0.5 * W + 0.4 : L.A1 - 0.5 * W - 0.4;
		double End = L.Front;
		while (End < L.Back && !InRing(T.Buildings[static_cast<size_t>(L.Row)].Ring, L.At(A, End))) End += 0.5;
		const double From = 6.0;
		BoxIn D{ L.At(A, 0.5 * (From + End)), L.Out, End - From, W };
		T.Drives.push_back(D);
		T.Buildings[static_cast<size_t>(L.Row)].bDrive = true;
		T.Buildings[static_cast<size_t>(L.Row)].DriveC = D.C;
	}
}

// ---------------------------------------------------------------- a picture, as an uncompressed PNG

struct Picture
{
	int W, H;
	double X0, Y0, K;
	std::vector<uint8_t> Px;
	Picture(int S, Vec C, double Span) : W(S), H(S), X0(C.X - 0.5 * Span), Y0(C.Y - 0.5 * Span), K(S / Span), Px(static_cast<size_t>(S) * S * 3) { for (size_t i = 0; i < Px.size(); i += 3) { Px[i] = 176; Px[i + 1] = 196; Px[i + 2] = 146; } }
	template <class F> void Paint(Vec Lo, Vec Hi, uint32_t Rgb, F&& In)
	{
		const int Xa = static_cast<int>(Within((Lo.X - X0) * K, 0, W)), Xb = static_cast<int>(Within((Hi.X - X0) * K + 1, 0, W)), Ya = static_cast<int>(Within((Lo.Y - Y0) * K, 0, H)), Yb = static_cast<int>(Within((Hi.Y - Y0) * K + 1, 0, H));
		for (int y = Ya; y < Yb; ++y) for (int x = Xa; x < Xb; ++x) if (In(Vec{ X0 + (x + 0.5) / K, Y0 + (y + 0.5) / K }))
		{
			uint8_t* Q = &Px[(static_cast<size_t>(y) * static_cast<size_t>(W) + static_cast<size_t>(x)) * 3];
			Q[0] = static_cast<uint8_t>(Rgb >> 16); Q[1] = static_cast<uint8_t>(Rgb >> 8); Q[2] = static_cast<uint8_t>(Rgb);
		}
	}
	void Line(Vec A, Vec B, double Half, uint32_t Rgb) { Paint({ Least(A.X, B.X) - Half, Least(A.Y, B.Y) - Half }, { Most(A.X, B.X) + Half, Most(A.Y, B.Y) + Half }, Rgb, [&](Vec P) { return PointToSegment(P, A, B) <= Half; }); }
	void Ring(const std::vector<Vec>& R, uint32_t Rgb)
	{
		Vec Lo{ 1e9, 1e9 }, Hi{ -1e9, -1e9 };
		for (const Vec P : R) { Lo = { Least(Lo.X, P.X), Least(Lo.Y, P.Y) }; Hi = { Most(Hi.X, P.X), Most(Hi.Y, P.Y) }; }
		if (R.size() >= 3) Paint(Lo, Hi, Rgb, [&](Vec P) { return InRing(R, P); });
	}
	void Disc(Vec C, double R, uint32_t Rgb) { Line(C, C, R, Rgb); }
	void Save(const std::string& Path) const
	{
		std::string Raw;
		for (int y = 0; y < H; ++y) { Raw += '\0'; Raw.append(reinterpret_cast<const char*>(&Px[static_cast<size_t>(y) * static_cast<size_t>(W) * 3]), static_cast<size_t>(W) * 3); }
		auto Be = [](uint32_t V) { std::string S; for (int i = 3; i >= 0; --i) S += static_cast<char>(V >> (8 * i)); return S; };
		std::string Z = "\x78\x01";
		uint32_t A = 1, B = 0;
		for (const char C : Raw) { A = (A + static_cast<uint8_t>(C)) % 65521; B = (B + A) % 65521; }
		for (size_t At = 0; At < Raw.size(); At += 65535)
		{
			const size_t N = std::min<size_t>(65535, Raw.size() - At);
			Z += static_cast<char>(At + N == Raw.size());
			Z += static_cast<char>(N & 255); Z += static_cast<char>(N >> 8); Z += static_cast<char>(~N & 255); Z += static_cast<char>((~N >> 8) & 255);
			Z.append(Raw, At, N);
		}
		Z += Be(B << 16 | A);
		std::ofstream F(Path, std::ios::binary);
		F << "\x89PNG\r\n\x1a\n";
		auto Chunk = [&](const std::string& T, const std::string& D)
		{
			uint32_t C = 0xffffffffu;
			for (const char Q : T + D) { C ^= static_cast<uint8_t>(Q); for (int i = 0; i < 8; ++i) C = C & 1 ? 0xedb88320u ^ (C >> 1) : C >> 1; }
			F << Be(static_cast<uint32_t>(D.size())) << T << D << Be(~C);
		};
		Chunk("IHDR", Be(static_cast<uint32_t>(W)) + Be(static_cast<uint32_t>(H)) + std::string("\x08\x02\x00\x00\x00", 5));
		Chunk("IDAT", Z);
		Chunk("IEND", "");
	}
};

static void Draw(const Pack& P, const Tile& T, const std::vector<Lot>& Lots, const Result& R, Vec C, double Span, const std::string& Path)
{
	Picture Pic(1100, C, Span);
	for (const Lot& L : Lots) if (!L.bLost && L.bBack) { const Vec Q[] = { L.At(L.Left, L.Front), L.At(L.Right, L.Front), L.At(L.Right, L.End), L.At(L.Left, L.End) }; for (int i = 0; i < 4; ++i) Pic.Line(Q[i], Q[(i + 1) % 4], 0.08, 0x9cb27c); }
	for (const std::vector<Vec>& W : T.In.Water) Pic.Ring(W, 0x7fa8cc);
	for (const RoadIn& D : T.In.Roads) Pic.Line(D.A, D.B, D.HalfLeft, 0xd2cec4);
	for (const RoadIn& D : T.In.Roads) Pic.Line(D.A, D.B, D.HalfLeft - (D.bStreet ? 2.4 : 0.5), 0x707274);
	for (const BoxIn& D : T.In.Drives) { const Vec U = D.Along * (0.5 * D.Len), V = Vec{ -D.Along.Y, D.Along.X } * (0.5 * D.Wid); Pic.Ring({ D.C - U - V, D.C + U - V, D.C + U + V, D.C - U + V }, 0xbab6ac); }
	for (const BuildingIn& B : T.In.Buildings) Pic.Ring(B.Ring, B.bHome && B.Area >= 60.0 ? 0xc49a84 : 0xa59d98);
	for (const std::vector<Vec>& L : T.In.Lines) for (size_t i = 0; i + 1 < L.size(); ++i) Pic.Line(L[i], L[i + 1], 0.2, 0xd040d0);
	const int Vinyl = P.FindClass("line.fence.vinyl"), Block = P.FindClass("line.wall.block"), Chain = P.FindClass("line.fence.chain_link");
	for (const PanelOut& W : R.Panels) { Pic.Line(W.A, W.B, 0.17, W.bGate ? 0xe02020 : W.ClassAt == Vinyl ? 0xffffff : W.ClassAt == Block ? 0xe0b060 : W.ClassAt == Chain ? 0x9098a0 : 0x5a3a1c); Pic.Disc(W.A, 0.24, 0x3a2410); }
	for (const ThingOut& G : R.Things) Pic.Disc(G.P, G.RadiusM, G.bScene ? 0xf07010 : G.Draw == "code:shed" ? 0x7a4630 : G.Draw == "code:condenser" ? 0x404a55 : 0x2050c0);
	Pic.Save(Path);
}

int main(int Argc, char** Argv)
{
	if (Argc < 4) { std::printf("usage: sense_audit <pack> <tiles> <pictures> [name x y span]\n"); return 2; }
	const std::string Text = ReadAll(Argv[1]);
	Pack P;
	std::string Why;
	if (!LoadPack(Text.data(), Text.size(), P, Why)) { std::printf("the pack does not load: %s\n", Why.c_str()); return 1; }
	std::filesystem::create_directories(Argv[3]);
	std::vector<std::string> Files;
	for (const auto& E : std::filesystem::directory_iterator(Argv[2])) if (E.path().extension() == ".tsv") Files.push_back(E.path().string());
	std::sort(Files.begin(), Files.end());
	int Bad = 0;
	size_t AllLots = 0, AllTris = 0, AllWant = 0, AllDropped = 0, AllFenced = 0, AllLost = 0, AllPanels = 0, AllThings = 0, AllHomes = 0, AllScenes = 0;
	int Refused[static_cast<int>(No::Count)] = {};
	std::vector<double> Times;
	std::printf("%-26s %-18s %5s %5s %6s %5s %6s %6s %6s %5s %6s\n", "tile", "region", "homes", "lots", "fenced", "lost", "tris", "things", "scenes", "asked", "ms");
	std::map<std::string, std::map<std::string, int>> Kinds;
	int Pools = 0, PoolsFenced = 0, Rural = 0, RuralFenced = 0;
	double Beside = 0.0, Metres = 0.0;
	for (const std::string& File : Files)
	{
		Tile T;
		T.Name = std::filesystem::path(File).stem().string();
		if (Argc > 4 && T.Name != Argv[4]) continue;
		if (!ReadTile(File, T)) { std::printf("%s: not an audit tile\n", File.c_str()); ++Bad; continue; }
		std::vector<Lot> Lots;
		MakeLots(P, T.In, Lots);
		MakeDrives(T.In, Lots);
		Flat Q;
		Result R;
		const auto S0 = std::chrono::steady_clock::now();
		MakeLots(P, T.In, Lots);
		Solve(P, T.In, Lots, Q, R);
		const double Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - S0).count();
		std::string First;
		const int Broken = Breaks(P, T.In, R, First);
		if (Broken) { std::printf("LAW BROKEN %d times on %s: %s\n", Broken, T.Name.c_str(), First.c_str()); ++Bad; }
		TileIn Mixed = T.In;
		uint64_t Dice = 5;
		auto Shuffle = [&Dice](auto& Of) { for (size_t i = Of.size(); i > 1; --i) { Dice = SeedOf(static_cast<int64_t>(Dice), 3, "s"); std::swap(Of[i - 1], Of[Dice % i]); } };
		Shuffle(Mixed.Buildings); Shuffle(Mixed.Roads); Shuffle(Mixed.Drives); Shuffle(Mixed.Water); Shuffle(Mixed.Lines);
		std::vector<Lot> Lots2;
		Result R2;
		MakeLots(P, Mixed, Lots2);
		Solve(P, Mixed, Lots2, Q, R2);
		if (Bytes(T.In, R) != Bytes(Mixed, R2)) { std::printf("ORDER MATTERS on %s\n", T.Name.c_str()); ++Bad; }
		size_t Homes = 0;
		for (const BuildingIn& B : T.In.Buildings) Homes += B.bHome && B.Area >= 60.0 && B.Area <= 600.0;
		std::printf("%-26s %-18s %5zu %5zu %6d %5d %6zu %6zu %6d %5d %6.1f\n", T.Name.c_str(), T.Region.c_str(), Homes, Lots.size(), R.Fenced, R.Lost, static_cast<size_t>(R.Tris), R.Things.size(), R.Scenes, R.Asked, Ms);
		AllHomes += Homes; AllLots += Lots.size(); AllFenced += static_cast<size_t>(R.Fenced); AllLost += static_cast<size_t>(R.Lost); AllPanels += R.Panels.size(); AllThings += R.Things.size(); AllScenes += static_cast<size_t>(R.Scenes);
		for (int i = 0; i < static_cast<int>(No::Count); ++i) Refused[i] += R.Refused[i];
		Times.push_back(Ms);
		AllTris += static_cast<size_t>(R.Tris); AllWant += static_cast<size_t>(R.WantFence); AllDropped += static_cast<size_t>(R.Dropped);
		for (size_t i = 0; i < Lots.size(); ++i)
		{
			const Lot& L = Lots[i];
			const HomeOut& H = R.Homes[i];
			if (H.bFenced) ++Kinds[T.Name][H.Kind];
			Pools += L.bPool; PoolsFenced += L.bPool && H.bFenced; Rural += L.bRural; RuralFenced += L.bRural && H.bFenced;
			for (const PanelOut& W : R.Panels) if (W.Row == L.Row) { const double M = Length(W.B - W.A); Metres += M; if (L.OutOf((W.A + W.B) * 0.5) < L.Back - 0.6) Beside += M; }
		}
		// The 170 m square with the most fence in it.
		double Span = 170.0;
		Vec Best{ 0.5 * T.In.Side, 0.5 * T.In.Side };
		int Most_ = -1;
		for (double Y = 85.0; Y <= T.In.Side - 85.0; Y += 25.0) for (double X = 85.0; X <= T.In.Side - 85.0; X += 25.0)
		{
			int N = 0;
			for (const PanelOut& W : R.Panels) N += std::fabs(W.A.X - X) < 85.0 && std::fabs(W.A.Y - Y) < 85.0;
			if (N > Most_) { Most_ = N; Best = { X, Y }; }
		}
		if (Argc > 7) { Best = { Num(Argv[5]), Num(Argv[6]) }; Span = Num(Argv[7]); }
		Draw(P, T, Lots, R, Best, Span, std::string(Argv[3]) + "/" + T.Name + ".png");
	}
	if (Times.empty()) { std::printf("no tiles\n"); return 1; }
	std::sort(Times.begin(), Times.end());
	std::printf("all: %zu tiles, %zu homes, %zu lots, %zu fenced (%.0f %% of the lots not lost), %zu lost at a tile edge (%.0f %%), %zu pieces, %zu things, %zu scenes; ms median %.1f, 95th %.1f, worst %.1f (no ground plan)\n", Times.size(), AllHomes, AllLots, AllFenced,
		100.0 * static_cast<double>(AllFenced) / Most(1.0, static_cast<double>(AllLots - AllLost)), AllLost, 100.0 * static_cast<double>(AllLost) / Most(1.0, static_cast<double>(AllLots)), AllPanels, AllThings, AllScenes, Times[Times.size() / 2], Times[Times.size() * 95 / 100], Times.back());
	std::printf("fences: %zu homes drew one, %zu stand, %zu left out for the triangle limit; %zu triangles; %.0f %% of the metres beside the house; pool lots %d, fenced %d; country lots %d, fenced %d\n", AllWant, AllFenced, AllDropped, AllTris, 100.0 * Beside / Most(1.0, Metres), Pools, PoolsFenced, Rural, RuralFenced);
	for (const auto& K : Kinds) { std::printf("  %-26s", K.first.c_str()); for (const auto& N : K.second) std::printf(" %s %d,", N.first.c_str(), N.second); std::printf("\n"); }
	std::printf("refused:");
	for (int i = 0; i < static_cast<int>(No::Count); ++i) if (Refused[i]) std::printf(" %s %d,", NoName(i), Refused[i]);
	std::printf("\n%d tiles with a broken law or a result that hangs on the order\n", Bad);
	return Bad ? 1 : 0;
}
