// Copyright OSDS contributors. All Rights Reserved.

#pragma once

// World Sense, the core (docs/adr/0013-world-sense.md): the pack, shares, laws, lots, fences, things, scenes and the two
// small nets. Standard C++20 only and no Unreal, so lab/sense/cpp can test it on thousands of lots in seconds. No
// exceptions, no RTTI, no clock and no global state: the same input gives the same bytes on every PC.
//
// Frame: tile metres, x east, y south, from the tile's north-west corner.

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace OsdsSenseCore
{
	// ------------------------------------------------------------------ small maths

	struct Vec
	{
		double X = 0.0, Y = 0.0;
	};
	inline Vec operator+(Vec A, Vec B) { return { A.X + B.X, A.Y + B.Y }; }
	inline Vec operator-(Vec A, Vec B) { return { A.X - B.X, A.Y - B.Y }; }
	inline Vec operator*(Vec A, double K) { return { A.X * K, A.Y * K }; }
	inline double Dot(Vec A, Vec B) { return A.X * B.X + A.Y * B.Y; }
	inline double Cross(Vec A, Vec B) { return A.X * B.Y - A.Y * B.X; }
	inline double Length(Vec A) { return std::sqrt(A.X * A.X + A.Y * A.Y); }
	inline double Least(double A, double B) { return A < B ? A : B; }
	inline double Most(double A, double B) { return A > B ? A : B; }
	inline double Within(double V, double A, double B) { return V < A ? A : V > B ? B : V; }
	inline double Mix(double A, double B, double T) { return A + (B - A) * T; }

	inline bool InRing(const std::vector<Vec>& Ring, Vec P)
	{
		bool bIn = false;
		for (size_t i = 0, j = Ring.size() - 1; i < Ring.size(); j = i++)
		{
			const Vec A = Ring[i], B = Ring[j];
			if ((A.Y > P.Y) != (B.Y > P.Y) && P.X < (B.X - A.X) * (P.Y - A.Y) / (B.Y - A.Y) + A.X) bIn = !bIn;
		}
		return bIn;
	}

	inline double PointToSegment(Vec P, Vec A, Vec B)
	{
		const Vec D = B - A;
		const double L2 = Dot(D, D);
		const double T = L2 > 0.0 ? Within(Dot(P - A, D) / L2, 0.0, 1.0) : 0.0;
		return Length(P - (A + D * T));
	}

	/** Where segment A-B crosses C-D, as a share of A-B; false when they do not. */
	inline bool Crossing(Vec A, Vec B, Vec C, Vec D, double& T)
	{
		const Vec R = B - A, S = D - C;
		const double Det = Cross(R, S);
		if (std::fabs(Det) < 1e-12) return false;
		T = Cross(C - A, S) / Det;
		const double U = Cross(C - A, R) / Det;
		return T >= 0.0 && T <= 1.0 && U >= 0.0 && U <= 1.0;
	}

	inline double SegmentToSegment(Vec A, Vec B, Vec C, Vec D)
	{
		double T;
		if (Crossing(A, B, C, D, T)) return 0.0;
		return Least(Least(PointToSegment(A, C, D), PointToSegment(B, C, D)), Least(PointToSegment(C, A, B), PointToSegment(D, A, B)));
	}

	inline double RingToPoint(const std::vector<Vec>& Ring, Vec P)
	{
		if (InRing(Ring, P)) return 0.0;
		double Best = 1e18;
		for (size_t i = 0; i < Ring.size(); ++i) Best = Least(Best, PointToSegment(P, Ring[i], Ring[(i + 1) % Ring.size()]));
		return Best;
	}

	// ------------------------------------------------------------------ the pack

	enum class Law : int
	{
		FrontStreetMax, HomeMinM2, HomeMaxM2, SideMax, BackMax, BackMin, RowGap, RoadClear, WaterClear, LineReturnBehind,
		Panel, GateW, PanelStepMax, CornerGapMax, FlatSlopeMax, DriveMargin, DoorClear, MappedLine, SharedLine, SharedLineDeg,
		SidingMaxH, BlockCell, BlockHabit, SceneCell, ThingsPerHome, ThingsPerTile, FenceTrisPerTile, AsksPerTile,
		NarrowGap, RunMax, RunSag, RuralHomes, PoolMaxM2, ShedApart, SmallBuildingM2, MappedGap,
		OutbuildingSureM2, OutbuildingMaxM2, OutbuildingHomeM, OutbuildingOdds,
		Count
	};
	inline constexpr int LawCount = static_cast<int>(Law::Count);
	inline const char* LawName(int I)
	{
		static const char* const Names[LawCount] = { "front_street_max_m", "home_min_m2", "home_max_m2", "side_max_m", "back_max_m", "back_min_m",
			"row_gap_m", "road_clear_m", "water_clear_m", "line_return_behind_m", "panel_m", "gate_w_m", "panel_step_max_m", "corner_gap_max_m",
			"flat_slope_max", "drive_margin_m", "door_clear_m", "mapped_line_m", "shared_line_m", "shared_line_deg", "siding_max_h_m", "block_cell_m",
			"block_habit", "scene_cell_m", "things_per_home", "things_per_tile", "fence_tris_per_tile", "asks_per_tile",
			"narrow_gap_m", "run_max_m", "run_sag_m", "rural_homes", "pool_max_m2", "shed_apart_m", "small_building_m2", "mapped_gap_m",
			"outbuilding_sure_m2", "outbuilding_max_m2", "outbuilding_home_m", "outbuilding_odds" };
		return Names[I];
	}

	struct ClassRow
	{
		std::string Id, Parent, StandsOn, Zones;
		double HMin = 0.0, HMax = 0.0, Radius = 0.0;
		bool Solid = false, SeeThrough = false, FlatOnly = false;
		int End = 0; // one past its last descendant: "is a" is a range test
	};
	struct FactTimes { std::string Option, Fact; double Times = 1.0; int At = 0; }; // At: its option's place in the ask
	struct OptionRow { std::string Option; double P = 0.0; };
	struct AskRow
	{
		std::string Id;
		std::vector<OptionRow> Options;
		std::vector<FactTimes> Facts;
		bool YesNo() const { return Options.size() == 1; }
	};
	enum class Relation : int { AgainstBackWall, AgainstSideWall, BackCorner, BackMiddle, NearMember, Count };
	inline const char* RelationName(Relation R)
	{
		static const char* const Names[] = { "against_back_wall", "against_side_wall", "back_corner", "back_middle", "near_member" };
		return Names[static_cast<int>(R)];
	}
	struct MemberRow
	{
		std::string Id, Draw, Zone, Ask, Needs; // Needs: a member's id, "fence" or "-"
		int ClassAt = -1, Count = 1;
		Relation Rel = Relation::BackMiddle;
		double MinBackM = 0.0, RadiusM = 0.0;
	};
	struct ScenePart { std::string Draw; Relation Rel = Relation::BackMiddle; double RadiusM = 0.8; int ClassAt = -1; };
	struct SceneRow { std::string Id, Needs; double Weight = 0.0, MinBackM = 0.0; std::vector<ScenePart> Parts; };
	struct NetRow
	{
		std::string Name;
		int In = 0, Hid = 0, Out = 0;
		double Strength = 0.0, MinSure = 1.0;
		bool Enabled = false;
		std::vector<std::string> Inputs, Classes;
		std::vector<double> Mean, Std, TrainShare, W1, B1, W2, B2, PriorYes, PriorNo;
	};

	struct Pack
	{
		std::vector<ClassRow> Classes;
		std::unordered_map<std::string, int> ClassAt, Words, AskAt;
		double Laws[LawCount] = {};
		std::vector<AskRow> Asks;
		std::vector<MemberRow> Members;
		std::vector<SceneRow> Scenes;
		std::vector<NetRow> Nets;

		double Of(Law L) const { return Laws[static_cast<int>(L)]; }
		int FindClass(const std::string& Id) const { const auto It = ClassAt.find(Id); return It == ClassAt.end() ? -1 : It->second; }
		int ClassOfWord(const std::string& Word) const { const auto It = Words.find(Word); return It == Words.end() ? -1 : It->second; }
		bool IsA(int What, int Of_) const { return What >= 0 && Of_ >= 0 && What >= Of_ && What < Classes[static_cast<size_t>(Of_)].End; }
		const NetRow* FindNet(std::string_view Name) const { for (const NetRow& N : Nets) if (N.Name == Name) return &N; return nullptr; }
	};

	inline const char* const FeatureNames[13] = { "ln_area", "ln_long", "ln_short", "aspect", "fill", "near50", "near120", "ln_med", "ln_rel", "ln_big", "d1", "d_bigger", "on_tile" };

	namespace Detail
	{
		inline void Split(std::string_view Line, char By, std::vector<std::string_view>& Out)
		{
			Out.clear();
			for (;;)
			{
				const size_t At = Line.find(By);
				Out.push_back(Line.substr(0, At));
				if (At == std::string_view::npos) return;
				Line.remove_prefix(At + 1);
			}
		}
		inline bool Number(std::string_view S, double& Out)
		{
			if (!S.empty() && S.front() == '+') S.remove_prefix(1);
			const auto R = std::from_chars(S.data(), S.data() + S.size(), Out);
			return R.ec == std::errc() && R.ptr == S.data() + S.size() && std::isfinite(Out);
		}
		inline bool RelationOf(std::string_view S, Relation& Out)
		{
			for (int i = 0; i < static_cast<int>(Relation::Count); ++i) if (S == RelationName(static_cast<Relation>(i))) { Out = static_cast<Relation>(i); return true; }
			return false;
		}
		inline bool HasWord(std::string_view List, std::string_view Word)
		{
			std::vector<std::string_view> Parts;
			Split(List, ',', Parts);
			return std::find(Parts.begin(), Parts.end(), Word) != Parts.end();
		}
		inline bool GoodDraw(std::string_view D) { return (D.substr(0, 6) == "model:" && D.size() > 6) || D == "code:shed" || D == "code:condenser"; }
	}

	/** Reads a pack (sense.pack.txt, version 1). False with a reason when anything is missing, unknown or out of range; Out is then empty. */
	inline bool LoadPack(const char* Text, size_t N, Pack& Out, std::string& Why)
	{
		using namespace Detail;
		Out = Pack();
		Why.clear();
		Pack P;
		std::string_view Rest(Text, N);
		if (Rest.substr(0, 3) == "\xEF\xBB\xBF") { Why = "the file starts with a byte order mark"; return false; }
		std::vector<std::string_view> F;
		std::vector<bool> LawSeen(static_cast<size_t>(LawCount), false);
		int LineNo = 0, Records = 0, Stage = 0;
		bool bHead = false, bEnd = false;
		auto Bad = [&](const std::string& What) { Why = "line " + std::to_string(LineNo) + ": " + What; return false; };
		auto AskOf = [&P](std::string_view Id) -> AskRow&
		{
			const auto It = P.AskAt.find(std::string(Id));
			if (It != P.AskAt.end()) return P.Asks[static_cast<size_t>(It->second)];
			P.AskAt.emplace(std::string(Id), static_cast<int>(P.Asks.size()));
			P.Asks.emplace_back();
			P.Asks.back().Id = std::string(Id);
			return P.Asks.back();
		};
		static constexpr std::string_view Order[] = { "CLASS", "WORD", "LAW", "SHARE", "FACT", "MEMBER", "SCENE", "NET", "NETV" };
		while (!Rest.empty())
		{
			const size_t Cut = Rest.find('\n');
			std::string_view Line = Rest.substr(0, Cut);
			Rest.remove_prefix(Cut == std::string_view::npos ? Rest.size() : Cut + 1);
			++LineNo;
			if (!Line.empty() && Line.back() == '\r') Line.remove_suffix(1);
			if (Line.empty() || Line.front() == '#') continue;
			if (bEnd) return Bad("something after END");
			Split(Line, '\t', F);
			const std::string_view K = F[0];
			if (!bHead)
			{
				if (K != "SENSE" || F.size() != 2) return Bad("the first line is not SENSE");
				if (F[1] != "1") return Bad("version " + std::string(F[1]) + ", this build reads version 1");
				bHead = true;
				continue;
			}
			double V = 0.0;
			if (K == "END")
			{
				if (F.size() != 2 || !Number(F[1], V) || static_cast<int>(V) != Records) return Bad("END does not match the " + std::to_string(Records) + " records read");
				bEnd = true;
				continue;
			}
			++Records;
			int At = -1;
			for (int i = 0; i < 9; ++i) if (Order[i] == K) At = i;
			if (At < 0) return Bad("unknown record " + std::string(K));
			// NET and NETV may take turns, one net after the other.
			if (At < Stage && !(At == 7 && Stage == 8)) return Bad(std::string(K) + " comes too late");
			Stage = At;
			if (K == "CLASS")
			{
				if (F.size() != 9) return Bad("CLASS needs 8 fields");
				ClassRow C;
				C.Id = F[1]; C.Parent = F[2]; C.StandsOn = F[3]; C.Zones = F[4];
				if (!Number(F[5], C.HMin) || !Number(F[6], C.HMax) || !Number(F[7], C.Radius) || C.HMin < 0.0 || C.HMax < C.HMin || C.Radius < 0.0) return Bad("CLASS " + C.Id + " has a bad size");
				C.Solid = HasWord(F[8], "solid"); C.SeeThrough = HasWord(F[8], "see_through"); C.FlatOnly = HasWord(F[8], "flat_only");
				if (P.ClassAt.count(C.Id)) return Bad("class " + C.Id + " twice");
				const int Me = static_cast<int>(P.Classes.size());
				if (C.Parent != "-")
				{
					const int Up = P.FindClass(C.Parent);
					if (Up < 0) return Bad("class " + C.Id + " comes before its parent " + C.Parent);
					if (P.Classes[static_cast<size_t>(Up)].End != Me) return Bad("class " + C.Id + " is not beside its parent " + C.Parent);
					for (int A = Up; A >= 0; A = P.FindClass(P.Classes[static_cast<size_t>(A)].Parent)) P.Classes[static_cast<size_t>(A)].End = Me + 1;
				}
				C.End = Me + 1;
				P.ClassAt.emplace(C.Id, Me);
				P.Classes.push_back(std::move(C));
			}
			else if (K == "WORD")
			{
				if (F.size() != 3) return Bad("WORD needs 2 fields");
				const int C = P.FindClass(std::string(F[2]));
				if (C < 0) return Bad("word " + std::string(F[1]) + " names no class: " + std::string(F[2]));
				P.Words[std::string(F[1])] = C;
			}
			else if (K == "LAW")
			{
				if (F.size() != 4 || !Number(F[2], V)) return Bad("LAW needs an id, a number and a source");
				int L = -1;
				for (int i = 0; i < LawCount; ++i) if (F[1] == LawName(i)) L = i;
				if (L < 0) return Bad("unknown law " + std::string(F[1]));
				if (V < 0.0) return Bad("law " + std::string(F[1]) + " is under zero");
				P.Laws[L] = V;
				LawSeen[static_cast<size_t>(L)] = true;
			}
			else if (K == "SHARE")
			{
				if (F.size() != 5 || !Number(F[3], V) || V < 0.0 || V > 1.0) return Bad("SHARE needs an ask, an option, a share from 0 to 1 and a source");
				AskRow& A = AskOf(F[1]);
				for (const OptionRow& O : A.Options) if (O.Option == F[2]) return Bad("option " + std::string(F[2]) + " twice");
				A.Options.push_back({ std::string(F[2]), V });
			}
			else if (K == "FACT")
			{
				if (F.size() != 5 || !Number(F[4], V) || V < 0.0) return Bad("FACT needs an ask, an option, a fact and a number");
				if (!P.AskAt.count(std::string(F[1]))) return Bad("a fact for an ask without a share: " + std::string(F[1]));
				AskRow& A = AskOf(F[1]);
				const auto Opt = std::find_if(A.Options.begin(), A.Options.end(), [&F](const OptionRow& O) { return O.Option == F[2]; });
				if (Opt == A.Options.end()) return Bad("a fact for an unknown option: " + std::string(F[2]));
				A.Facts.push_back({ std::string(F[2]), std::string(F[3]), V, static_cast<int>(Opt - A.Options.begin()) });
			}
			else if (K == "MEMBER")
			{
				if (F.size() != 11) return Bad("MEMBER needs 10 fields");
				MemberRow M;
				M.Id = F[1]; M.Draw = F[3]; M.Zone = F[4]; M.Ask = F[6]; M.Needs = F[8];
				M.ClassAt = P.FindClass(std::string(F[2]));
				double C = 0.0;
				if (M.ClassAt < 0) return Bad("member " + M.Id + " names no class: " + std::string(F[2]));
				if (!GoodDraw(M.Draw)) return Bad("member " + M.Id + " cannot be drawn: " + M.Draw);
				if (!RelationOf(F[5], M.Rel)) return Bad("member " + M.Id + " has an unknown relation: " + std::string(F[5]));
				if (!Number(F[7], M.MinBackM) || !Number(F[9], M.RadiusM) || !Number(F[10], C) || M.RadiusM <= 0.0 || C < 1.0 || C > 8.0) return Bad("member " + M.Id + " has a bad number");
				M.Count = static_cast<int>(C);
				if (M.Ask != "-" && !P.AskAt.count(M.Ask)) return Bad("member " + M.Id + " asks for a share nobody gives: " + M.Ask);
				if (M.Needs != "-" && M.Needs != "fence" && std::none_of(P.Members.begin(), P.Members.end(), [&M](const MemberRow& O) { return O.Id == M.Needs; })) return Bad("member " + M.Id + " needs " + M.Needs + ", which is not before it");
				if (M.Rel == Relation::NearMember && (M.Needs == "-" || M.Needs == "fence")) return Bad("member " + M.Id + " is near nothing");
				P.Members.push_back(std::move(M));
			}
			else if (K == "SCENE")
			{
				if (F.size() != 6) return Bad("SCENE needs 5 fields");
				SceneRow S;
				S.Id = F[1]; S.Needs = F[4];
				if (!Number(F[2], S.Weight) || !Number(F[3], S.MinBackM) || S.Weight < 0.0) return Bad("scene " + S.Id + " has a bad number");
				if (S.Needs != "-" && S.Needs != "fence") return Bad("scene " + S.Id + " needs something a scene cannot need: " + S.Needs);
				std::vector<std::string_view> Parts, Two;
				Split(F[5], ';', Parts);
				for (const std::string_view Part : Parts)
				{
					Split(Part, '@', Two);
					ScenePart Q;
					if (Two.size() != 2 || !GoodDraw(Two[0]) || !RelationOf(Two[1], Q.Rel)) return Bad("scene " + S.Id + " has a bad part: " + std::string(Part));
					Q.Draw = Two[0];
					if (S.Parts.empty() && Q.Rel == Relation::NearMember) return Bad("scene " + S.Id + ": the first part leads and is near nothing");
					for (const MemberRow& M : P.Members) if (M.Draw == Q.Draw) { Q.RadiusM = M.RadiusM; Q.ClassAt = M.ClassAt; }
					if (Q.ClassAt < 0 && Q.Draw.substr(0, 6) == "model:")
					{
						Q.ClassAt = P.ClassOfWord("kind:" + Q.Draw.substr(6));
						if (Q.ClassAt >= 0 && P.Classes[static_cast<size_t>(Q.ClassAt)].Radius > 0.0) Q.RadiusM = P.Classes[static_cast<size_t>(Q.ClassAt)].Radius;
					}
					S.Parts.push_back(std::move(Q));
				}
				P.Scenes.push_back(std::move(S));
			}
			else if (K == "NET")
			{
				if (F.size() != 8) return Bad("NET needs 7 fields");
				NetRow Net;
				Net.Name = F[1];
				double A = 0.0, B = 0.0, C = 0.0, E = 0.0;
				if (!Number(F[2], A) || !Number(F[3], B) || !Number(F[4], C) || !Number(F[5], Net.Strength) || !Number(F[6], Net.MinSure) || !Number(F[7], E)) return Bad("NET " + Net.Name + " has a bad number");
				Net.In = static_cast<int>(A); Net.Hid = static_cast<int>(B); Net.Out = static_cast<int>(C); Net.Enabled = E > 0.5;
				if ((Net.Name != "use" && Net.Name != "roof") || P.FindNet(Net.Name)) return Bad("unknown net, or the same one twice: " + Net.Name);
				if (Net.Enabled && (Net.In != 13 || Net.Hid < 1 || Net.Hid > 256 || Net.Out != (Net.Name == "use" ? 3 : 2))) return Bad("NET " + Net.Name + " has sizes this build does not know");
				P.Nets.push_back(std::move(Net));
			}
			else // NETV
			{
				if (F.size() < 4) return Bad("NETV needs a name, a field and values");
				NetRow* Net = nullptr;
				for (NetRow& O : P.Nets) if (O.Name == F[1]) Net = &O;
				if (!Net) return Bad("values for an unknown net: " + std::string(F[1]));
				if (F[2] == "inputs" || F[2] == "classes")
				{
					std::vector<std::string>& Into = F[2] == "inputs" ? Net->Inputs : Net->Classes;
					for (size_t i = 3; i < F.size(); ++i) Into.emplace_back(F[i]);
				}
				else
				{
					std::vector<double>* Into = F[2] == "mean" ? &Net->Mean : F[2] == "std" ? &Net->Std : F[2] == "train_share" ? &Net->TrainShare : F[2] == "w1" ? &Net->W1
						: F[2] == "b1" ? &Net->B1 : F[2] == "w2" ? &Net->W2 : F[2] == "b2" ? &Net->B2 : F[2] == "prior_yes" ? &Net->PriorYes : F[2] == "prior_no" ? &Net->PriorNo : nullptr;
					if (!Into || !Into->empty()) return Bad("unknown field, or the same one twice: " + std::string(F[2]));
					for (size_t i = 3; i < F.size(); ++i) { if (!Number(F[i], V)) return Bad("not a number: " + std::string(F[i])); Into->push_back(V); }
				}
			}
		}
		if (!bHead) { Why = "the file is empty"; return false; }
		if (!bEnd) { Why = "no END line: the file is cut short"; return false; }
		for (int i = 0; i < LawCount; ++i) if (!LawSeen[static_cast<size_t>(i)]) { Why = std::string("law ") + LawName(i) + " is missing"; return false; }
		for (const Law L : { Law::Panel, Law::BlockCell, Law::SceneCell }) if (P.Of(L) < 0.5) { Why = std::string("law ") + LawName(static_cast<int>(L)) + " is too small"; return false; }
		for (const AskRow& A : P.Asks)
		{
			if (A.Options.size() == 1) { if (A.Options[0].Option != "yes") { Why = "ask " + A.Id + " has one option that is not yes"; return false; } continue; }
			double Sum = 0.0;
			for (const OptionRow& O : A.Options) Sum += O.P;
			if (std::fabs(Sum - 1.0) > 0.001) { Why = "the shares of " + A.Id + " do not sum to 1"; return false; }
		}
		for (const NetRow& Net : P.Nets)
		{
			if (!Net.Enabled) continue;
			const size_t I = static_cast<size_t>(Net.In), H = static_cast<size_t>(Net.Hid), O = static_cast<size_t>(Net.Out);
			bool bGood = Net.Mean.size() == I && Net.Std.size() == I && Net.TrainShare.size() == O && Net.W1.size() == I * H && Net.B1.size() == H && Net.W2.size() == H * O && Net.B2.size() == O
				&& Net.Inputs.size() == I && Net.Classes.size() == O;
			for (size_t i = 0; bGood && i < I; ++i) bGood = Net.Inputs[i] == FeatureNames[i] && Net.Std[i] > 0.0;
			const bool bUse = Net.Name == "use";
			if (bGood && bUse) bGood = Net.PriorYes.size() == O && Net.PriorNo.size() == O && Net.Classes[0] == "home" && Net.Classes[1] == "outbuilding" && Net.Classes[2] == "other";
			if (bGood && !bUse) bGood = Net.Classes[0] == "flat" && Net.Classes[1] == "pitched";
			if (!bGood) { Why = "net " + Net.Name + " is not whole"; return false; }
		}
		Out = std::move(P);
		return true;
	}

	// ------------------------------------------------------------------ facts and shares

	struct Facts
	{
		std::vector<std::pair<std::string, double>> Rows;
		void Add(std::string Name, double Sure) { Rows.emplace_back(std::move(Name), Within(Sure, 0.0, 1.0)); }
		double Sure(const std::string& Name) const { double S = 0.0; for (const auto& R : Rows) if (R.first == Name) S = Most(S, R.second); return S; }
	};

	/** The fact that carries the state's own numbers. Code: OsdsWallMix::AreaAt ("TX"; "C1" California's coast, "C2" the rest of it). Two states are not
	 *  one place: California south of 35.8 builds its yard walls of block, and so does Texas west of the Pecos. */
	inline std::string AreaFact(std::string_view Code, double LatDeg, double LonDeg)
	{
		if (Code.empty()) return std::string();
		std::string S = "area:" + std::string(Code);
		if (Code == "C1" || Code == "C2")
		{
			// The survey calls the shore from Malibu to San Diego inland; its homes have the sea's air (a line some 15 km from the water, estimate).
			const double Shore = LatDeg < 33.2 ? Mix(-117.0, -117.2, Within((LatDeg - 32.5) / 0.7, 0.0, 1.0)) : Mix(-117.2, -118.35, Within((LatDeg - 33.2) / 0.8, 0.0, 1.0));
			if (LatDeg < 34.2 && LonDeg < Shore) S = "area:C1";
			S += LatDeg < 35.8 ? "S" : "N";
		}
		else if (Code == "TX" && LonDeg < -103.0) S += "W";
		return S;
	}

	/**
	 * Of the facts that say where a place is, an ask hears one: its area's, else the region it is surest of. Two boxes that overlap are
	 * still one place, so their numbers never multiply. A tie goes to the stronger number, then to the name.
	 */
	inline std::string PlaceFact(const AskRow& A, const Facts& Place)
	{
		std::string Best;
		double Sure = 0.0, Far = 0.0;
		bool bArea = false;
		for (const FactTimes& F : A.Facts)
		{
			const bool bIsArea = F.Fact.compare(0, 5, "area:") == 0;
			if (!bIsArea && F.Fact.compare(0, 7, "region:") != 0) continue;
			const double S = Place.Sure(F.Fact), D = std::fabs(std::log(Most(F.Times, 1e-6)));
			if (S <= 0.0 || (bArea && !bIsArea)) continue;
			if ((bIsArea && !bArea) || S > Sure || (S == Sure && (D > Far || (D == Far && F.Fact < Best)))) { Best = F.Fact; Sure = S; Far = D; bArea = bIsArea; }
		}
		return Best;
	}
	inline bool IsPlaceFact(const std::string& F) { return F.compare(0, 5, "area:") == 0 || F.compare(0, 7, "region:") == 0; }

	/** The shares of all an ask's options at a place: a mixture sums to 1, a yes stays at 0.95 or under. */
	inline void SharesOf(const AskRow& A, const Facts& Place, std::vector<double>& Out)
	{
		const std::string Where = PlaceFact(A, Place);
		Out.clear();
		for (const OptionRow& O : A.Options) Out.push_back(O.P);
		for (const FactTimes& F : A.Facts) if (!IsPlaceFact(F.Fact) || F.Fact == Where) Out[static_cast<size_t>(F.At)] *= 1.0 + Place.Sure(F.Fact) * (F.Times - 1.0);
		if (A.YesNo()) { Out[0] = Within(Out[0], 0.0, 0.95); return; }
		double Sum = 0.0;
		for (const double V : Out) Sum += V;
		for (double& V : Out) V = Sum > 0.0 ? V / Sum : 0.0;
	}
	/** The share of an option at a place; 0 for an ask nobody answers. */
	inline double ShareOf(const Pack& P, const std::string& Ask, const std::string& Option, const Facts& Place)
	{
		const auto It = P.AskAt.find(Ask);
		if (It == P.AskAt.end()) return 0.0;
		const AskRow& A = P.Asks[static_cast<size_t>(It->second)];
		std::vector<double> All;
		SharesOf(A, Place, All);
		for (size_t i = 0; i < A.Options.size(); ++i) if (A.Options[i].Option == Option) return All[i];
		return 0.0;
	}

	/** The option of a mixture that a draw U falls on, or "". */
	inline std::string DrawOption(const Pack& P, const std::string& Ask, const Facts& Place, double U)
	{
		const auto It = P.AskAt.find(Ask);
		if (It == P.AskAt.end()) return std::string();
		const AskRow& A = P.Asks[static_cast<size_t>(It->second)];
		std::vector<double> All;
		SharesOf(A, Place, All);
		for (size_t i = 0; i < All.size(); ++i)
		{
			if (U < All[i]) return A.Options[i].Option;
			U -= All[i];
		}
		return A.Options.empty() ? std::string() : A.Options.back().Option;
	}

	// ------------------------------------------------------------------ seeds

	inline constexpr double WorldMetres = 611.49622628; // a zoom 16 tile at the equator

	inline uint64_t SeedOf(int64_t Gx, int64_t Gy, std::string_view Word)
	{
		uint64_t H = 14695981039346656037ull;
		auto Eat = [&H](uint8_t B) { H = (H ^ B) * 1099511628211ull; };
		for (int i = 0; i < 8; ++i) Eat(static_cast<uint8_t>(static_cast<uint64_t>(Gx) >> (8 * i)));
		for (int i = 0; i < 8; ++i) Eat(static_cast<uint8_t>(static_cast<uint64_t>(Gy) >> (8 * i)));
		for (const char C : Word) Eat(static_cast<uint8_t>(C));
		H ^= H >> 33; H *= 0xff51afd7ed558ccdull; H ^= H >> 33; H *= 0xc4ceb9fe1a85ec53ull; H ^= H >> 33;
		return H;
	}
	inline double UnitOf(uint64_t H) { return static_cast<double>(H >> 40) / 16777216.0; }
	inline double DrawAt(int64_t Gx, int64_t Gy, std::string_view Word) { return UnitOf(SeedOf(Gx, Gy, Word)); }
	/** World metres of a point of a tile (before rounding). */
	inline Vec WorldOf(double TileX, double TileY, double Side, Vec P) { return { (TileX + P.X / Side) * WorldMetres, (TileY + P.Y / Side) * WorldMetres }; }

	// ------------------------------------------------------------------ the tile

	struct BuildingIn
	{
		std::vector<Vec> Ring;
		double MinHeightM = 0.0, HeightM = 0.0;
		int Storeys = 0;
		bool bHome = false;            // may have a lot
		bool bCanHaveFence = true;
		int ThingsInFront = 0;         // stood by the front yard already
		// The drive, when it has one: which end of the house (an along coordinate is worked out from it).
		bool bDrive = false;
		Vec DriveC;
		// Filled by Prepare.
		double Area = 0.0;
		Vec C, Lo, Hi;
		int64_t Gx = 0, Gy = 0;
		bool bOnTile = false;
	};
	/** A piece of road: the half widths reach to the back of its walk. bStreet: a home may front on it. */
	struct RoadIn { Vec A, B; double HalfLeft = 0.0, HalfRight = 0.0; bool bStreet = false; };
	struct BoxIn { Vec C, Along; double Len = 0.0, Wid = 0.0; };
	struct CircleIn { Vec P; double R = 0.0; };

	struct TileIn
	{
		int64_t TileX = 0, TileY = 0;
		double Side = 0.0;
		std::vector<BuildingIn> Buildings;
		std::vector<RoadIn> Roads;
		std::vector<BoxIn> Drives;
		std::vector<std::vector<Vec>> Water;    // outlines: nothing stands inside one. A small one is a pool: it ends no lot
		std::vector<std::vector<Vec>> Shores;   // outlines a lot stops short of, inside or out (water with islands: Ask::Dry knows the rest)
		std::vector<std::vector<Vec>> Taken;    // ground of others: car parks
		std::vector<std::vector<Vec>> Lines;    // mapped fences, walls and hedges
		std::vector<CircleIn> Standing;         // what stands already
		std::vector<Vec> Doors;
		Facts Place;
	};

	inline void AreaAndMiddle(const std::vector<Vec>& Ring, double& Area, Vec& C)
	{
		Area = 0.0; C = {};
		if (Ring.empty()) return;
		const Vec O = Ring[0]; // from a corner: tile coordinates are large beside a shed
		double Twice = 0.0;
		Vec Sum;
		for (size_t i = 0; i < Ring.size(); ++i)
		{
			const Vec A = Ring[i] - O, B = Ring[(i + 1) % Ring.size()] - O;
			const double K = Cross(A, B);
			Twice += K;
			Sum = Sum + (A + B) * K;
		}
		if (std::fabs(Twice) < 1e-9)
		{
			for (const Vec P : Ring) C = C + P * (1.0 / static_cast<double>(Ring.size()));
			return;
		}
		Area = 0.5 * std::fabs(Twice);
		C = O + Sum * (1.0 / (3.0 * Twice));
	}

	/** Areas, middles and seeds of the buildings. Once, before anything below. */
	inline void Prepare(TileIn& T)
	{
		for (BuildingIn& B : T.Buildings)
		{
			AreaAndMiddle(B.Ring, B.Area, B.C);
			B.Lo = { 1e18, 1e18 }; B.Hi = { -1e18, -1e18 };
			for (const Vec P : B.Ring) { B.Lo = { Least(B.Lo.X, P.X), Least(B.Lo.Y, P.Y) }; B.Hi = { Most(B.Hi.X, P.X), Most(B.Hi.Y, P.Y) }; }
			const Vec W = WorldOf(static_cast<double>(T.TileX), static_cast<double>(T.TileY), T.Side, B.C);
			B.Gx = std::llround(W.X); B.Gy = std::llround(W.Y);
			B.bOnTile = B.Ring.size() >= 3 && B.C.X >= 0.0 && B.C.Y >= 0.0 && B.C.X <= T.Side && B.C.Y <= T.Side;
		}
	}

	// ------------------------------------------------------------------ the nets

	/** The share of a circle that lies on the tile (32 x 32 points). */
	inline double ShareOnTile(Vec C, double R, double Side)
	{
		int In = 0, All = 0;
		for (int i = 0; i < 32; ++i) for (int j = 0; j < 32; ++j)
		{
			const double Dx = ((i + 0.5) / 16.0 - 1.0) * R, Dy = ((j + 0.5) / 16.0 - 1.0) * R;
			if (Dx * Dx + Dy * Dy > R * R) continue;
			++All;
			const double X = C.X + Dx, Y = C.Y + Dy;
			In += X >= 0.0 && X <= Side && Y >= 0.0 && Y <= Side;
		}
		return All > 0 ? static_cast<double>(In) / All : 0.0;
	}

	/** The 13 inputs of one building (FeatureNames). After Prepare. */
	inline void Features(const TileIn& T, int Row, float Out[13])
	{
		for (int i = 0; i < 13; ++i) Out[i] = 0.f;
		if (Row < 0 || static_cast<size_t>(Row) >= T.Buildings.size()) return;
		const BuildingIn& B = T.Buildings[static_cast<size_t>(Row)];
		if (B.Ring.size() < 3) return;
		const double Area = Most(B.Area, 1.0);
		Vec U{ 1.0, 0.0 };
		double Longest = 0.0;
		for (size_t i = 0; i < B.Ring.size(); ++i)
		{
			const Vec D = B.Ring[(i + 1) % B.Ring.size()] - B.Ring[i];
			const double L = Length(D);
			if (L > Longest) { Longest = L; U = D * (1.0 / L); }
		}
		const Vec V{ -U.Y, U.X };
		double U0 = 1e18, U1 = -1e18, V0 = 1e18, V1 = -1e18;
		for (const Vec P : B.Ring)
		{
			const double Pu = Dot(P, U), Pv = Dot(P, V);
			U0 = Least(U0, Pu); U1 = Most(U1, Pu); V0 = Least(V0, Pv); V1 = Most(V1, Pv);
		}
		const double Long = Most(Most(U1 - U0, V1 - V0), 0.5), Short = Most(Least(U1 - U0, V1 - V0), 0.5);
		int N50 = 0;
		std::vector<double> Near;
		double D1 = 1e18, DBig = 1e18, Largest = 0.0;
		for (size_t i = 0; i < T.Buildings.size(); ++i)
		{
			const BuildingIn& O = T.Buildings[i];
			if (static_cast<int>(i) == Row || !O.bOnTile || O.Area < 8.0 || O.MinHeightM > 0.5) continue;
			const double D = Length(O.C - B.C);
			D1 = Least(D1, D);
			if (O.Area >= 1.5 * Area) DBig = Least(DBig, D);
			N50 += D <= 50.0;
			if (D <= 120.0) { Near.push_back(O.Area); Largest = Most(Largest, O.Area); }
		}
		std::sort(Near.begin(), Near.end());
		const double S50 = Most(ShareOnTile(B.C, 50.0, T.Side), 1e-6), S120 = ShareOnTile(B.C, 120.0, T.Side);
		const double Med = Near.empty() ? Area : Most(Near[Near.size() / 2], 1.0);
		const double F[13] = { std::log(Area), std::log(Long), std::log(Short), Least(Long / Short, 10.0), Area / (Long * Short), N50 / S50 / 10.0,
			static_cast<double>(Near.size()) / Most(S120, 1e-6) / 30.0, std::log(Med), std::log(Area) - std::log(Med), Near.empty() ? 0.0 : std::log(Largest / Area),
			Least(D1, 120.0) / 30.0, Least(DBig, 120.0) / 30.0, S120 };
		for (int i = 0; i < 13; ++i) Out[i] = static_cast<float>(F[i]);
	}

	/** The net's own odds, before any mixing. False when it is missing or not enabled. */
	inline bool NetRaw(const Pack& P, std::string_view Name, const float In[13], double* Out)
	{
		const NetRow* N = P.FindNet(Name);
		if (!N || !N->Enabled) return false;
		double X[13], L[3], Top = -1e18, Sum = 0.0;
		for (size_t i = 0; i < 13; ++i) X[i] = Within((static_cast<double>(In[i]) - N->Mean[i]) / N->Std[i], -5.0, 5.0);
		const size_t H = static_cast<size_t>(N->Hid), O = static_cast<size_t>(N->Out);
		for (size_t o = 0; o < O; ++o) L[o] = N->B2[o];
		for (size_t h = 0; h < H; ++h)
		{
			double A = N->B1[h];
			for (size_t i = 0; i < 13; ++i) A += N->W1[h * 13 + i] * X[i];
			if (A <= 0.0) continue;
			for (size_t o = 0; o < O; ++o) L[o] += N->W2[o * H + h] * A;
		}
		for (size_t o = 0; o < O; ++o) Top = Most(Top, L[o]);
		for (size_t o = 0; o < O; ++o) { Out[o] = std::exp(L[o] - Top); Sum += Out[o]; }
		for (size_t o = 0; o < O; ++o) Out[o] /= Sum;
		return true;
	}

	/** The net only shifts the odds the caller has (Prior). False when it is missing or not enabled. */
	inline bool NetAnswer(const Pack& P, std::string_view Name, const float In[13], const double* Prior, double* Out)
	{
		double Raw[3];
		if (!NetRaw(P, Name, In, Raw)) return false;
		const NetRow* N = P.FindNet(Name);
		double Top = -1e18, Sum = 0.0;
		const size_t O = static_cast<size_t>(N->Out);
		for (size_t o = 0; o < O; ++o)
		{
			const double Shift = N->Strength * (std::log(Most(Raw[o], 1e-4)) - std::log(Most(N->TrainShare[o], 1e-4)));
			Out[o] = std::log(Most(Prior[o], 1e-4)) + Within(Shift, -2.5, 2.5);
			Top = Most(Top, Out[o]);
		}
		for (size_t o = 0; o < O; ++o) { Out[o] = std::exp(Out[o] - Top); Sum += Out[o]; }
		for (size_t o = 0; o < O; ++o) Out[o] = std::floor(Out[o] / Sum * 1024.0 + 0.5) / 1024.0;
		return true;
	}

	/** Net "use": 0 home, 1 outbuilding, 2 other, -1 not sure enough (today's rule stands). bRuleHome: what that rule says. */
	inline int UseOf(const Pack& P, const float In[13], bool bRuleHome)
	{
		const NetRow* N = P.FindNet("use");
		if (!N || !N->Enabled) return -1;
		double Q[3];
		if (!NetAnswer(P, "use", In, bRuleHome ? N->PriorYes.data() : N->PriorNo.data(), Q)) return -1;
		int Best = 0;
		for (int i = 1; i < 3; ++i) if (Q[i] > Q[Best]) Best = i;
		return Q[Best] >= N->MinSure ? Best : -1;
	}

	/**
	 * The same, held to what a wrong answer costs: a home drawn as a shed loses its roof, windows and drive, a shed drawn as a home only
	 * looks too good. So an outbuilding is small, or stands by a larger building with good odds; else today's rule stands.
	 */
	inline int UseHere(const Pack& P, const TileIn& T, int Row, const float In[13], bool bRuleHome)
	{
		const int Use = UseOf(P, In, bRuleHome);
		if (Use != 1 || Row < 0 || static_cast<size_t>(Row) >= T.Buildings.size()) return Use;
		const BuildingIn& B = T.Buildings[static_cast<size_t>(Row)];
		if (B.Area < P.Of(Law::OutbuildingSureM2)) return Use;
		if (B.Area >= P.Of(Law::OutbuildingMaxM2)) return -1;
		const NetRow* N = P.FindNet("use");
		double Q[3];
		if (!NetAnswer(P, "use", In, bRuleHome ? N->PriorYes.data() : N->PriorNo.data(), Q) || Q[1] < P.Of(Law::OutbuildingOdds)) return -1;
		for (size_t i = 0; i < T.Buildings.size(); ++i)
		{
			const BuildingIn& O = T.Buildings[i];
			if (static_cast<int>(i) != Row && O.bOnTile && O.MinHeightM <= 0.5 && O.Area >= Most(1.25 * B.Area, P.Of(Law::HomeMinM2)) && Length(O.C - B.C) <= P.Of(Law::OutbuildingHomeM)) return Use;
		}
		return -1;
	}

	/** Net "roof": the chance of a pitched roof, from today's chance; that same chance when there is no net. */
	inline double PitchedChance(const Pack& P, const float In[13], double Today)
	{
		const double Prior[2] = { 1.0 - Today, Today };
		double Q[3];
		return NetAnswer(P, "roof", In, Prior, Q) ? Q[1] : Today;
	}

	// ------------------------------------------------------------------ lots

	/** A home's guessed lot, in its own frame: C on the street's centre line, Out away from the street, Along beside it. A guess, never a property line. */
	struct Lot
	{
		int Row = -1;
		int64_t Gx = 0, Gy = 0;
		double Order = 0.0;
		Vec C, Out, Along;
		double A0 = 0.0, A1 = 0.0, Front = 0.0, Back = 0.0; // the house
		double Left = 0.0, Right = 0.0, End = 0.0;          // the lines (along, along, out)
		double RoadM = 0.0;                                 // house to street centre line
		bool bRowLeft = false, bRowRight = false;           // no side yard there
		bool bNarrowLeft = false, bNarrowRight = false;     // a gap nobody fences down the middle of
		bool bRural = false;                                // few homes round it
		bool bPool = false;                                 // a small water outline in its yard
		bool bWide = false;
		bool bLost = false;                                 // a line leaves the tile
		bool bBack = false;                                 // deep enough to be a backyard
		int DriveSide = 0;                                  // -1 left, +1 right, 0 none
		Vec At(double A, double L) const { return C + Along * A + Out * L; }
		double AlongOf(Vec P) const { return Dot(P - C, Along); }
		double OutOf(Vec P) const { return Dot(P - C, Out); }
	};

	namespace Detail
	{
		/** The part of A-B with its Y between Lo and Hi; false when there is none. */
		inline bool ClipY(Vec& A, Vec& B, double Lo, double Hi)
		{
			for (int k = 0; k < 2; ++k)
			{
				const double S = k ? -1.0 : 1.0, Edge = k ? -Hi : Lo;
				const double Ya = S * A.Y, Yb = S * B.Y;
				if (Ya < Edge && Yb < Edge) return false;
				if (Ya < Edge) A = A + (B - A) * ((Edge - Ya) / (Yb - Ya));
				else if (Yb < Edge) B = B + (A - B) * ((Edge - Yb) / (Ya - Yb));
			}
			return true;
		}
		inline Vec Flip(Vec P) { return { P.Y, P.X }; }
	}

	inline void MakeLots(const Pack& P, const TileIn& T, std::vector<Lot>& Out)
	{
		Out.clear();
		std::vector<std::vector<Vec>> Wet, Pools;
		for (const auto* From : { &T.Water, &T.Shores }) for (const std::vector<Vec>& W : *From)
		{
			double Area; Vec C;
			AreaAndMiddle(W, Area, C);
			(Area <= P.Of(Law::PoolMaxM2) ? Pools : Wet).push_back(W);
		}
		const double FrontMax = P.Of(Law::FrontStreetMax), SideMax = P.Of(Law::SideMax), BackMax = P.Of(Law::BackMax), Big = P.Of(Law::HomeMinM2);
		for (size_t b = 0; b < T.Buildings.size(); ++b)
		{
			const BuildingIn& B = T.Buildings[b];
			if (!B.bHome || !B.bOnTile || B.Area < Big || B.Area > P.Of(Law::HomeMaxM2) || B.MinHeightM > 0.5) continue;
			Lot L;
			// 1. The nearest street. A tie goes to the lower coordinates, never to the row order.
			double Best = FrontMax;
			bool bStreet = false;
			for (const RoadIn& R : T.Roads)
			{
				if (!R.bStreet) continue;
				const Vec D = R.B - R.A;
				const double L2 = Dot(D, D);
				if (L2 < 1e-9) continue;
				const Vec Q = R.A + D * Within(Dot(B.C - R.A, D) / L2, 0.0, 1.0);
				const double M = Length(B.C - Q);
				if (M > Best + 1e-9 || M < 1.0) continue;
				if (bStreet && M > Best - 1e-9 && (Q.X > L.C.X || (Q.X == L.C.X && Q.Y >= L.C.Y))) continue;
				Best = M; bStreet = true; L.C = Q; L.Out = (B.C - Q) * (1.0 / M);
			}
			if (!bStreet) continue;
			// A building behind a building is a garage or a back house: it has no street lot of its own.
			bool bBehind = false;
			for (size_t o = 0; o < T.Buildings.size() && !bBehind; ++o)
			{
				const BuildingIn& O = T.Buildings[o];
				if (o == b || O.Ring.size() < 3 || O.Area < Big || O.MinHeightM > 0.5 || InRing(B.Ring, O.C)) continue;
				if (O.Lo.X > Most(B.C.X, L.C.X) || O.Hi.X < Least(B.C.X, L.C.X) || O.Lo.Y > Most(B.C.Y, L.C.Y) || O.Hi.Y < Least(B.C.Y, L.C.Y)) continue;
				std::vector<double> Cuts;
				for (size_t i = 0; i < O.Ring.size(); ++i) { double Tt; if (Crossing(L.C, B.C, O.Ring[i], O.Ring[(i + 1) % O.Ring.size()], Tt)) Cuts.push_back(Tt); }
				if (Cuts.size() < 2) continue;
				const auto Ends = std::minmax_element(Cuts.begin(), Cuts.end());
				bBehind = (*Ends.second - *Ends.first) * Best > 2.0; // a corner that is only touched is no building in front
			}
			if (bBehind) continue;
			L.Row = static_cast<int>(b);
			L.Gx = B.Gx; L.Gy = B.Gy;
			L.Order = DrawAt(B.Gx, B.Gy, "order");
			L.RoadM = Best;
			L.Along = { -L.Out.Y, L.Out.X };
			L.A0 = L.Front = 1e18; L.A1 = L.Back = -1e18;
			for (const Vec Q : B.Ring)
			{
				const double A = L.AlongOf(Q), O = L.OutOf(Q);
				L.A0 = Least(L.A0, A); L.A1 = Most(L.A1, A); L.Front = Least(L.Front, O); L.Back = Most(L.Back, O);
			}
			if (L.Front <= 0.0) continue; // it stands in its street
			if (B.bDrive) L.DriveSide = L.AlongOf(B.DriveC) < 0.5 * (L.A0 + L.A1) ? -1 : 1;
			const double Mid = 0.5 * (L.A0 + L.A1);
			const double Far = Most(L.A1 - L.A0, L.Back - L.Front) + 2.0 * Most(SideMax, BackMax) + 10.0;
			auto NearBox = [&](const BuildingIn& O) { return O.Lo.X < B.C.X + Far && O.Hi.X > B.C.X - Far && O.Lo.Y < B.C.Y + Far && O.Hi.Y > B.C.Y - Far; };
			auto Frame = [&L](Vec Q) { return Vec{ L.AlongOf(Q), L.OutOf(Q) }; };
			auto Blocks = [&](size_t o)
			{
				const BuildingIn& O = T.Buildings[o];
				return o != b && O.Ring.size() >= 3 && O.Area >= Big && O.MinHeightM <= 0.5 && NearBox(O) && !InRing(B.Ring, O.C);
			};
			// 2. The side lines: half way to the neighbour, short of a side street or water.
			double GapL = 2.0 * SideMax, GapR = 2.0 * SideMax;
			for (size_t o = 0; o < T.Buildings.size(); ++o)
			{
				if (!Blocks(o)) continue;
				const BuildingIn& O = T.Buildings[o];
				const bool bRight = L.AlongOf(O.C) > Mid;
				for (size_t i = 0; i < O.Ring.size(); ++i)
				{
					Vec E = Frame(O.Ring[i]), G = Frame(O.Ring[(i + 1) % O.Ring.size()]);
					if (!Detail::ClipY(E, G, L.Front, L.Back)) continue;
					if (bRight) GapR = Least(GapR, Most(0.0, Least(E.X, G.X) - L.A1));
					else GapL = Least(GapL, Most(0.0, L.A0 - Most(E.X, G.X)));
				}
			}
			L.bRowLeft = GapL < P.Of(Law::RowGap); L.bRowRight = GapR < P.Of(Law::RowGap);
			L.bNarrowLeft = GapL < P.Of(Law::NarrowGap); L.bNarrowRight = GapR < P.Of(Law::NarrowGap);
			double SideL = 0.5 * GapL, SideR = 0.5 * GapR;
			auto LimitSide = [&](Vec E, Vec G, double Clear)
			{
				if (!Detail::ClipY(E, G, L.Front, L.Back)) return;
				if (Least(E.X, G.X) > Mid) SideR = Least(SideR, Most(0.0, Least(E.X, G.X) - Clear - L.A1));
				else if (Most(E.X, G.X) < Mid) SideL = Least(SideL, Most(0.0, L.A0 - Most(E.X, G.X) - Clear));
			};
			double End = 2.0 * BackMax;
			auto LimitEnd = [&](Vec E, Vec G, double Clear)
			{
				E = Detail::Flip(E); G = Detail::Flip(G);
				if (!Detail::ClipY(E, G, L.A0 - SideL - Clear, L.A1 + SideR + Clear)) return;
				const double Near = Least(E.X, G.X);
				if (Near > 0.5 * (L.Front + L.Back)) End = Least(End, 2.0 * Most(0.0, Near - Clear - L.Back)); // doubled: End is a gap that is halved below
			};
			auto EachLine = [&](auto&& Limit)
			{
				for (const RoadIn& R : T.Roads)
				{
					const double Clear = Most(R.HalfLeft, R.HalfRight) + P.Of(Law::RoadClear);
					if (PointToSegment(B.C, R.A, R.B) < Far + Clear) Limit(Frame(R.A), Frame(R.B), Clear);
				}
				for (const std::vector<Vec>& W : Wet) for (size_t i = 0; i < W.size(); ++i)
				{
					const Vec E = W[i], G = W[(i + 1) % W.size()];
					if (PointToSegment(B.C, E, G) < Far) Limit(Frame(E), Frame(G), P.Of(Law::WaterClear));
				}
			};
			// A mapped fence, wall or hedge is the best line there is: a lot ends at one that runs its way for 4 m or more.
			auto EachMapped = [&](bool bSide, auto&& Limit)
			{
				for (const std::vector<Vec>& W : T.Lines) for (size_t i = 0; i + 1 < W.size(); ++i)
				{
					if (PointToSegment(B.C, W[i], W[i + 1]) >= Far) continue;
					const Vec E = Frame(W[i]), G = Frame(W[i + 1]), D = G - E;
					if (bSide ? std::fabs(D.Y) >= 4.0 && std::fabs(D.Y) > 2.0 * std::fabs(D.X) : std::fabs(D.X) >= 4.0 && std::fabs(D.X) > 2.0 * std::fabs(D.Y) && Least(E.Y, G.Y) > L.Back + 1.0) Limit(E, G, 0.0);
				}
			};
			EachLine(LimitSide);
			EachMapped(true, LimitSide);
			L.Left = L.A0 - SideL; L.Right = L.A1 + SideR;
			// 3. The back line.
			for (size_t o = 0; o < T.Buildings.size(); ++o)
			{
				if (!Blocks(o)) continue;
				const BuildingIn& O = T.Buildings[o];
				for (size_t i = 0; i < O.Ring.size(); ++i)
				{
					Vec E = Detail::Flip(Frame(O.Ring[i])), G = Detail::Flip(Frame(O.Ring[(i + 1) % O.Ring.size()]));
					if (!Detail::ClipY(E, G, L.Left + 0.01, L.Right - 0.01)) continue;
					const double Near = Most(E.X, G.X) > L.Back + 0.5 ? Most(Least(E.X, G.X), L.Back) : 1e18;
					End = Least(End, Near - L.Back);
				}
			}
			EachLine(LimitEnd);
			EachMapped(false, LimitEnd);
			L.End = L.Back + 0.5 * End;
			L.bBack = L.End - L.Back >= P.Of(Law::BackMin);
			// 4. Every side at its cap.
			L.bWide = SideL >= SideMax - 1e-6 && SideR >= SideMax - 1e-6 && 0.5 * End >= BackMax - 1e-6;
			// What the place says of this lot: a pool in the yard, hardly a home round it (counted as if the tile went on past its edge).
			for (const std::vector<Vec>& W : Pools)
			{
				Vec C; double Area;
				AreaAndMiddle(W, Area, C);
				L.bPool |= L.AlongOf(C) > L.Left - 1.0 && L.AlongOf(C) < L.Right + 1.0 && L.OutOf(C) > L.Front && L.OutOf(C) < L.End + 1.0;
			}
			int Homes = 0;
			for (size_t o = 0; o < T.Buildings.size(); ++o)
			{
				const BuildingIn& O = T.Buildings[o];
				Homes += o != b && O.bHome && O.bOnTile && O.Area >= Big && O.MinHeightM <= 0.5 && Length(O.C - B.C) <= 120.0;
			}
			L.bRural = Homes < P.Of(Law::RuralHomes) && Homes < P.Of(Law::RuralHomes) * ShareOnTile(B.C, 120.0, T.Side);
			// 5. A line that leaves the tile: its end is not known here (1.2 m: FOsdsRoadNetwork::CanStandAt).
			for (const double A : { L.Left, L.Right }) for (const double O : { L.Front, L.End })
			{
				const Vec Q = L.At(A, O);
				L.bLost |= Q.X < 1.2 || Q.Y < 1.2 || Q.X > T.Side - 1.2 || Q.Y > T.Side - 1.2;
			}
			Out.push_back(L);
		}
		// 9. Seed order, ties by place.
		std::sort(Out.begin(), Out.end(), [](const Lot& A, const Lot& B)
		{
			if (A.Order != B.Order) return A.Order < B.Order;
			if (A.Gx != B.Gx) return A.Gx < B.Gx;
			if (A.Gy != B.Gy) return A.Gy < B.Gy;
			return A.A1 - A.A0 < B.A1 - B.A0;
		});
	}

	// ------------------------------------------------------------------ fences, things, scenes

	/** What only the finished tile knows. Slow questions: Solve asks each once, after its own cheap tests, and counts them. */
	class Ask
	{
	public:
		Ask() = default;
		Ask(const Ask&) = delete;
		Ask& operator=(const Ask&) = delete;
		virtual ~Ask() = default;
		virtual bool MayStand(Vec P, double MarginM) const = 0;
		virtual double GroundZ(Vec P) const = 0;
		/** Cheap: neither water nor a mapped path as drawn (the cover map) at P. */
		virtual bool Dry(Vec) const { return true; }
		/** The class of the ground at P: a thing stands only on ground its own class allows. */
		virtual const char* GroundAt(Vec) const { return "ground.lawn"; }
		/** Whether a thing ("model:<kind>", "code:<name>") can be drawn at all. */
		virtual bool CanDraw(const std::string&) const { return true; }
	};

	enum class No : int { Edge, Building, Road, Drive, Water, Taken, Standing, Slope, Ground, Thing, Fence, Door, Ragged, Asks, Tris, Mapped, Class, Double, Count };
	inline const char* NoName(int I)
	{
		static const char* const Names[] = { "tile edge", "building", "road", "drive", "water", "car park", "standing thing", "slope", "ground plan", "another thing", "fence", "door", "too many holes", "question limit", "triangle limit", "mapped line", "wrong ground or part of the lot for its class", "one stands there already" };
		return Names[I];
	}

	enum class FenceStyle : int { Board, Vinyl, Block, Chain, Picket, Rail, Wire };
	struct FenceKind { const char* Word; const char* Class; FenceStyle Style; };
	/** The kinds of home.fence_kind, the class of each and how it is built. */
	inline constexpr FenceKind FenceKinds[] = { { "board", "line.fence.board", FenceStyle::Board }, { "vinyl", "line.fence.vinyl", FenceStyle::Vinyl }, { "block_wall", "line.wall.block", FenceStyle::Block },
		{ "chain_link", "line.fence.chain_link", FenceStyle::Chain }, { "picket", "line.fence.picket", FenceStyle::Picket }, { "rail", "line.fence.rail", FenceStyle::Rail }, { "wire", "line.fence.wire", FenceStyle::Wire } };
	inline FenceStyle StyleOf(const std::string& Class) { for (const FenceKind& K : FenceKinds) if (Class == K.Class) return K.Style; return FenceStyle::Board; }

	inline constexpr double PicketPitchM = 0.3;
	/** Metres between posts: chain-link hangs on posts 10 ft apart, the rest on the book's panel. */
	inline double BayOf(FenceStyle S, double PanelM) { return S == FenceStyle::Chain ? 3.05 : PanelM; }
	/** Bays between posts of a straight piece; the last takes up to a tenth more. */
	inline int BaysOf(double LenM, double PanelM) { return std::max(1, static_cast<int>(std::ceil(LenM / PanelM - 0.11))); }
	/** The triangles OsdsLots draws for a straight piece (its test holds the two together). */
	inline int FenceTriangles(FenceStyle S, double LenM, double PanelM, bool bGate, bool bFirst, bool bLast)
	{
		const int Posts = BaysOf(LenM, BayOf(S, PanelM)) + (bLast || bGate ? 1 : 0);
		switch (S)
		{
		case FenceStyle::Block: return bGate ? 4 : 6 + 2 * bFirst + 2 * bLast;                 // two faces, a top, its ends
		case FenceStyle::Vinyl: return 6 + 4 * Posts;                                          // a post is a face proud of each side
		case FenceStyle::Chain: return 10 + 4 * Posts;                                         // the mesh, what a car meets, a top rail
		case FenceStyle::Picket: return 8 + 4 * static_cast<int>(std::floor(LenM / PicketPitchM + 0.5)) + 2 * Posts;
		case FenceStyle::Rail: return 18 + 8 * Posts;
		case FenceStyle::Wire: return 10 + 8 * Posts;
		default: return 6 + 2 * Posts;                                                         // boards: two faces, a cap, posts on the yard's side
		}
	}

	/** A straight piece of fence, many bays long where the ground runs straight. */
	struct PanelOut
	{
		Vec A, B;
		double Za = 0.0, Zb = 0.0, HeightM = 0.0;
		double RunM = 0.0;   // from the start of its run, for the boards' pattern
		int ClassAt = -1, Row = -1;
		bool bGate = false, bLast = false; // bLast: the run ends here, a post at B too
		uint32_t Seed = 0;
	};
	struct ThingOut
	{
		std::string Draw, Why; // Why: class, relation, source and seed, one line
		Vec P, Front;
		double Z = 0.0, RadiusM = 0.0;
		int ClassAt = -1, Row = -1;
		Relation Rel = Relation::BackMiddle;
		bool bScene = false;
		uint32_t Seed = 0;
	};
	struct HomeOut { int Row = -1; bool bFenced = false; int Things = 0; std::string Kind; };
	struct Result
	{
		std::vector<PanelOut> Panels; // straight pieces
		std::vector<ThingOut> Things;
		std::vector<HomeOut> Homes; // one a lot, in lot order
		int Fenced = 0, Lost = 0, Scenes = 0, Asked = 0;
		int WantFence = 0, Tris = 0, Bays = 0, Dropped = 0; // Dropped: homes left out for the triangle limit, whole blocks at a time
		int Refused[static_cast<int>(No::Count)] = {};
	};
	enum SolveBits : unsigned { DoFences = 1, DoThings = 2 };

	namespace Detail
	{
		struct Span { double T0, T1; };
		/** Takes [A, B] out of Of. */
		inline void Subtract(std::vector<Span>& Of, double A, double B)
		{
			if (B <= A) return;
			std::vector<Span> Kept;
			for (const Span S : Of)
			{
				if (B <= S.T0 || A >= S.T1) { Kept.push_back(S); continue; }
				if (A > S.T0) Kept.push_back({ S.T0, A });
				if (B < S.T1) Kept.push_back({ B, S.T1 });
			}
			Of.swap(Kept);
		}
		/** Takes the metres of P + D t (0..Len) that lie in a ring out of Of. */
		inline void SubtractRing(std::vector<Span>& Of, Vec P, Vec D, double Len, const std::vector<Vec>& Ring, double PadM)
		{
			std::vector<double> Ts{ 0.0, Len };
			for (size_t i = 0; i < Ring.size(); ++i) { double T; if (Crossing(P, P + D * Len, Ring[i], Ring[(i + 1) % Ring.size()], T)) Ts.push_back(T * Len); }
			std::sort(Ts.begin(), Ts.end());
			for (size_t i = 0; i + 1 < Ts.size(); ++i)
			{
				if (Ts[i + 1] - Ts[i] < 1e-6 || !InRing(Ring, P + D * (0.5 * (Ts[i] + Ts[i + 1])))) continue;
				Subtract(Of, Ts[i] - PadM, Ts[i + 1] + PadM);
			}
		}

		struct Solver
		{
			const Pack& P;
			const TileIn& T;
			const std::vector<Lot>& Lots;
			const Ask& Q;
			Result& R;
			struct Yard { std::vector<Vec> Ring; };
			std::vector<Yard> Yards;                // of the homes with a fence so far
			// Around the home at hand (Gather).
			std::vector<int> NearB, NearR, NearP, NearY;
			std::vector<std::pair<Vec, Vec>> NearL; // mapped lines
			std::vector<const std::vector<Vec>*> Pools; // of the whole tile: a run stops at one

			void No_(No Why) { ++R.Refused[static_cast<int>(Why)]; }

			void Gather(const Lot& L)
			{
				const Vec M = L.At(0.5 * (L.Left + L.Right), 0.5 * (L.Front + L.End));
				const double Rad = 0.5 * Length({ L.Right - L.Left, L.End - L.Front }) + 6.0;
				NearB.clear(); NearR.clear(); NearP.clear(); NearY.clear();
				for (size_t b = 0; b < T.Buildings.size(); ++b)
				{
					const BuildingIn& B = T.Buildings[b];
					if (B.Ring.size() >= 3 && B.MinHeightM <= 2.0 && B.Lo.X < M.X + Rad && B.Hi.X > M.X - Rad && B.Lo.Y < M.Y + Rad && B.Hi.Y > M.Y - Rad) NearB.push_back(static_cast<int>(b));
				}
				for (size_t r = 0; r < T.Roads.size(); ++r) if (PointToSegment(M, T.Roads[r].A, T.Roads[r].B) < Rad + Most(T.Roads[r].HalfLeft, T.Roads[r].HalfRight) + 8.0) NearR.push_back(static_cast<int>(r));
				for (size_t p = 0; p < R.Panels.size(); ++p) if (PointToSegment(M, R.Panels[p].A, R.Panels[p].B) < Rad + 4.0) NearP.push_back(static_cast<int>(p));
				NearL.clear();
				for (const std::vector<Vec>& Ln : T.Lines) for (size_t i = 0; i + 1 < Ln.size(); ++i) if (PointToSegment(M, Ln[i], Ln[i + 1]) < Rad + 4.0) NearL.emplace_back(Ln[i], Ln[i + 1]);
				for (size_t y = 0; y < Yards.size(); ++y) { bool bNear = false; for (const Vec C : Yards[y].Ring) bNear |= Length(C - M) < 2.0 * Rad + 30.0; if (bNear) NearY.push_back(static_cast<int>(y)); }
			}

			/** Metres from A-B to the nearest road's outer edge (the back of its walk). */
			double ToRoad(Vec A, Vec B) const
			{
				double Best = 1e18;
				for (const int r : NearR)
				{
					const RoadIn& Rd = T.Roads[static_cast<size_t>(r)];
					const Vec D = Rd.B - Rd.A, M = (A + B) * 0.5;
					const double Half = Cross(D, M - Rd.A) >= 0.0 ? Rd.HalfRight : Rd.HalfLeft; // the driver's right is (-T.y, T.x)
					Best = Least(Best, SegmentToSegment(A, B, Rd.A, Rd.B) - Half);
				}
				return Best;
			}
			double ToDrive(Vec A, Vec B) const
			{
				double Best = 1e18;
				for (const BoxIn& D : T.Drives)
				{
					if (Length(D.C - A) > 0.5 * (D.Len + D.Wid) + 12.0) continue;
					const Vec U = D.Along * (0.5 * D.Len), V = Vec{ -D.Along.Y, D.Along.X } * (0.5 * D.Wid);
					const std::vector<Vec> Box{ D.C - U - V, D.C + U - V, D.C + U + V, D.C - U + V };
					if (InRing(Box, A) || InRing(Box, B)) return 0.0;
					for (size_t i = 0; i < 4; ++i) Best = Least(Best, SegmentToSegment(A, B, Box[i], Box[(i + 1) % 4]));
				}
				return Best;
			}
			/** A piece may end on a mapped line, never go through it. */
			bool CrossesMapped(Vec A, Vec B) const { double S; for (const auto& L : NearL) if (Crossing(A, B, L.first, L.second, S) && Inner(S, Length(B - A))) return true; return false; }
			bool CrossesPool(Vec A, Vec B) const { double S; for (const auto* W : Pools) for (size_t i = 0; i < W->size(); ++i) if (Crossing(A, B, (*W)[i], (*W)[(i + 1) % W->size()], S)) return true; return false; }
			static bool Inner(double S, double Len) { return S * Len > 0.02 && (1.0 - S) * Len > 0.02; }
			bool OnTile(Vec A, double M) const { return A.X >= M && A.Y >= M && A.X <= T.Side - M && A.Y <= T.Side - M; }
			bool InAny(const std::vector<std::vector<Vec>>& Rings, Vec A) const { for (const std::vector<Vec>& G : Rings) if (G.size() >= 3 && InRing(G, A)) return true; return false; }
			bool Spent() const { return R.Asked >= static_cast<int>(P.Of(Law::AsksPerTile)); }
			/** The fences leave a question for every thing the tile may still stand. */
			bool SpentOnFences() const { return R.Asked >= static_cast<int>(P.Of(Law::AsksPerTile) - Least(P.Of(Law::ThingsPerTile), 0.5 * P.Of(Law::AsksPerTile))); }
			/**
			 * Whether a piece of fence needs the slow question. The road lines here know every carriageway and walk; what they do
			 * not know is paving between two roads (a junction's rounded corner) and a shoulder a little wider than drawn.
			 */
			bool ByJunction(Vec A, Vec B, double Road) const
			{
				if (Road < 1.0) return true;
				if (Road > 8.0) return false;
				std::vector<Vec> Ways; // every pair is compared: against the first alone, the answer would hang on the rows' order
				for (const int r : NearR)
				{
					const RoadIn& Rd = T.Roads[static_cast<size_t>(r)];
					const Vec D = Rd.B - Rd.A;
					const double Len = Length(D);
					if (Len < 1e-6 || SegmentToSegment(A, B, Rd.A, Rd.B) - Most(Rd.HalfLeft, Rd.HalfRight) > 8.0) continue;
					for (const Vec W : Ways) if (std::fabs(Cross(W, D)) > 0.4 * Len) return true;
					Ways.push_back(D * (1.0 / Len));
				}
				return false;
			}
			/** Null when it may stand; the caller has made the cheap tests. */
			bool Ground(Vec A, double Margin) { ++R.Asked; return Q.MayStand(A, Margin); }

			struct Leg { Vec A, B; int Gate = 0; }; // Gate: this leg is a side return that may hold the gate

			/** Outermost wall of the house at depth Depth, toward Way (-1 left, +1 right). False: no wall there. */
			bool WallSide(const Lot& L, double Depth, int Way, double& OutA) const
			{
				const std::vector<Vec>& Ring = T.Buildings[static_cast<size_t>(L.Row)].Ring;
				bool bAny = false;
				for (size_t i = 0; i < Ring.size(); ++i)
				{
					const Vec E{ L.AlongOf(Ring[i]), L.OutOf(Ring[i]) }, G{ L.AlongOf(Ring[(i + 1) % Ring.size()]), L.OutOf(Ring[(i + 1) % Ring.size()]) };
					if ((E.Y > Depth) == (G.Y > Depth)) continue;
					const double A = E.X + (G.X - E.X) * (Depth - E.Y) / (G.Y - E.Y);
					if (!bAny || Way * A > Way * OutA) OutA = A;
					bAny = true;
				}
				return bAny;
			}
			/** The house's backmost wall at A. */
			bool WallBack(const Lot& L, double A, double& OutL) const
			{
				const std::vector<Vec>& Ring = T.Buildings[static_cast<size_t>(L.Row)].Ring;
				bool bAny = false;
				for (size_t i = 0; i < Ring.size(); ++i)
				{
					const Vec E{ L.AlongOf(Ring[i]), L.OutOf(Ring[i]) }, G{ L.AlongOf(Ring[(i + 1) % Ring.size()]), L.OutOf(Ring[(i + 1) % Ring.size()]) };
					if ((E.X > A) == (G.X > A)) continue;
					const double O = E.Y + (G.Y - E.Y) * (A - E.X) / (G.X - E.X);
					if (!bAny || O > OutL) OutL = O;
					bAny = true;
				}
				return bAny;
			}

			/** Moves a run's loose end along D to a fence that stands within reach, so the corner closes. */
			Vec Close(Vec E, Vec D) const
			{
				const double Reach = P.Of(Law::SharedLine) + 0.6;
				double Best = Reach;
				Vec At = E;
				for (const int p : NearP)
				{
					const PanelOut& Pa = R.Panels[static_cast<size_t>(p)];
					double S;
					if (Crossing(E - D * Reach, E + D * Reach, Pa.A, Pa.B, S))
					{
						const double M = std::fabs(S * 2.0 * Reach - Reach);
						if (M < Best) { Best = M; At = E + D * (S * 2.0 * Reach - Reach); }
					}
					else for (const Vec V : { Pa.A, Pa.B })
					{
						// Its last post: end to end, or a corner a hand's width past the line.
						const double M = Length(V - E);
						if (M < Best && std::fabs(Cross(D, V - E)) < P.Of(Law::SharedLine)) { Best = M; At = V; }
					}
				}
				return At;
			}

			/** The fence a home would have: its kind's word, or empty for none. The street's habit first, or the home's own taste. */
			std::string KindOf(const Lot& L, const Facts& Here) const
			{
				if (L.bLost || !L.bBack || !T.Buildings[static_cast<size_t>(L.Row)].bCanHaveFence) return std::string();
				if (DrawAt(L.Gx, L.Gy, "home.back_fence") >= ShareOf(P, "home.back_fence", "yes", Here)) return std::string();
				const Vec W = WorldOf(static_cast<double>(T.TileX), static_cast<double>(T.TileY), T.Side, T.Buildings[static_cast<size_t>(L.Row)].C);
				const double Cell = P.Of(Law::BlockCell);
				const bool bHabit = DrawAt(L.Gx, L.Gy, "home.block_habit") < P.Of(Law::BlockHabit);
				const double U = bHabit ? DrawAt(static_cast<int64_t>(std::floor(W.X / Cell)), static_cast<int64_t>(std::floor(W.Y / Cell)), "home.fence_kind") : DrawAt(L.Gx, L.Gy, "home.fence_kind");
				return DrawOption(P, "home.fence_kind", Here, U);
			}
			int ClassOfKind(const std::string& Kind) const { for (const FenceKind& K : FenceKinds) if (Kind == K.Word) return P.FindClass(K.Class); return -1; }

			/** Joins bays in one line on even ground, so a wall of ten bays is drawn once. */
			std::vector<PanelOut> Joined(const std::vector<PanelOut>& Of) const
			{
				std::vector<PanelOut> Out;
				std::vector<Vec> Knots; // of the piece at hand: metres along, ground
				for (const PanelOut& N : Of)
				{
					if (!Out.empty() && !Out.back().bGate && !N.bGate && Length(N.A - Out.back().B) < 1e-6)
					{
						PanelOut& Last = Out.back();
						const Vec D = Last.B - Last.A, E = N.B - N.A;
						const double Whole = Length(N.B - Last.A);
						bool bOne = Whole <= P.Of(Law::RunMax) && Dot(D, E) > 0.0 && std::fabs(Cross(D, E)) < 1e-6 * Length(D) * Length(E);
						Knots.push_back({ Length(N.A - Last.A), N.Za });
						for (const Vec K : Knots) bOne &= std::fabs(Mix(Last.Za, N.Zb, K.X / Whole) - K.Y) <= P.Of(Law::RunSag);
						if (bOne) { Last.B = N.B; Last.Zb = N.Zb; continue; }
					}
					Knots.clear();
					Out.push_back(N);
				}
				for (size_t i = 0; i < Out.size(); ++i) Out[i].bLast = i + 1 == Out.size() || Length(Out[i + 1].A - Out[i].B) > 0.02;
				return Out;
			}

			void Fence(const Lot& L, HomeOut& Home, const Facts& Here)
			{
				Home.Kind = KindOf(L, Here);
				if (Home.Kind.empty()) return;
				++R.WantFence;
				const int Cls = ClassOfKind(Home.Kind);
				if (Cls < 0) return;
				const ClassRow& Kind = P.Classes[static_cast<size_t>(Cls)];
				const FenceStyle Style = StyleOf(Kind.Id);
				const double Tall = DrawAt(L.Gx, L.Gy, "home.fence_height");
				// Chain-link comes 4 ft tall, some of it 6 (seven in ten: estimate); never in between.
				const double High = Style == FenceStyle::Chain ? (Tall < 0.7 ? 1.22 : 1.83) : Kind.HMax > 0.0 ? Mix(Kind.HMin, Kind.HMax, Tall) : 1.8;
				Gather(L);

				// The legs, from the left wall round the back to the right wall.
				const double Behind = P.Of(Law::LineReturnBehind);
				double RetL = L.Back, RetR = L.Back, WallL = L.A0, WallR = L.A1;
				const bool bAtFront = DrawAt(L.Gx, L.Gy, "home.fence_front") < ShareOf(P, "home.fence_front", "yes", Here);
				auto Return = [&](int Way, double& Ret, double& Wall)
				{
					// Behind the front wall, further back where something stands in the way (a trash can, a door); or, by the region's habit and
					// at every gap too narrow to walk beside a fence, at the house's rear corner.
					const bool bFrom = bAtFront && !(Way < 0 ? L.bNarrowLeft : L.bNarrowRight);
					const double First = L.Front + Behind, Last = L.Back - 0.4;
					for (int k = 0; First + 1.5 * k <= Last || k == 0; ++k)
					{
						const double D = bFrom ? First + 1.5 * k : Last - 1.5 * k;
						if (D < L.Front + 0.3 || D > L.Back - 0.3) break;
						double A = 0.0;
						if (!WallSide(L, D, Way, A)) continue;
						const Vec E = L.At(A, D), G = L.At(Way < 0 ? L.Left : L.Right, D);
						bool bFree = true;
						for (const CircleIn& S : T.Standing) bFree &= PointToSegment(S.P, E, G) > S.R;
						for (const Vec Door : T.Doors) bFree &= PointToSegment(Door, E, G) > P.Of(Law::DoorClear);
						if (bFree) { Ret = D; Wall = A; return true; }
					}
					return false;
				};
				auto RowStart = [&](int Way)
				{
					double O = L.Front;
					for (const Vec C : T.Buildings[static_cast<size_t>(L.Row)].Ring) if (Way < 0 ? L.AlongOf(C) < L.A0 + 1.0 : L.AlongOf(C) > L.A1 - 1.0) O = Most(O, L.OutOf(C));
					return O;
				};
				const bool bRetL = !L.bRowLeft && Return(-1, RetL, WallL), bRetR = !L.bRowRight && Return(1, RetR, WallR);
				if (L.bRowLeft) RetL = RowStart(-1);
				if (L.bRowRight) RetR = RowStart(1);
				std::vector<Leg> Legs;
				if (bRetL) Legs.push_back({ L.At(WallL, RetL), L.At(L.Left, RetL), 1 });
				Legs.push_back({ L.At(L.Left, RetL), L.At(L.Left, L.End) });
				Legs.push_back({ L.At(L.Left, L.End), L.At(L.Right, L.End) });
				Legs.push_back({ L.At(L.Right, L.End), L.At(L.Right, RetR) });
				if (bRetR) Legs.push_back({ L.At(L.Right, RetR), L.At(WallR, RetR), 1 });
				// The gate: on the drive's side, else in the wider return.
				const double WideL = bRetL ? WallL - L.Left : 0.0, WideR = bRetR ? L.Right - WallR : 0.0;
				int GateWay = L.DriveSide != 0 ? L.DriveSide : (WideL > WideR ? -1 : 1);
				if (GateWay < 0 ? !bRetL : !bRetR) GateWay = -GateWay;
				for (size_t k = 0; k < Legs.size(); ++k) if (Legs[k].Gate) Legs[k].Gate = (k == 0 ? -1 : 1) == GateWay ? 1 : 0;

				std::vector<PanelOut> Mine;
				double Planned = 0.0, Stood = 0.0, Shared = 0.0;
				int Before[static_cast<int>(No::Count)];
				std::copy(std::begin(R.Refused), std::end(R.Refused), std::begin(Before));
				const double PanelM = P.Of(Law::Panel), CosShared = std::cos(P.Of(Law::SharedLineDeg) * 3.14159265358979323846 / 180.0);
				bool bAsksOut = false;
				for (size_t k = 0; k < Legs.size() && !bAsksOut; ++k)
				{
					const Leg& G = Legs[k];
					const double Len = Length(G.B - G.A);
					if (Len < 0.3) continue;
					const Vec D = (G.B - G.A) * (1.0 / Len);
					std::vector<Span> Keep{ { 0.0, Len } };
					for (const int b : NearB) SubtractRing(Keep, G.A, D, Len, T.Buildings[static_cast<size_t>(b)].Ring, b == L.Row ? 0.0 : 0.05);
					for (const std::vector<Vec>* W : Pools) SubtractRing(Keep, G.A, D, Len, *W, 0.5);
					double Whole = 0.0;
					for (const Span S : Keep) Whole += S.T1 - S.T0;
					// 8. A line two homes share is drawn once; nothing runs on into a neighbour's yard.
					for (const int y : NearY) SubtractRing(Keep, G.A, D, Len, Yards[static_cast<size_t>(y)].Ring, 0.0);
					auto Beside = [&](Vec A, Vec B, double Dist, double Cos)
					{
						const double M = Length(B - A);
						if (M < 1e-6 || std::fabs(Dot(B - A, D)) < Cos * M) return;
						Vec E{ Dot(A - G.A, D), Cross(D, A - G.A) }, F{ Dot(B - G.A, D), Cross(D, B - G.A) };
						if (ClipY(E, F, -Dist, Dist)) Subtract(Keep, Least(E.X, F.X), Most(E.X, F.X));
					};
					for (const int p : NearP) Beside(R.Panels[static_cast<size_t>(p)].A, R.Panels[static_cast<size_t>(p)].B, P.Of(Law::SharedLine), CosShared);
					// A mapped fence, wall or hedge stands already.
					for (const auto& Ln : NearL)
					{
						if (SegmentToSegment(G.A, G.B, Ln.first, Ln.second) < P.Of(Law::MappedLine)) Beside(Ln.first, Ln.second, P.Of(Law::MappedLine), 0.866);
						double S; // and ours never runs through it
						if (Crossing(G.A, G.B, Ln.first, Ln.second, S) && Inner(S, Len)) Subtract(Keep, S * Len - P.Of(Law::MappedGap), S * Len + P.Of(Law::MappedGap));
					}
					double Left = 0.0;
					for (const Span S : Keep) Left += S.T1 - S.T0;
					Shared += Whole - Left;
					for (const Span S : Keep)
					{
						Vec A = G.A + D * S.T0, B = G.A + D * S.T1;
						// An end that was cut at a fence, or a corner whose other leg a neighbour's fence replaces.
						if (S.T0 > 1e-6 || (k > 0 && !Mine.empty() && Length(Mine.back().B - A) > 0.01) || (k > 0 && Mine.empty())) A = Close(A, D);
						B = S.T1 < Len - 1e-6 || k + 1 < Legs.size() ? CloseUnlessCorner(Legs, k, S.T1 >= Len - 1e-6, B, D) : B;
						// Closing a corner turns the run a little: never through a wall. Then the end stays loose.
						auto Free = [&](Vec E, Vec F) { return OutsideWalls(E, F, L.Row) && !CrossesMapped(E, F) && !CrossesPool(E, F); };
						if (!Free(A, B))
						{
							const Vec A0 = G.A + D * S.T0, B0 = G.A + D * S.T1;
							if (Free(A0, B)) A = A0;
							else if (Free(A, B0)) B = B0;
							else { A = A0; B = B0; }
						}
						const double Run = Dot(B - A, D);
						if (Run < 0.3) continue;
						const Vec Dr = (B - A) * (1.0 / Length(B - A));
						Planned += Run;
						// 7. The pieces: the gate beside the house, then whole panels, the last cut to fit.
						std::vector<Span> Pieces;
						double GateA = -1.0, GateB = -1.0;
						if (G.Gate && Run >= 0.7)
						{
							const double Gw = Least(P.Of(Law::GateW), Run);
							GateA = k == 0 ? 0.0 : Run - Gw; GateB = GateA + Gw;
						}
						auto Fill = [&](double From, double To)
						{
							for (double At = From; At < To - 0.02;)
							{
								double Next = At + PanelM;
								if (To - Next < 0.25) Next = To;
								Pieces.push_back({ At, Next });
								At = Next;
							}
						};
						if (GateA >= 0.0) { Fill(0.0, GateA); Pieces.push_back({ GateA, GateB }); Fill(GateB, Run); }
						else Fill(0.0, Run);
						for (const Span Pc : Pieces)
						{
							PanelOut N;
							N.A = A + Dr * Pc.T0; N.B = A + Dr * Pc.T1;
							N.bGate = Pc.T0 == GateA && GateA >= 0.0;
							N.RunM = Pc.T0; N.HeightM = High; N.ClassAt = Cls; N.Row = L.Row;
							const Vec Mid = (N.A + N.B) * 0.5;
							No Why = No::Count;
							const double Road = ToRoad(N.A, N.B);
							if (!OnTile(N.A, 1.2) || !OnTile(N.B, 1.2)) Why = No::Edge;
							else if (Road < 0.3) Why = No::Road;
							else if (ToDrive(N.A, N.B) < P.Of(Law::DriveMargin)) Why = No::Drive;
							else if (InAny(T.Water, N.A) || InAny(T.Water, Mid) || InAny(T.Water, N.B) || !Q.Dry(N.A) || !Q.Dry(Mid) || !Q.Dry(N.B)) Why = No::Water;
							else if (InAny(T.Taken, N.A) || InAny(T.Taken, Mid) || InAny(T.Taken, N.B)) Why = No::Taken;
							for (size_t s = 0; Why == No::Count && s < T.Standing.size(); ++s) if (PointToSegment(T.Standing[s].P, N.A, N.B) < T.Standing[s].R) Why = No::Standing;
							if (Why == No::Count)
							{
								N.Za = Q.GroundZ(N.A); N.Zb = Q.GroundZ(N.B);
								if (std::fabs(N.Zb - N.Za) > P.Of(Law::PanelStepMax)) { No_(No::Slope); break; } // the run ends at a step
								if (ByJunction(N.A, N.B, Road))
								{
									if (SpentOnFences()) { bAsksOut = true; break; }
									if (!Ground(Mid, 0.3)) Why = No::Ground;
								}
							}
							if (Why != No::Count) { No_(Why); continue; }
							N.Seed = static_cast<uint32_t>(SeedOf(std::llround(N.A.X * 100.0), std::llround(N.A.Y * 100.0), "panel") >> 32);
							Stood += Pc.T1 - Pc.T0;
							Mine.push_back(N);
						}
						if (bAsksOut) break;
					}
				}
				if (bAsksOut)
				{
					// Whole or not at all.
					std::copy(std::begin(Before), std::end(Before), std::begin(R.Refused));
					No_(No::Asks);
					return;
				}
				// Mostly holes is no fence; a yard its neighbours close is one.
				if (Mine.empty() ? Shared < 5.0 : Stood < 0.6 * Planned) { No_(No::Ragged); return; }
				R.Bays += static_cast<int>(Mine.size());
				Mine = Joined(Mine);
				for (size_t i = 0; i < Mine.size(); ++i) R.Tris += FenceTriangles(Style, Length(Mine[i].B - Mine[i].A), PanelM, Mine[i].bGate, i == 0 || Mine[i - 1].bLast, Mine[i].bLast);
				R.Panels.insert(R.Panels.end(), Mine.begin(), Mine.end());
				Yards.push_back({ { L.At(L.Left, RetL), L.At(L.Right, RetR), L.At(L.Right, L.End), L.At(L.Left, L.End) } });
				Home.bFenced = true;
				++R.Fenced;
			}

			/** Whether A-B keeps out of every building near this home; its ends may touch a wall. */
			bool OutsideWalls(Vec A, Vec B, int Own) const
			{
				const double Len = Length(B - A);
				if (Len < 1e-6) return true;
				std::vector<Span> Keep{ { 0.0, Len } };
				for (const int b : NearB) SubtractRing(Keep, A, (B - A) * (1.0 / Len), Len, T.Buildings[static_cast<size_t>(b)].Ring, b == Own ? 0.0 : 0.05);
				double Left = 0.0;
				for (const Span S : Keep) Left += S.T1 - S.T0;
				return Left > Len - 0.02;
			}

			/** A run's end at a corner meets the next leg, unless a neighbour's fence stands in for that leg. */
			Vec CloseUnlessCorner(const std::vector<Leg>& Legs, size_t k, bool bCorner, Vec B, Vec D) const
			{
				if (!bCorner) return Close(B, D);
				const Leg& Next = Legs[k + 1];
				const double Len = Length(Next.B - Next.A);
				if (Len < 0.3) return B;
				const Vec E = (Next.B - Next.A) * (1.0 / Len), Probe = Next.A + E * Least(0.5, 0.5 * Len);
				for (const int p : NearP)
				{
					const PanelOut& Pa = R.Panels[static_cast<size_t>(p)];
					if (PointToSegment(Probe, Pa.A, Pa.B) <= P.Of(Law::SharedLine) && std::fabs(Dot((Pa.B - Pa.A) * (1.0 / Length(Pa.B - Pa.A)), E)) >= 0.9) return Close(B, D);
				}
				for (const int y : NearY) if (InRing(Yards[static_cast<size_t>(y)].Ring, Probe)) return Close(B, D);
				return B;
			}

			// ---------------------------------------------------------- things

			struct Stand { std::string Id; size_t At; };

			/** The part of the lot a spot lies in, in the words of the classes' zones. */
			const char* ZoneOf(const Lot& L, double A, double O) const
			{
				double Wall = 0.0;
				if (O < L.Front) return "front";
				return O >= L.Back || (WallBack(L, A, Wall) && O >= Wall) ? "back" : "side";
			}
			/** The first law of a thing: its class stands on this ground, in this part of the lot. */
			bool SuitsClass(const Lot& L, int ClassAt, double A, double O) const
			{
				if (ClassAt < 0) return true;
				const ClassRow& C = P.Classes[static_cast<size_t>(ClassAt)];
				return (C.Zones == "-" || HasWord(C.Zones, ZoneOf(L, A, O))) && (C.StandsOn == "-" || HasWord(C.StandsOn, Q.GroundAt(L.At(A, O))));
			}
			/** Whether the map has a garage or shed behind or beside this home already. */
			bool HasOutbuilding(const Lot& L) const
			{
				for (const int b : NearB)
				{
					const BuildingIn& B = T.Buildings[static_cast<size_t>(b)];
					if (b == L.Row || B.Area < 6.0 || B.Area > P.Of(Law::SmallBuildingM2)) continue;
					auto Mine = [&L](Vec V) { const double A = L.AlongOf(V), O = L.OutOf(V); return A > L.Left && A < L.Right && O > L.Front && O < L.End; };
					bool bIn = Mine(B.C);
					for (const Vec V : B.Ring) bIn |= Mine(V);
					if (bIn) return true;
				}
				return false;
			}

			/** Tries up to four spots; appends the thing and returns true when one is lawful. */
			bool Place(const Lot& L, const std::string& Id, const std::string& Draw, int ClassAt, Relation Rel, double Rad, const ThingOut* By, bool bScene, double Share)
			{
				if (!Q.CanDraw(Draw)) return false;
				const double Wide = L.Right - L.Left;
				for (int Try = 0; Try < 4; ++Try)
				{
					const std::string Word = Id + "#" + std::to_string(Try);
					const uint64_t S = SeedOf(L.Gx, L.Gy, Word);
					const double U = UnitOf(S), V = UnitOf(SeedOf(L.Gx, L.Gy, Word + "v"));
					double A = 0.0, O = 0.0;
					Vec Face = L.Out;
					bool bSpot = true;
					switch (Rel)
					{
					case Relation::AgainstBackWall:
						A = Mix(L.A0 + Rad + 0.2, L.A1 - Rad - 0.2, U);
						bSpot = L.A1 - L.A0 > 2.0 * Rad + 0.4 && WallBack(L, A, O);
						O += Rad + 0.2;
						break;
					case Relation::AgainstSideWall:
					{
						// The side without the drive first, then the other.
						const int First = L.DriveSide != 0 ? -L.DriveSide : (DrawAt(L.Gx, L.Gy, Id + "side") < 0.5 ? -1 : 1);
						const int Way = Try < 2 ? First : -First;
						const double Room = Way < 0 ? L.A0 - L.Left : L.Right - L.A1;
						const double From = L.Front + P.Of(Law::LineReturnBehind) + Rad + 0.3, To = L.Back - Rad - 0.1;
						O = Mix(From, Most(From, To), U);
						bSpot = !(Way < 0 ? L.bRowLeft : L.bRowRight) && Room > 2.0 * Rad + 0.4 && To > From && WallSide(L, O, Way, A);
						A += Way * (Rad + 0.2);
						Face = L.Along * static_cast<double>(Way);
						break;
					}
					case Relation::BackCorner:
					{
						const int Way = (DrawAt(L.Gx, L.Gy, Id + "side") < 0.5) == (Try < 2) ? -1 : 1;
						bSpot = !L.bLost && L.bBack && Wide > 2.0 * Rad + 1.0;
						A = Way < 0 ? L.Left + Rad + 0.35 + 0.6 * V * (Try % 2) : L.Right - Rad - 0.35 - 0.6 * V * (Try % 2);
						O = L.End - Rad - 0.35 - 0.8 * U * (Try % 2);
						Face = L.Out * -1.0;
						break;
					}
					case Relation::BackMiddle:
						bSpot = !L.bLost && L.bBack;
						A = 0.5 * (L.Left + L.Right) + (U - 0.5) * 0.55 * Wide;
						O = Mix(L.Back, L.End, 0.38 + 0.34 * V);
						{
							const double Turn = 6.283185307179586 * UnitOf(SeedOf(L.Gx, L.Gy, Word + "t"));
							Face = { std::cos(Turn), std::sin(Turn) };
						}
						break;
					default:
						bSpot = By != nullptr;
						if (By)
						{
							const double Turn = 6.283185307179586 * U, M = By->RadiusM + Rad + 0.1 + V * Within(2.0 - By->RadiusM - Rad - 0.1, 0.0, 0.8);
							const Vec Pq = By->P + Vec{ std::cos(Turn), std::sin(Turn) } * M;
							A = L.AlongOf(Pq); O = L.OutOf(Pq);
							Face = (By->P - Pq) * (1.0 / M);
							// It stays in its own yard.
							if (A < L.Left + Rad || A > L.Right - Rad || O > L.End - Rad) bSpot = false;
						}
						break;
					}
					if (!bSpot) { No_(No::Building); continue; }
					const Vec Pt = L.At(A, O);
					No Why = No::Count;
					if (!OnTile(Pt, Rad + 1.2)) Why = No::Edge;
					else if (!SuitsClass(L, ClassAt, A, O)) Why = No::Class;
					for (size_t i = 0; Why == No::Count && i < NearL.size(); ++i) if (PointToSegment(Pt, NearL[i].first, NearL[i].second) < Rad + P.Of(Law::MappedGap)) Why = No::Mapped;
					for (size_t i = 0; Why == No::Count && i < NearB.size(); ++i) if (RingToPoint(T.Buildings[static_cast<size_t>(NearB[i])].Ring, Pt) < Rad) Why = No::Building;
					for (size_t i = 0; Why == No::Count && i < NearP.size(); ++i) if (PointToSegment(Pt, R.Panels[static_cast<size_t>(NearP[i])].A, R.Panels[static_cast<size_t>(NearP[i])].B) < Rad + 0.08) Why = No::Fence;
					for (size_t i = 0; Why == No::Count && i < R.Things.size(); ++i) if (Length(R.Things[i].P - Pt) < R.Things[i].RadiusM + Rad + (Draw == "code:shed" && R.Things[i].Draw == Draw ? P.Of(Law::ShedApart) : 0.0)) Why = No::Thing;
					for (size_t i = 0; Why == No::Count && i < T.Standing.size(); ++i) if (Length(T.Standing[i].P - Pt) < T.Standing[i].R + Rad) Why = No::Standing;
					for (size_t i = 0; Why == No::Count && i < T.Doors.size(); ++i) if (Length(T.Doors[i] - Pt) < P.Of(Law::DoorClear) + Rad) Why = No::Door;
					if (Why == No::Count && ToRoad(Pt, Pt) < Rad + 0.3) Why = No::Road;
					if (Why == No::Count && ToDrive(Pt, Pt) < Rad + P.Of(Law::DriveMargin)) Why = No::Drive;
					if (Why == No::Count && (!Clear(T.Water, Pt, Rad) || !Q.Dry(Pt))) Why = No::Water;
					if (Why == No::Count && !Clear(T.Taken, Pt, Rad)) Why = No::Taken;
					if (Why == No::Count && (Draw == "code:shed" || (ClassAt >= 0 && P.Classes[static_cast<size_t>(ClassAt)].FlatOnly)))
					{
						const double Dx = Q.GroundZ(Pt + L.Along * Rad) - Q.GroundZ(Pt - L.Along * Rad), Dy = Q.GroundZ(Pt + L.Out * Rad) - Q.GroundZ(Pt - L.Out * Rad);
						if (Length({ Dx, Dy }) > P.Of(Law::FlatSlopeMax) * 2.0 * Rad) Why = No::Slope;
					}
					if (Why == No::Count)
					{
						if (Spent()) { No_(No::Asks); return false; }
						if (!Ground(Pt, Most(0.3, Least(Rad, 1.0)))) Why = No::Ground;
					}
					if (Why != No::Count) { No_(Why); continue; }
					ThingOut N;
					N.Draw = Draw; N.P = Pt; N.Front = Face; N.Z = Q.GroundZ(Pt); N.RadiusM = Rad; N.ClassAt = ClassAt; N.Row = L.Row; N.Rel = Rel; N.bScene = bScene;
					N.Seed = static_cast<uint32_t>(S >> 32);
					N.Why = (ClassAt >= 0 ? P.Classes[static_cast<size_t>(ClassAt)].Id : std::string("no class")) + ", " + RelationName(Rel) + ", " + (bScene ? "scene " : "share ")
						+ (bScene ? Id : std::to_string(Share).substr(0, 5)) + ", seed " + std::to_string(N.Seed);
					R.Things.push_back(std::move(N));
					return true;
				}
				return false;
			}
			bool Clear(const std::vector<std::vector<Vec>>& Rings, Vec A, double Rad) const { for (const std::vector<Vec>& G : Rings) if (G.size() >= 3 && RingToPoint(G, A) < Rad) return false; return true; }

			Facts PlaceOf(const Lot& L) const
			{
				Facts F = T.Place;
				if (L.bWide) F.Add("lot:wide", 1.0);
				if (L.bRowLeft || L.bRowRight) F.Add("lot:row", 1.0);
				if (L.bRural) F.Add("lot:rural", 1.0);
				if (L.bPool) F.Add("lot:pool", 1.0);
				return F;
			}
			bool Full(const Lot& L, const HomeOut& H) const
			{
				return H.Things + T.Buildings[static_cast<size_t>(L.Row)].ThingsInFront >= static_cast<int>(P.Of(Law::ThingsPerHome)) || static_cast<int>(R.Things.size()) >= static_cast<int>(P.Of(Law::ThingsPerTile));
			}

			void Run(unsigned Bits)
			{
				R = Result();
				const double Side = P.Of(Law::SceneCell);
				for (const auto* From : { &T.Water, &T.Shores }) for (const std::vector<Vec>& W : *From) { double Area; Vec C; AreaAndMiddle(W, Area, C); if (W.size() >= 3 && Area <= P.Of(Law::PoolMaxM2)) Pools.push_back(&W); }
				for (const Lot& L : Lots) { HomeOut H; H.Row = L.Row; R.Homes.push_back(H); R.Lost += L.bLost; }
				if (Bits & DoFences)
				{
					// 9. Every home that draws a fence has it. Where that is more than the triangle limit, whole blocks go, those farthest from
					// their streets first, until the rest fits: a block with half its fences missing looks broken, a block without does not.
					using Block = std::pair<int64_t, int64_t>;
					std::vector<Block> Of;
					struct Far { Block At; double Sum = 0.0; int Lots = 0; bool bIn = true; };
					std::vector<Far> Blocks;
					for (const Lot& L : Lots)
					{
						const Vec W = WorldOf(static_cast<double>(T.TileX), static_cast<double>(T.TileY), T.Side, T.Buildings[static_cast<size_t>(L.Row)].C);
						const Block At{ static_cast<int64_t>(std::floor(W.X / P.Of(Law::BlockCell))), static_cast<int64_t>(std::floor(W.Y / P.Of(Law::BlockCell))) };
						Of.push_back(At);
						auto It = std::find_if(Blocks.begin(), Blocks.end(), [&At](const Far& B) { return B.At == At; });
						if (It == Blocks.end()) { Far New; New.At = At; Blocks.push_back(New); It = Blocks.end() - 1; }
						It->Sum += L.RoadM; ++It->Lots;
					}
					std::sort(Blocks.begin(), Blocks.end(), [](const Far& A, const Far& B) { const double Fa = A.Sum / A.Lots, Fb = B.Sum / B.Lots; return Fa != Fb ? Fa < Fb : A.At < B.At; });
					const Result Empty = R;
					for (size_t Kept = Blocks.size();;)
					{
						R = Empty;
						Yards.clear();
						for (size_t i = 0; i < Lots.size(); ++i)
						{
							const bool bIn = std::find_if(Blocks.begin(), Blocks.begin() + static_cast<std::ptrdiff_t>(Kept), [&](const Far& B) { return B.At == Of[i]; }) != Blocks.begin() + static_cast<std::ptrdiff_t>(Kept);
							if (bIn) Fence(Lots[i], R.Homes[i], PlaceOf(Lots[i]));
							else if (!KindOf(Lots[i], PlaceOf(Lots[i])).empty()) { ++R.WantFence; ++R.Dropped; No_(No::Tris); }
						}
						if (R.Tris <= P.Of(Law::FenceTrisPerTile) || Kept == 0) break;
						const size_t Fits = static_cast<size_t>(static_cast<double>(Kept) * P.Of(Law::FenceTrisPerTile) / R.Tris);
						Kept = std::min(Kept - 1, std::max(Fits, Kept / 2));
					}
				}
				if (!(Bits & DoThings)) return;
				// 10. Scenes by lottery over the squares, before the ordinary things: they count in the home's four.
				struct Won { size_t LotAt; const SceneRow* Scene; };
				std::vector<Won> Wins;
				double AllWeight = 0.0;
				for (const SceneRow& S : P.Scenes) AllWeight += S.Weight;
				if (AllWeight > 0.0)
				{
					std::vector<std::pair<int64_t, int64_t>> Done;
					for (size_t i = 0; i < Lots.size(); ++i)
					{
						const Vec W = WorldOf(static_cast<double>(T.TileX), static_cast<double>(T.TileY), T.Side, T.Buildings[static_cast<size_t>(Lots[i].Row)].C);
						const std::pair<int64_t, int64_t> Cell{ static_cast<int64_t>(std::floor(W.X / Side)), static_cast<int64_t>(std::floor(W.Y / Side)) };
						if (std::find(Done.begin(), Done.end(), Cell) != Done.end()) continue;
						const uint64_t Mine = SeedOf(Cell.first, Cell.second, "scene");
						bool bWins = true;
						for (int64_t Dx = -1; Dx <= 1; ++Dx) for (int64_t Dy = -1; Dy <= 1; ++Dy) if (Dx || Dy) bWins &= Mine > SeedOf(Cell.first + Dx, Cell.second + Dy, "scene");
						if (!bWins) { Done.push_back(Cell); continue; }
						double U = DrawAt(Cell.first, Cell.second, "scene.pick") * AllWeight;
						const SceneRow* Pick = &P.Scenes.back();
						for (const SceneRow& S : P.Scenes) { if (U < S.Weight) { Pick = &S; break; } U -= S.Weight; }
						// Lots come in seed order: the first that suits has it.
						const Lot& L = Lots[i];
						if (L.bLost || !L.bBack || L.End - L.Back < Pick->MinBackM || (Pick->Needs == "fence" && !R.Homes[i].bFenced)) continue;
						Done.push_back(Cell);
						Wins.push_back({ i, Pick });
					}
				}
				for (size_t i = 0; i < Lots.size(); ++i)
				{
					const Lot& L = Lots[i];
					HomeOut& H = R.Homes[i];
					Gather(L);
					const Facts Here = PlaceOf(L);
					std::vector<std::string> Drawn;
					for (const Won& W : Wins)
					{
						if (W.LotAt != i) continue;
						size_t Lead = 0;
						for (size_t k = 0; k < W.Scene->Parts.size() && !Full(L, H); ++k)
						{
							const ScenePart& S = W.Scene->Parts[k];
							const ThingOut By = k > 0 ? R.Things[Lead] : ThingOut();
							const bool bStands = Place(L, "scene." + W.Scene->Id + std::to_string(k), S.Draw, S.ClassAt, S.Rel, S.RadiusM, k > 0 ? &By : nullptr, true, 1.0);
							if (!bStands && k == 0) break; // no lead, no scene
							if (!bStands) continue;
							if (k == 0) { Lead = R.Things.size() - 1; ++R.Scenes; }
							++H.Things;
							Drawn.push_back(S.Draw);
						}
					}
					std::vector<Stand> Mine;
					for (const MemberRow& M : P.Members)
					{
						if (Full(L, H)) break;
						if (std::find(Drawn.begin(), Drawn.end(), M.Draw) != Drawn.end()) continue;
						if (M.MinBackM > 0.0 && (!L.bBack || L.End - L.Back < M.MinBackM)) continue;
						if (M.Draw == "code:shed" && L.bLost) continue;
						const ThingOut* By = nullptr;
						ThingOut Copy;
						if (M.Needs == "fence") { if (!H.bFenced) continue; }
						else if (M.Needs != "-")
						{
							const auto It = std::find_if(Mine.begin(), Mine.end(), [&M](const Stand& S) { return S.Id == M.Needs; });
							if (It == Mine.end()) continue;
							Copy = R.Things[It->At];
							By = &Copy;
						}
						const double Share = M.Ask == "-" ? 1.0 : ShareOf(P, M.Ask, "yes", Here);
						if (M.Ask != "-" && DrawAt(L.Gx, L.Gy, M.Ask) >= Share) continue;
						if (M.Draw == "code:shed" && HasOutbuilding(L)) { No_(No::Double); continue; }
						for (int c = 0; c < M.Count && !Full(L, H); ++c)
						{
							if (!Place(L, M.Id + (c ? "." + std::to_string(c) : std::string()), M.Draw, M.ClassAt, M.Rel, M.RadiusM, By, false, Share)) break;
							if (c == 0) Mine.push_back({ M.Id, R.Things.size() - 1 });
							++H.Things;
						}
					}
				}
			}
		};
	}

	/** Fences, things and scenes of a tile. The laws win over every share; limits are counts, never clock time. */
	inline void Solve(const Pack& P, const TileIn& T, const std::vector<Lot>& Lots, const Ask& Q, Result& Out, unsigned Bits = DoFences | DoThings)
	{
		Detail::Solver S{ P, T, Lots, Q, Out, {}, {}, {}, {}, {}, {}, {} };
		S.Run(Bits);
	}
}
