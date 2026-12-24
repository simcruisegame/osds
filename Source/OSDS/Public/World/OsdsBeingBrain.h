// Copyright OSDS contributors. All Rights Reserved.

#pragma once

// The brain of the people and animals beside the road: who looks, who steps back, who moves off, and that nobody is ever
// touched. Plain rules with a tiny state each; no AI model. Standard C++20 only and no Unreal, so lab/beings/cpp can drive
// a car at a thousand of them in a second. The same input gives the same result on every PC.
//
// Frame: metres on a flat ground plan, any right-handed or left-handed axes; yaw = atan2(y, x), a model's front is +X.
// The game adds the ground height, draws the pose and owns the models.
//
// Numbers and where they come from:
// [A] Pedestrians in a crossing conflict (Scientific Reports, Feb 2021, PMC7889901): 0.17 s (step back) and 0.24 s (run on)
//     from seeing to moving, 0.41 s for those who were hit; step back 1.0 m/s, run on 1.8 m/s; speeding up 7.4 m/s2.
// [B] Long side step, young adults: 0.84 m/s peak (PMC4362666, table 2). Usual outdoor walking pace: 1.31 m/s (meta-analysis).
// [C] White-tailed deer and a car (Blackwell and others, PLoS ONE 2014, PMC4198184): they run at 40 % of the distance the
//     approach began at (median 69 m), 17.5 % let it come within 12 m, 36.5 % of approaches ended in a crossing.
// [D] Cattle flight zone: 2-8 m for feedlot cattle, up to 50 m for cattle seldom near people (Grandin).
// [E] Cattle walk at 1.2 m/s (instrumented treadmill study).
// Everything else is marked (estimate).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace OsdsBeings
{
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
	inline double Clamp(double V, double A, double B) { return V < A ? A : V > B ? B : V; }
	inline double Mix(double A, double B, double T) { return A + (B - A) * T; }
	inline Vec Unit(Vec A) { const double L = Length(A); return L > 1e-9 ? A * (1.0 / L) : Vec{ 1.0, 0.0 }; }
	inline Vec Heading(double Yaw) { return { std::cos(Yaw), std::sin(Yaw) }; }
	inline constexpr double Pi = 3.14159265358979323846;
	inline double Turn(double From, double To) { return std::remainder(To - From, 2.0 * Pi); }

	enum class EKind : uint8_t { Person, Crowd, Cow, Dog, Deer };
	inline bool IsAnimal(EKind K) { return K >= EKind::Cow; }

	enum class EState : uint8_t
	{
		Calm,     // as it was placed
		Look,     // head (and body, when it must) turned to the car
		StepBack, // a step or two away, facing the car
		Clear,    // quickly out of the car's path
		Slide,    // too late for legs: moved aside as fast as it takes, before the car is there
		Watch,    // stands and looks after the car
		Settle,   // walks back to its place
		Cheer,    // the crowd, as a car passes
		MoveOff,  // an animal walks away
		Run,      // an animal runs away
		Count
	};
	inline const char* Name(EState S)
	{
		constexpr const char* N[] = { "calm", "look", "step back", "clear", "slide", "watch", "settle", "cheer", "move off", "run" };
		return N[static_cast<int>(S)];
	}

	/** The five poses the people have. Animals always stand. */
	enum class EPose : uint8_t { Stand, Cheer, Cheer2, Clap, Walk };

	/** Whether the drawn model can move its legs (the walk loop, or Bend below in the material). Without, it must not travel. */
	enum class ELegs : uint8_t { Frozen, Moving };

	// ------------------------------------------------------------------ the free ground round one being

	/**
	 * How far a being may go from its place in each of 24 directions. Baked once from the ground plan while the tile is
	 * built (OsdsTileDetail::FGroundPlan lives no longer than that), 40 bytes, and asked in nanoseconds afterwards.
	 */
	struct FRoom
	{
		static constexpr int Sectors = 24;
		Vec Home;
		float UnitM = 0.1f;
		std::array<uint8_t, Sectors> Reach{};

		/** Free(P): nothing stands there and it is no road, with the being's radius round it. StepM: how close the samples are. */
		template <class FFree>
		static FRoom Bake(Vec Home, double MaxM, double StepM, const FFree& Free)
		{
			FRoom R;
			R.Home = Home;
			R.UnitM = static_cast<float>(std::max(MaxM / 255.0, 0.01));
			if (!Free(Home)) return R;
			for (int S = 0; S < Sectors; ++S)
			{
				const double A = 2.0 * Pi * S / Sectors, B = 2.0 * Pi * (S + 1) / Sectors;
				double Good = 0.0;
				for (double Out = StepM; Out <= MaxM + 1e-9; Out += StepM)
				{
					const int N = 1 + static_cast<int>(std::ceil(Out * (B - A) / StepM));
					bool bFree = true;
					for (int i = 0; i <= N && bFree; ++i) bFree = Free(Home + Heading(Mix(A, B, static_cast<double>(i) / N)) * Out);
					if (!bFree) break;
					Good = Out;
				}
				R.Reach[static_cast<size_t>(S)] = static_cast<uint8_t>(std::min(255.0, std::floor(Good / R.UnitM + 1e-6)));
			}
			return R;
		}
		/**
		 * Something thin or put there later (a post: A = B; a fence, a parked car): nobody goes nearer to it than ClearM, the being's
		 * radius included. Who already stands nearer may only go away from it.
		 */
		void Cut(Vec A, Vec B, double ClearM)
		{
			auto Off = [&](Vec P)
			{
				const Vec D = B - A;
				const double L2 = Dot(D, D);
				return Length(P - (A + D * (L2 > 1e-9 ? Clamp(Dot(P - A, D) / L2, 0.0, 1.0) : 0.0)));
			};
			const double Here = Off(Home);
			const double Most = 255.0 * UnitM;
			if (Here > Most + ClearM) return;
			const double Keep = std::min(ClearM, Here - 0.01);
			for (int S = 0; S < Sectors; ++S)
			{
				uint8_t& R = Reach[static_cast<size_t>(S)];
				for (int k = 0; k <= 4 && R > 0; ++k)
				{
					const Vec D = Heading(2.0 * Pi * (S + 0.25 * k) / Sectors);
					const double End = R * static_cast<double>(UnitM);
					double Out = 0.0;
					while (Out < End)
					{
						const double M = Off(Home + D * Out) - Keep;
						if (M < 0.0) break;
						Out += std::max(M, 0.03);
					}
					if (Out < End) R = static_cast<uint8_t>(std::max(0.0, std::floor((Out - 0.06) / UnitM)));
				}
			}
		}
		bool Has(Vec P) const
		{
			const Vec D = P - Home;
			const double L2 = Dot(D, D);
			if (L2 < 0.0009) return true;
			double A = std::atan2(D.Y, D.X);
			if (A < 0.0) A += 2.0 * Pi;
			const double M = Reach[static_cast<size_t>(std::min(Sectors - 1, static_cast<int>(A * Sectors / (2.0 * Pi))))] * static_cast<double>(UnitM);
			return L2 <= M * M;
		}
	};

	// ------------------------------------------------------------------ what goes in

	struct FSpawn
	{
		EKind Kind = EKind::Person;
		ELegs Legs = ELegs::Moving;
		FRoom Room;              // Room.Home is its place
		double Yaw = 0.0;
		double RadiusM = 0.25;   // person 0.25, beagle 0.35, shepherd 0.7, cow 1.2 (half its length: it may turn)
		double WalkMps = 1.2;    // people: walk_speed_mps of the manifest, so the walk loop's shoes hold the ground
		double Z = 0.0;          // the height it stands at: a car on the bridge above it or the road below is nothing to it
		uint32_t Seed = 1;
		/** Behind the fence of a race track or up in a stand: cars that come its way turn off before it. It goes only when one comes through. */
		bool bFenced = false;
	};

	struct FCar
	{
		Vec P;                   // the middle of the body
		Vec V;                   // where it really goes, m/s (reverse and sideways too)
		double Z = 0.0;
		Vec Face{ 1.0, 0.0 };
		double YawRate = 0.0;    // rad/s, the sign of a growing yaw
		double SlowMps2 = 0.0;   // how hard it brakes: who sees that knows it will stop or turn, not come on
		double HalfLenM = 2.3, HalfWidM = 0.95;
		double Loud = 0.0;       // engine, 0 idle .. 1 flat out
		bool bHorn = false;
		/** Traffic that keeps to its lane: nobody steps back from it or stares, but everyone still clears its path. */
		bool bTraffic = false;
		/** Its known way in the next seconds (traffic, a race line), 0.25 s apart, first point 0.25 s ahead. Empty: from V and YawRate. */
		const Vec* Way = nullptr;
		int WayNum = 0;
	};

	/** The air between a being's circle and the car's body where it is now; negative: inside it. */
	inline double BodyGap(const FCar& C, Vec Q, double RadiusM)
	{
		const Vec D = Q - C.P;
		const double X = std::fabs(Dot(D, C.Face)) - C.HalfLenM, Y = std::fabs(Cross(C.Face, D)) - C.HalfWidM;
		const double Out = std::hypot(std::max(X, 0.0), std::max(Y, 0.0));
		return (Out > 0.0 ? Out : std::max(X, Y)) - RadiusM;
	}

	// ------------------------------------------------------------------ what comes out

	struct FLook
	{
		Vec P;
		double Yaw = 0.0;
		float SpeedMps = 0.0f;
		float HeadYaw = 0.0f;     // rad, against the body
		float MoveYaw = 0.0f;     // rad, the way it goes against the body: legs swing along it, the body leans along it
		float Lean = 0.0f;        // rad
		float BobM = 0.0f;
		float HopM = 0.0f;        // off the ground: a jump clear (Slide)
		float StridePhase = 0.0f; // rad, 0 .. 2 pi
		float Stride = 0.0f;      // 0 stands .. 1 full stride
		float Show = 1.0f;        // 1 there, 0 faded out (only when there is no way out at all)
		EPose Pose = EPose::Stand;
		EState State = EState::Calm;
	};

	struct FStats
	{
		int Active = 0, Thinks = 0, Moving = 0;
		int Ghosts = 0;           // since the start: how often the last resort was needed
		int Slides = 0;           // since the start
	};

	// ------------------------------------------------------------------ the rules' numbers

	struct FTemper
	{
		double Nerve = 0.5, Curiosity = 0.5; // 0 .. 1
		double ReactS = 0.3;
		double StepMps = 1.0, RunMps = 1.8, WalkMps = 1.2;
		double Gain = 7.4; // m/s2, setting off in a hurry: people [A], the animals the same (estimate)
	};

	inline double Dice(uint32_t Seed, uint32_t Salt)
	{
		uint32_t H = Seed * 2654435761u ^ (Salt * 2246822519u + 374761393u);
		H ^= H >> 15; H *= 2246822519u; H ^= H >> 13; H *= 3266489917u; H ^= H >> 16;
		return H / 4294967296.0;
	}

	inline FTemper Temper(EKind Kind, uint32_t Seed, double WalkMps)
	{
		FTemper T;
		T.Nerve = Dice(Seed, 1);
		T.Curiosity = Dice(Seed, 2);
		const double R = Dice(Seed, 3);
		switch (Kind)
		{
		case EKind::Person:
		case EKind::Crowd:
			T.ReactS = Mix(0.17, 0.41, R);        // [A]
			T.StepMps = 1.0;                      // [A] back; [B] sideways 0.84
			T.RunMps = Mix(1.8, 2.6, Dice(Seed, 4)); // [A] is the low end; the top is an (estimate)
			T.WalkMps = WalkMps;
			break;
		case EKind::Cow:
			T.ReactS = Mix(0.4, 0.9, R);          // (estimate)
			T.StepMps = T.WalkMps = 1.2;          // [E]
			T.RunMps = Mix(3.5, 5.0, Dice(Seed, 4)); // (estimate)
			break;
		case EKind::Dog:
			T.ReactS = Mix(0.2, 0.4, R);          // (estimate)
			T.StepMps = T.WalkMps = 1.3;          // (estimate)
			T.RunMps = Mix(4.0, 6.0, Dice(Seed, 4)); // (estimate)
			break;
		case EKind::Deer:
			T.ReactS = Mix(0.2, 0.5, R);          // (estimate)
			T.StepMps = T.WalkMps = 1.3;          // (estimate)
			T.RunMps = Mix(8.0, 12.0, Dice(Seed, 4)); // (estimate)
			break;
		}
		return T;
	}

	// ------------------------------------------------------------------ the brain

	class FBrain
	{
	public:
		static constexpr double ActiveM = 80.0;   // who is further from the player's car does nothing
		static constexpr double AheadS = 3.0;     // how far ahead a car's path is looked at
		static constexpr double FenceS = 0.8;     // so far ahead for one behind a race fence (estimate)
		static constexpr double LaneS = 0.5;      // and for traffic, which keeps to its lane and turns off at the corner (estimate)
		static constexpr double WaySlotS = 0.25;
		static constexpr double ThinkS = 0.1;
		static constexpr double PickS = 0.25;     // how often the near ones are picked
		static constexpr int MaxActive = 256;     // the nearest; a big stand's crowd is not this brain's work
		static constexpr double GapM = 0.35;      // the air a being wants between itself and a passing body (estimate)
		static constexpr double SlideMps = 12.0;  // the most a slide may take: faster reads as a jump (estimate)
		static constexpr double LingerS = 40.0;   // who is not done yet when the car has gone may finish

		int Add(const FSpawn& S)
		{
			int Id;
			if (!Spare.empty()) { Id = Spare.back(); Spare.pop_back(); }
			else { Id = static_cast<int>(All.size()); All.emplace_back(); }
			FOne& B = All[static_cast<size_t>(Id)];
			B = FOne();
			B.S = S;
			B.T = Temper(S.Kind, S.Seed, S.WalkMps);
			B.O.P = B.To = S.Room.Home;
			B.O.Yaw = S.Yaw;
			B.bUsed = true;
			B.NextThinkS = NowS + ThinkS * Dice(S.Seed, 5);
			Cells[Cell(S.Room.Home)].push_back(Id);
			PickInS = 0.0;
			return Id;
		}
		/** When its tile goes. */
		void Remove(int Id)
		{
			FOne& B = All[static_cast<size_t>(Id)];
			if (!B.bUsed) return;
			const auto It = Cells.find(Cell(B.S.Room.Home));
			std::erase(It->second, Id);
			if (It->second.empty()) Cells.erase(It);
			std::erase(Active, Id);
			std::erase(Changed, Id);
			B.bUsed = false;
			Spare.push_back(Id);
		}
		/** Nothing is on: the game may walk it along its own way (Carry). Else the brain has it until it is back at its place. */
		bool IsFree(int Id) const
		{
			const FOne& B = All[static_cast<size_t>(Id)];
			return (B.O.State == EState::Calm || B.O.State == EState::Look) && !B.bGoing && B.ThreatS < 0.0 && B.V.X == 0.0 && B.V.Y == 0.0 && !B.bGhost;
		}
		/** The game has moved a free one: it is at P now, and Room is round a place on its way within a step of it. */
		void Carry(int Id, const FRoom& Room, Vec P, double Yaw, double Z)
		{
			FOne& B = All[static_cast<size_t>(Id)];
			const int64_t Old = Cell(B.S.Room.Home), New = Cell(Room.Home);
			if (Old != New)
			{
				const auto It = Cells.find(Old);
				std::erase(It->second, Id);
				if (It->second.empty()) Cells.erase(It);
				Cells[New].push_back(Id);
			}
			B.S.Room = Room;
			B.S.Yaw = B.O.Yaw = Yaw;
			B.S.Z = Z;
			B.O.P = B.To = P;
		}
		/** A car is on this spot now, or as good as: nobody walks on into it. */
		bool IsCarAt(int Id, Vec Q) const
		{
			const FOne& B = All[static_cast<size_t>(Id)];
			for (const FPath& A : Paths) if (Meets(A, B) && BodyAir(A, Q, B.S.RadiusM) < 0.3) return true;
			return false;
		}
		/** A stop stands round it (the game's physics): the car cannot get at it, so it need not fade. */
		void SetHeld(int Id, bool bHeld) { All[static_cast<size_t>(Id)].bHeld = bHeld; }
		const FLook& Get(int Id) const { return All[static_cast<size_t>(Id)].O; }
		/** Who looks different after the last Step: only these need a new place on the graphics card. */
		const std::vector<int>& GetChanged() const { return Changed; }
		const FStats& GetStats() const { return Stats; }

		/** One frame. Cars[0] is the player's: the near ones are near it. Others count where they are near too. */
		void Step(double Dt, const FCar* Cars, int NumCars)
		{
			Changed.clear();
			Stats.Thinks = Stats.Moving = 0;
			if (Dt <= 0.0 || NumCars <= 0) return;
			Dt = std::min(Dt, 0.1);
			NowS += Dt;
			PickInS -= Dt;
			if (PickInS <= 0.0 || Length(Cars[0].P - PickedAt) > 15.0) Pick(Cars[0]);
			Stats.Active = static_cast<int>(Active.size());
			if (Active.empty()) return;
			Paths.clear();
			for (int i = 0; i < NumCars; ++i)
				if (i == 0 || Length(Cars[i].P - Cars[0].P) < ActiveM + 60.0) Paths.push_back(MakePath(Cars[i]));

			Hurry.clear();
			for (const int Id : Active)
			{
				const EState S = All[static_cast<size_t>(Id)].O.State;
				if (S == EState::Clear || S == EState::Slide) Hurry.push_back(Id);
			}
			for (const int Id : Active)
			{
				FOne& B = All[static_cast<size_t>(Id)];
				// Ten times a second each, every one at its own moment; at once when a car is about to be there.
				if (NowS < B.NextThinkS && !IsClose(B)) continue;
				B.NextThinkS = NowS + ThinkS;
				++Stats.Thinks;
				Think(Id, B);
			}
			for (const int Id : Active)
			{
				FOne& B = All[static_cast<size_t>(Id)];
				const FLook Was = B.O;
				Move(Id, B, Dt);
				Guard(B, Dt);
				Draw(B, Dt);
				if (B.O.SpeedMps > 0.0f) ++Stats.Moving;
				if (Differs(Was, B.O)) Changed.push_back(Id);
			}
		}

	private:
		struct FOne
		{
			FSpawn S;
			FTemper T;
			FLook O;
			Vec V, To, Eye;             // speed, where it goes, what it looks at
			double Pace = 0.0, Gain = 7.4; // the speed wanted and how fast it is reached
			double NextThinkS = 0.0, StateS = 0.0;
			double ThreatS = -1.0;      // since when it knows a car is coming at it
			double CarS = -1e9;         // when a car last gave a reason
			double LookedS = -1e9, StuckS = 0.0;
			double NearS = 0.0;
			double HopS = 0.0;          // how long its jump clear takes
			double SeenM = 0.0;         // deer: how far the car was when it was first noticed
			bool bUsed = false, bGoing = false, bEye = false, bGhost = false, bTrapped = false, bHeld = false;
		};
		struct FPath
		{
			static constexpr int Max = static_cast<int>(AheadS / WaySlotS) + 1;
			FCar C;
			std::array<Vec, Max> P;
			double Speed = 0.0, HalfW = 0.0, HalfL = 0.0;
			double LoX = 0.0, LoY = 0.0, HiX = 0.0, HiY = 0.0;
			bool bMoves = false;
		};

		std::vector<FOne> All;
		std::vector<int> Spare, Active, Changed, Late, Hurry;
		std::vector<FPath> Paths;
		std::vector<std::pair<double, int>> Found;
		std::unordered_map<int64_t, std::vector<int>> Cells;
		FStats Stats;
		double NowS = 0.0, PickInS = 0.0;
		Vec PickedAt;

		/** Same level: under a bridge nobody runs from the cars on it (estimate: less than its headroom). */
		static bool Meets(const FPath& A, const FOne& B) { return std::fabs(A.C.Z - B.S.Z) < 3.5; }

		static constexpr double CellM = 64.0;
		static int64_t Cell(int X, int Y) { return (static_cast<int64_t>(X) << 32) ^ static_cast<uint32_t>(Y); }
		static int64_t Cell(Vec P) { return Cell(static_cast<int>(std::floor(P.X / CellM)), static_cast<int>(std::floor(P.Y / CellM))); }

		void Pick(const FCar& Car)
		{
			PickInS = PickS;
			PickedAt = Car.P;
			Found.clear();
			const double Reach = ActiveM + 40.0; // an animal may have gone from its place
			const int X0 = static_cast<int>(std::floor((Car.P.X - Reach) / CellM)), X1 = static_cast<int>(std::floor((Car.P.X + Reach) / CellM));
			const int Y0 = static_cast<int>(std::floor((Car.P.Y - Reach) / CellM)), Y1 = static_cast<int>(std::floor((Car.P.Y + Reach) / CellM));
			// Faster than 27 m/s three seconds are more than 80 m: those right ahead wake too, or they would have no time.
			const Vec Ahead = Car.V * AheadS;
			const double L2 = Dot(Ahead, Ahead);
			auto Look = [&](int X, int Y)
			{
				const auto It = Cells.find(Cell(X, Y));
				if (It == Cells.end()) return;
				for (const int Id : It->second)
				{
					const Vec D = All[static_cast<size_t>(Id)].O.P - Car.P;
					const double M = Length(D);
					const double Along = L2 > 1.0 ? Clamp(Dot(D, Ahead) / L2, 0.0, 1.0) : 0.0;
					if (M < ActiveM || Length(D - Ahead * Along) < 12.0) Found.emplace_back(M, Id);
				}
			};
			for (int X = X0; X <= X1; ++X) for (int Y = Y0; Y <= Y1; ++Y) Look(X, Y);
			if (L2 > ActiveM * ActiveM)
			{
				const Vec End = Car.P + Ahead;
				const int EX0 = static_cast<int>(std::floor((std::min(Car.P.X, End.X) - 12.0) / CellM)), EX1 = static_cast<int>(std::floor((std::max(Car.P.X, End.X) + 12.0) / CellM));
				const int EY0 = static_cast<int>(std::floor((std::min(Car.P.Y, End.Y) - 12.0) / CellM)), EY1 = static_cast<int>(std::floor((std::max(Car.P.Y, End.Y) + 12.0) / CellM));
				for (int X = EX0; X <= EX1; ++X) for (int Y = EY0; Y <= EY1; ++Y)
					if (X < X0 || X > X1 || Y < Y0 || Y > Y1) Look(X, Y);
			}
			if (static_cast<int>(Found.size()) > MaxActive)
			{
				std::nth_element(Found.begin(), Found.begin() + MaxActive, Found.end());
				Found.resize(MaxActive);
			}
			std::sort(Found.begin(), Found.end(), [](const auto& A, const auto& B) { return A.second < B.second; });
			// Who has walked off finishes that and goes back, though the car is long gone; then it sleeps as it stands.
			for (const int Id : Active)
			{
				FOne& B = All[static_cast<size_t>(Id)];
				const auto It = std::lower_bound(Found.begin(), Found.end(), Id, [](const auto& F, int I) { return F.second < I; });
				if (It != Found.end() && It->second == Id) { B.NearS = NowS; continue; }
				if (B.O.State != EState::Calm && NowS - B.NearS < LingerS && static_cast<int>(Found.size() + Late.size()) < MaxActive) { Late.push_back(Id); continue; }
				B.V = {};
				Halt(B);
				B.bEye = false;
				B.O.Pose = EPose::Stand;
				B.O.State = Length(B.O.P - B.S.Room.Home) < 0.1 ? EState::Calm : EState::Watch;
				B.O.SpeedMps = B.O.Stride = B.O.StridePhase = B.O.BobM = B.O.HopM = B.O.Lean = B.O.HeadYaw = 0.0f;
				B.O.Show = 1.0f;
				B.bGhost = false;
				Changed.push_back(Id);
			}
			Active.clear();
			for (const auto& F : Found) { Active.push_back(F.second); All[static_cast<size_t>(F.second)].NearS = NowS; }
			Active.insert(Active.end(), Late.begin(), Late.end());
			std::sort(Active.begin(), Active.end());
			Late.clear();
		}

		static FPath MakePath(const FCar& C)
		{
			FPath A;
			A.C = C;
			A.C.Face = Unit(C.Face);
			A.Speed = Length(C.V);
			A.bMoves = A.Speed > 0.3;
			// A car that slides sideways or spins sweeps a wider strip than its width.
			const double Side = A.bMoves ? std::fabs(Cross(A.C.Face, Unit(C.V))) : 0.0;
			const double Along = std::sqrt(std::max(0.0, 1.0 - Side * Side));
			A.HalfW = C.HalfWidM * Along + C.HalfLenM * Side;
			A.HalfL = C.HalfLenM * Along + C.HalfWidM * Side;
			const double Spin = Clamp((std::fabs(C.YawRate) - 1.0) / 1.0, 0.0, 1.0);
			A.HalfW = Mix(A.HalfW, std::max(A.HalfW, std::hypot(C.HalfLenM, C.HalfWidM)), Spin);
			Vec P = C.P, V = C.V;
			// Braking counts for two thirds: the driver may let go of the pedal (estimate).
			const double Slow = A.bMoves ? 0.67 * Clamp(C.SlowMps2, 0.0, 11.0) * WaySlotS / A.Speed : 0.0;
			for (int i = 0; i < FPath::Max; ++i)
			{
				A.P[static_cast<size_t>(i)] = P;
				A.LoX = i ? std::min(A.LoX, P.X) : P.X; A.HiX = i ? std::max(A.HiX, P.X) : P.X;
				A.LoY = i ? std::min(A.LoY, P.Y) : P.Y; A.HiY = i ? std::max(A.HiY, P.Y) : P.Y;
				if (i < C.WayNum) { P = C.Way[i]; continue; }
				// The turn dies away in about 1.5 s: nobody keeps the wheel where it is for ever (estimate).
				if (std::fabs(C.YawRate) > 1e-3)
				{
					const double Yaw = C.YawRate * std::exp(-(i * WaySlotS) / 1.5) * WaySlotS;
					const double Co = std::cos(Yaw), Si = std::sin(Yaw);
					V = { V.X * Co - V.Y * Si, V.X * Si + V.Y * Co };
				}
				P = P + V * (WaySlotS * std::max(0.0, 1.0 - Slow * (i + 0.5)));
			}
			return A;
		}

		/** The least air between Q and the strip the car will sweep, and when its nose is there; WithinM: which air counts. */
		static double Air(const FPath& A, Vec Q, double RadiusM, double WithinM, double& AtS, Vec* Side = nullptr)
		{
			AtS = 1e9;
			const double Far = A.HalfW + RadiusM + 4.0;
			if (!A.bMoves || Q.X < A.LoX - Far || Q.X > A.HiX + Far || Q.Y < A.LoY - Far || Q.Y > A.HiY + Far) return 1e9;
			double Best = 1e9;
			for (int i = 0; i + 1 < FPath::Max; ++i)
			{
				const Vec P = A.P[static_cast<size_t>(i)], D = A.P[static_cast<size_t>(i) + 1] - P;
				const double L2 = Dot(D, D);
				double T = L2 > 1e-9 ? Dot(Q - P, D) / L2 : 0.0;
				if (i == 0 && T * std::sqrt(L2) < -A.HalfL) continue; // behind it
				if (i + 2 == FPath::Max && T > 1.0 && (T - 1.0) * std::sqrt(L2) > A.HalfL) continue; // not that far yet
				// Its nose is there while its middle is still short of this piece's end or past it: the time goes by the real distance.
				const double NoseS = L2 > 1e-9 ? (i + std::max(T, 0.0) - (A.HalfL + RadiusM) / std::sqrt(L2)) * WaySlotS : i * WaySlotS;
				T = Clamp(T, 0.0, 1.0);
				const Vec E = Q - (P + D * T);
				// Beside the body the strip's edge is a straight line, not a circle round its middle.
				const Vec Way = L2 > 1e-9 ? D * (1.0 / std::sqrt(L2)) : A.C.Face;
				const double Out = std::hypot(std::max(0.0, std::fabs(Dot(E, Way)) - A.HalfL), Cross(Way, E));
				const double M = Out - A.HalfW - RadiusM;
				if (M < Best) { Best = M; if (Side) *Side = Cross(Way, E) >= 0.0 ? Vec{ -Way.Y, Way.X } : Vec{ Way.Y, -Way.X }; }
				if (M < WithinM && AtS > 1e8) AtS = std::max(0.0, NoseS);
			}
			return Best;
		}
		/** The air between Q and the body where it is now; negative: inside it. */
		static double BodyAir(const FPath& A, Vec Q, double RadiusM)
		{
			return BodyGap(A.C, Q, RadiusM);
		}
		/** From when on a car that seems to come at it is taken at its word. */
		static double HeedS(const FPath& A, const FOne& B) { return A.C.bTraffic ? LaneS : B.S.bFenced ? FenceS : AheadS; }
		/** Nothing that moves will pass within WantM of Q, and nothing stands there. */
		bool IsClearOfCars(const FOne& B, Vec Q, double WantM) const
		{
			const double RadiusM = B.S.RadiusM;
			double AtS;
			for (const FPath& A : Paths)
				if (Meets(A, B) && (BodyAir(A, Q, RadiusM) < std::min(WantM, 0.15) || Air(A, Q, RadiusM, WantM, AtS) < WantM)) return false;
			return true;
		}
		bool IsClose(const FOne& B) const
		{
			for (const FPath& A : Paths)
			{
				const double M = A.HalfL + A.Speed * 0.6 + B.S.RadiusM + 1.0;
				const Vec D = B.O.P - A.C.P;
				if (A.bMoves && Meets(A, B) && Dot(D, D) < M * M && Dot(D, A.C.V) > -A.Speed * (A.HalfL + 1.0)) return true;
			}
			return false;
		}
		/** 0 free, 1 someone is there who will have to go too, 2 taken. */
		int Taken(int Me, Vec Q, double RadiusM) const
		{
			int Worst = 0;
			for (const int Id : Active)
			{
				if (Id == Me) continue;
				const FOne& O = All[static_cast<size_t>(Id)];
				const double M = RadiusM + O.S.RadiusM + 0.05;
				const Vec D = Q - O.O.P, E = Q - O.To;
				if (Dot(E, E) < M * M && O.bGoing) return 2;
				if (Dot(D, D) < M * M && !O.bGoing) { if (IsAnimal(O.S.Kind) && O.ThreatS < 0.0) return 2; Worst = 1; } // people make way
			}
			return Worst;
		}

		/**
		 * The nearest place out of every car's path that can be walked to in a straight line over free ground. First with
		 * the air it likes, then with less (flat against the wall), else none.
		 */
		bool FindWayOut(int Me, const FOne& B, double WantM, double MaxM, Vec Side, Vec CarV, Vec& Out) const
		{
			const double Base = std::atan2(Side.Y, Side.X);
			const Vec Way = Unit(CarV);
			for (const double Want : { WantM, 0.2, 0.06 })
			{
				if (Want > WantM) continue;
				double Best = 1e9;
				for (int i = 0; i < 16; ++i)
				{
					const Vec D = Heading(Base + 2.0 * Pi * i / 16.0);
					const double Toward = 1.0 + 0.4 * std::max(0.0, -Dot(D, Way));
					for (double M = 0.2; M <= MaxM && M * Toward < Best; M += 0.2)
					{
						const Vec Q = B.O.P + D * M;
						if (!B.S.Room.Has(Q)) break;
						if (!IsClearOfCars(B, Q, Want)) continue;
						const int T = Taken(Me, Q, B.S.RadiusM);
						if (T == 2) continue;
						const double Cost = M * Toward + T * 1.5;
						if (Cost < Best) { Best = Cost; Out = Q; }
						if (T == 0) break;
					}
				}
				if (Best < 1e8) return true;
			}
			return false;
		}

		void Enter(FOne& B, EState S)
		{
			if (B.O.State == S) return;
			if (S == EState::Slide) ++Stats.Slides;
			B.O.State = S;
			B.StateS = NowS;
		}
		static void Go(FOne& B, Vec To, double Pace, double Gain) { B.To = To; B.Pace = Pace; B.Gain = Gain; B.bGoing = true; B.StuckS = 0.0; }
		static void Halt(FOne& B) { B.bGoing = false; B.To = B.O.P; }

		void Think(int Id, FOne& B)
		{
			const double R = B.S.RadiusM;
			// 1. Is a car coming at me? This comes first, for everyone, always.
			double AtS = 1e9;
			Vec Side{ 1.0, 0.0 };
			const FPath* By = nullptr;
			for (const FPath& A : Paths)
			{
				double S;
				Vec E;
				if (Meets(A, B) && Air(A, B.O.P, R, 0.12, S, &E) < 0.12 && S < AtS && S < HeedS(A, B)) { AtS = S; Side = E; By = &A; }
			}
			B.bTrapped = false;
			if (By)
			{
				B.CarS = NowS;
				B.Eye = By->C.P;
				B.bEye = true;
				if (B.ThreatS < 0.0) B.ThreatS = NowS;
				if (IsUrgent(B, By, AtS)) { GetClear(Id, B, *By, AtS, Side); return; }
				if (!IsBusy(B)) Enter(B, EState::Look);
				return;
			}
			B.ThreatS = -1.0;
			if (B.O.State == EState::Clear || B.O.State == EState::Slide || B.O.State == EState::StepBack)
			{
				if (B.bGoing) { TrackEye(B); return; } // finish the steps
				Enter(B, EState::Watch);
			}
			if (IsAnimal(B.S.Kind)) ThinkAnimal(Id, B); else ThinkPerson(Id, B);
		}

		static bool IsBusy(const FOne& B) { return B.bGoing && B.O.State != EState::Settle; }

		/** Has it seen the car long enough, and is it time? A bold one lets it come closer before it moves. */
		bool IsUrgent(const FOne& B, const FPath* By, double AtS) const
		{
			if (B.O.State == EState::Clear || B.O.State == EState::Slide) return true;
			const double RunS = TimeTo(By->HalfW + B.S.RadiusM + GapM, 0.0, B.T.RunMps, B.T.Gain) + 0.2;
			if (AtS < RunS) return true; // no time to be slow: the reflex
			for (const int O : Hurry) // the one beside me runs: so do I
				if (Length(All[static_cast<size_t>(O)].O.P - B.O.P) < 2.5 && NowS - B.ThreatS >= B.T.ReactS) return true;
			const double React = B.T.ReactS * (B.O.State == EState::Look || B.O.State == EState::Watch ? 0.7 : 1.0);
			return NowS - B.ThreatS >= React && AtS < RunS + Mix(1.8, 0.5, B.T.Nerve); // (estimate)
		}

		void GetClear(int Id, FOne& B, const FPath& By, double AtS, Vec Side)
		{
			const bool bOnWay = (B.O.State == EState::Clear || B.O.State == EState::Slide || B.O.State == EState::StepBack) && B.bGoing;
			Vec To = B.To;
			if (!bOnWay || !IsClearOfCars(B, To, 0.06) || Taken(Id, To, B.S.RadiusM) == 2)
			{
				const double MaxM = 2.0 * By.HalfW + 2.0 * B.S.RadiusM + 3.0;
				if (!FindWayOut(Id, B, GapM + 0.01 * By.Speed, MaxM, Side, By.C.V, To))
				{
					// Walls or others on every side. It stays where it is and is gone before the car is there: nobody is hit.
					B.bTrapped = true;
					Halt(B);
					Enter(B, EState::Look);
					return;
				}
			}
			const double M = Length(To - B.O.P);
			const double Speed = Length(B.V);
			if (TimeTo(M, Speed, B.T.StepMps, 5.0) <= AtS - 0.25) { Enter(B, EState::StepBack); Go(B, To, B.T.StepMps, 5.0); }
			else if (B.O.State != EState::Slide && TimeTo(M, Speed, B.T.RunMps, B.T.Gain) <= AtS) { Enter(B, EState::Clear); Go(B, To, B.T.RunMps, B.T.Gain); }
			else
			{
				// Speed up for a third of the time, slow down for a third. Once on its way it only hurries when it would be late.
				const double LeftS = std::max(0.9 * AtS, 0.05);
				const bool bInTime = B.O.State == EState::Slide && B.bGoing && std::max(0.0, M - 0.2) <= std::max(Speed, 0.7 * B.Pace) * AtS;
				if (B.O.State != EState::Slide) B.HopS = LeftS;
				Enter(B, EState::Slide);
				if (bInTime) B.To = To;
				else Go(B, To, Clamp(1.6 * M / LeftS, B.T.RunMps, SlideMps), Clamp(4.5 * M / (LeftS * LeftS), B.T.Gain, 120.0));
			}
		}
		/** Seconds to cover M metres and stop, from Speed, at no more than Top and with Gain m/s2. */
		static double TimeTo(double M, double Speed, double Top, double Gain)
		{
			if (Speed > 0.5 * Top) return M / Top + 0.5 * Top / Gain;
			return M > Top * Top / Gain ? M / Top + Top / Gain : 2.0 * std::sqrt(M / Gain);
		}

		/** The car it cares about most: the nearest that is no traffic. */
		const FPath* Nearest(const FOne& B, double& M, bool bTrafficToo) const
		{
			const FPath* Best = nullptr;
			M = 1e9;
			for (const FPath& A : Paths)
			{
				if (A.C.bTraffic && !bTrafficToo && !A.C.bHorn) continue;
				if (B.S.Kind != EKind::Crowd && !Meets(A, B)) continue; // a high row cheers too
				const double D = Length(A.C.P - B.O.P);
				if (D < M) { M = D; Best = &A; }
			}
			return Best;
		}
		void TrackEye(FOne& B) const
		{
			double M;
			if (const FPath* A = Nearest(B, M, true)) B.Eye = A->C.P;
		}

		void ThinkPerson(int Id, FOne& B)
		{
			double M;
			const FPath* A = Nearest(B, M, false);
			const bool bPasses = A && A->Speed > 5.0 && M < 25.0 + 35.0 * B.T.Curiosity; // (estimate)
			if (B.S.Kind == EKind::Crowd && B.O.State != EState::Settle && !B.bGoing)
			{
				if (bPasses) B.CarS = NowS;
				const double SinceS = NowS - B.CarS;
				if (bPasses && B.O.State != EState::Cheer)
				{
					if (!B.bEye) { B.bEye = true; B.LookedS = NowS; }
					B.Eye = A->C.P;
					if (NowS - B.LookedS > B.T.ReactS * 3.0) // a wave runs along the fence, not one shout
					{
						Enter(B, EState::Cheer);
						const double D = Dice(B.S.Seed, 6);
						B.O.Pose = D < 0.4 ? EPose::Cheer : D < 0.75 ? EPose::Cheer2 : EPose::Clap;
					}
					return;
				}
				if (B.O.State == EState::Cheer)
				{
					if (A && SinceS < 0.5) B.Eye = A->C.P;
					if (SinceS > Mix(1.5, 4.0, Dice(B.S.Seed, 7))) { B.O.Pose = EPose::Stand; Enter(B, EState::Watch); }
					return;
				}
			}
			// Someone has to get out past me: I make way, the same way.
			if (B.O.State != EState::StepBack || !B.bGoing)
				for (const int O : Hurry)
				{
					const FOne& N = All[static_cast<size_t>(O)];
					const Vec D = B.O.P - N.O.P, E = N.To - N.O.P;
					if (O == Id || !N.bGoing || Length(D) > B.S.RadiusM + N.S.RadiusM + 0.7 || Dot(D, E) <= 0.0) continue;
					const Vec Way = Unit(E);
					for (const double M2 : { 1.0, 0.6, 0.3 })
					{
						const Vec To = B.O.P + Way * M2;
						if (!B.S.Room.Has(To) || !IsClearOfCars(B, To, 0.3)) continue;
						B.CarS = NowS;
						Enter(B, EState::StepBack);
						Go(B, To, B.T.RunMps, B.T.Gain);
						return;
					}
				}
			// 2. It will pass close: a step back.
			if (A && A->bMoves && !A->C.bTraffic && (B.O.State == EState::Calm || B.O.State == EState::Look || B.O.State == EState::Watch))
			{
				double AtS;
				Vec Side;
				const double Want = (0.3 + 0.05 * A->Speed + 0.3 * A->C.Loud) * Mix(1.4, 0.7, B.T.Nerve); // (estimate): about 1 m at 30 mph
				if (Air(*A, B.O.P, B.S.RadiusM, Want, AtS, &Side) < Want && AtS < std::min(2.5, HeedS(*A, B)))
				{
					Vec To;
					B.CarS = NowS;
					B.Eye = A->C.P;
					B.bEye = true;
					if (B.ThreatS < 0.0 && FindWayOut(Id, B, Want, 1.4, Side, A->C.V, To) && Length(To - B.O.P) > 0.15)
					{
						Enter(B, EState::StepBack);
						Go(B, To, B.T.StepMps, 5.0);
						return;
					}
				}
			}
			ThinkRest(Id, B, A, M);
		}

		/** Looking, looking after it, going back. */
		void ThinkRest(int Id, FOne& B, const FPath* A, double M)
		{
			const bool bHorn = A && A->C.bHorn && M < 40.0;
			const double LookM = 10.0 + 25.0 * B.T.Curiosity + (A ? 15.0 * A->C.Loud : 0.0); // (estimate)
			const bool bSees = A && A->Speed > 1.0 && M < LookM;
			switch (B.O.State)
			{
			case EState::Calm:
				if (bHorn || (bSees && NowS - B.LookedS > Mix(40.0, 8.0, B.T.Curiosity)))
				{
					B.LookedS = B.CarS = NowS;
					B.Eye = A->C.P;
					B.bEye = true;
					Enter(B, EState::Look);
				}
				break;
			case EState::Look:
				if (bSees || bHorn) { B.CarS = NowS; B.Eye = A->C.P; }
				if (NowS - B.CarS > 1.0 || (NowS - B.StateS > Mix(1.5, 6.0, B.T.Curiosity) && !bHorn)) { B.LookedS = NowS; B.bEye = false; Enter(B, EState::Calm); }
				break;
			case EState::Watch:
				if (A && M < 60.0) B.Eye = A->C.P;
				if (NowS - std::max(B.CarS, B.StateS) < Mix(2.0, 6.0, Dice(B.S.Seed, 8))) break;
				B.bEye = false;
				if (IsAnimal(B.S.Kind) && NowS - B.StateS < Mix(60.0, 150.0, Dice(B.S.Seed, 9))) break; // it grazes where it is now
				if (Length(B.O.P - B.S.Room.Home) < 0.1) { B.LookedS = NowS; Enter(B, EState::Calm); break; }
				if (CanGoHome(Id, B)) { Enter(B, EState::Settle); Go(B, B.S.Room.Home, B.T.WalkMps, 2.0); }
				break;
			case EState::Settle:
				B.bEye = false;
				if (!CanGoHome(Id, B)) { Halt(B); Enter(B, EState::Watch); B.CarS = NowS; }
				else if (!B.bGoing) { B.LookedS = NowS; Enter(B, EState::Calm); }
				break;
			default:
				if (!B.bGoing) Enter(B, EState::Watch);
				break;
			}
		}
		bool CanGoHome(int Id, const FOne& B) const
		{
			if (B.S.Legs == ELegs::Frozen) return false; // it stays where it was put aside
			const Vec Home = B.S.Room.Home;
			if (Taken(Id, Home, B.S.RadiusM) != 0) return false;
			for (int i = 1; i <= 4; ++i)
				if (!IsClearOfCars(B, Mix2(B.O.P, Home, i / 4.0), 0.8)) return false;
			return true;
		}
		static Vec Mix2(Vec A, Vec B, double T) { return A + (B - A) * T; }

		void ThinkAnimal(int Id, FOne& B)
		{
			double M;
			const FPath* A = Nearest(B, M, true);
			const bool bFleeing = B.O.State == EState::MoveOff || B.O.State == EState::Run;
			if (bFleeing && !B.bGoing) { Enter(B, EState::Watch); B.CarS = NowS; }
			if (!A) { ThinkRest(Id, B, A, M); return; }

			// How near a car may come. Cattle by a road know cars: 3 to 15 m, between the feedlot's and the range's [D].
			const double Dare = B.T.Nerve;
			if (A->Speed < 1.0) B.SeenM = 0.0;
			else if (B.SeenM <= 0.0) B.SeenM = M;
			double Flight = B.S.Kind == EKind::Cow ? Mix(15.0, 3.0, Dare) : B.S.Kind == EKind::Dog ? Mix(9.0, 2.0, Dare)
				: 0.4 * B.SeenM * (Dare > 0.825 ? 0.15 : Mix(1.4, 0.7, Dare)); // deer [C], with the 17.5 % that hardly react
			if (A->C.bTraffic) Flight *= 0.4; // it passes all day (estimate)
			Flight *= 1.0 + 0.4 * A->C.Loud + (A->C.bHorn ? 0.8 : 0.0);
			const bool bComes = A->Speed > 1.0 && Dot(B.O.P - A->C.P, A->C.V) > 0.0;
			const bool bNear = A->Speed > 1.0 && M - A->HalfL < (bComes ? Flight : 0.5 * Flight);

			// Fear is catching: one that runs takes its neighbours along.
			Vec From = A->C.P;
			bool bHerd = false;
			if (!bNear && !bFleeing)
				for (const int O : Active)
				{
					const FOne& N = All[static_cast<size_t>(O)];
					if (O == Id || N.S.Kind != B.S.Kind || N.O.State != EState::Run || NowS - N.StateS < B.T.ReactS) continue;
					if (Length(N.O.P - B.O.P) < 12.0) { bHerd = true; break; } // (estimate)
				}

			if ((bNear || bHerd) && B.S.Legs == ELegs::Moving)
			{
				B.CarS = NowS;
				B.Eye = From;
				B.bEye = true;
				if (B.O.State == EState::Run && B.bGoing) return;
				if (!bFleeing && NowS - B.StateS < B.T.ReactS && B.O.State == EState::Look) return;
				if (!bFleeing && B.O.State != EState::Look && B.O.State != EState::Watch) { Enter(B, EState::Look); return; }
				const bool bRun = bNear && (M - A->HalfL < 0.5 * Flight || A->C.bHorn || B.S.Kind == EKind::Deer);
				if (bFleeing && !bRun && B.bGoing) return;
				const double Far = B.S.Kind == EKind::Cow ? Mix(6.0, 14.0, Dice(B.S.Seed, 10)) : B.S.Kind == EKind::Dog ? Mix(3.0, 8.0, Dice(B.S.Seed, 10)) : Mix(20.0, 45.0, Dice(B.S.Seed, 10));
				Vec To;
				if (FindField(Id, B, From, bRun ? 1.4 * Far : Far, To))
				{
					Enter(B, bRun ? EState::Run : EState::MoveOff);
					Go(B, To, bRun ? B.T.RunMps : B.T.WalkMps, bRun ? 4.0 : 1.5); // (estimate)
				}
				return;
			}
			if (bFleeing && B.bGoing) { B.Eye = A->C.P; return; }
			if (bNear) { B.CarS = NowS; B.Eye = A->C.P; if (!B.bEye) B.LookedS = NowS; B.bEye = true; if (B.O.State == EState::Calm) Enter(B, EState::Look); return; }
			ThinkRest(Id, B, A->C.bTraffic ? nullptr : A, M);
		}

		/** Somewhere away from the car, over free ground, clear of its path. */
		bool FindField(int Id, const FOne& B, Vec From, double FarM, Vec& Out) const
		{
			const Vec Away = Unit(B.O.P - From);
			const double Base = std::atan2(Away.Y, Away.X) + 0.6 * (Dice(B.S.Seed, 11) - 0.5);
			double Best = 1.0; // less than a metre further away is not worth it
			for (int i = 0; i < 12; ++i)
			{
				const Vec D = Heading(Base + 2.0 * Pi * i / 12.0);
				if (Dot(D, Away) < -0.2) continue;
				double M = 0.0;
				while (M < FarM && B.S.Room.Has(B.O.P + D * (M + 0.5))) M += 0.5;
				for (; M >= 1.0; M -= 1.0)
				{
					const Vec Q = B.O.P + D * M;
					if (IsClearOfCars(B, Q, 1.0) && Taken(Id, Q, B.S.RadiusM) == 0 && CrossesInTime(B, D, M)) break;
				}
				const double Good = M * (0.6 + 0.4 * Dot(D, Away));
				if (M >= 1.0 && Good > Best) { Best = Good; Out = B.O.P + D * M; }
			}
			return Best > 1.0;
		}

		/** Over the car's path only well ahead of it (deer do cross [C]), never just in front. */
		bool CrossesInTime(const FOne& B, Vec D, double M) const
		{
			for (double At = 0.5; At < M; At += 1.0)
				for (const FPath& A : Paths)
				{
					double S;
					if (Meets(A, B) && Air(A, B.O.P + D * At, B.S.RadiusM, 0.3, S) < 0.3 && S < At / B.T.WalkMps + 1.0) return false;
				}
			return true;
		}

		// -------------------------------------------------------------- every frame

		void Move(int Id, FOne& B, double Dt)
		{
			if (!B.bGoing && B.V.X == 0.0 && B.V.Y == 0.0) return;
			const Vec D = B.To - B.O.P;
			const double M = Length(D);
			Vec Want;
			if (B.bGoing)
			{
				const double Brake = std::max(B.Gain, 2.0);
				Want = Unit(D) * std::min({ B.Pace, std::sqrt(2.0 * Brake * M), M / Dt });
			}
			const Vec Change = Want - B.V;
			const double C = Length(Change), Most = std::max(B.Gain, 4.0) * Dt * (B.bGoing ? 1.0 : 1.5);
			B.V = C <= Most ? Want : B.V + Change * (Most / C);
			if (B.bGoing && M < 0.02) { B.V = {}; B.bGoing = false; B.To = B.O.P; return; }

			Vec Q = B.O.P + B.V * Dt;
			bool bStop = !B.S.Room.Has(Q) && B.S.Room.Has(B.O.P);
			if (!bStop)
			{
				// Not into another one: go round, or wait until it has gone.
				for (int Try = 0; Try < 2; ++Try)
				{
					const FOne* Hit = Blocker(Id, B, Q);
					if (!Hit) break;
					if (Try == 1) { bStop = true; break; }
					const Vec N = Unit(B.O.P - Hit->O.P);
					const double In = Dot(B.V, N);
					B.V = B.V - N * std::min(In, 0.0);
					Q = B.O.P + B.V * Dt;
					if (!B.S.Room.Has(Q)) { bStop = true; break; }
				}
			}
			if (!bStop)
				for (const FPath& A : Paths) // and not into a car that stands there
				{
					if (!Meets(A, B)) continue;
					const double Now = BodyAir(A, Q, B.S.RadiusM);
					if (Now < 0.05 && Now < BodyAir(A, B.O.P, B.S.RadiusM)) bStop = true;
				}
			if (bStop) { B.V = {}; Q = B.O.P; }
			B.StuckS = Length(Q - B.O.P) < 0.1 * Dt ? B.StuckS + Dt : 0.0;
			if (B.StuckS > 0.8) Halt(B);
			B.O.P = Q;
		}
		const FOne* Blocker(int Id, const FOne& B, Vec Q) const
		{
			for (const int O : Active)
			{
				const FOne& N = All[static_cast<size_t>(O)];
				const double X = Q.X - N.O.P.X, Y = Q.Y - N.O.P.Y, R = B.S.RadiusM + N.S.RadiusM;
				if (X * X + Y * Y >= R * R || O == Id) continue;
				const Vec D = B.O.P - N.O.P;
				if (X * X + Y * Y < Dot(D, D)) return &N; // two placed too close may part
			}
			return nullptr;
		}

		/** The promise: no car ever touches one that is drawn. */
		void Guard(FOne& B, double Dt)
		{
			double Least = 1e9, SoonS = 1e9;
			for (const FPath& A : Paths)
			{
				const Vec D = B.O.P - A.C.P;
				const double Reach = A.C.HalfLenM + B.S.RadiusM + 1.0 + A.Speed * 0.4;
				if (Dot(D, D) > Reach * Reach || !Meets(A, B)) continue;
				Least = std::min(Least, BodyAir(A, B.O.P, B.S.RadiusM));
				double S;
				if (B.bTrapped && Air(A, B.O.P, B.S.RadiusM, 0.0, S) < 0.0) SoonS = std::min(SoonS, S);
			}
			const bool bGo = !B.bHeld && (Least < 0.0 || SoonS < 0.25);
			if (bGo && !B.bGhost) { B.bGhost = true; ++Stats.Ghosts; }
			if (bGo && Least < 0.0) B.O.Show = 0.0f;
			else if (bGo) B.O.Show = static_cast<float>(std::max(0.0, B.O.Show - Dt / 0.15));
			else if (B.bGhost && (Least > 6.0 || B.bHeld))
			{
				B.O.Show = static_cast<float>(std::min(1.0, B.O.Show + Dt / 0.5));
				if (B.O.Show >= 1.0f) B.bGhost = false;
			}
		}

		void Draw(FOne& B, double Dt)
		{
			const double Speed = Length(B.V);
			const bool bAnimal = IsAnimal(B.S.Kind);
			B.O.SpeedMps = static_cast<float>(Speed);
			// Which way the body points: along the way when it walks off or runs, at the car when it steps back.
			double Yaw = B.O.Yaw;
			const double Left = Length(B.To - B.O.P);
			const bool bAlong = B.bGoing && (bAnimal || B.O.State == EState::Settle || (B.O.State == EState::Clear && Left > 0.6));
			const double EyeYaw = std::atan2(B.Eye.Y - B.O.P.Y, B.Eye.X - B.O.P.X);
			const double NeckMax = bAnimal ? 0.8 : 1.1; // (estimate)
			if (bAlong && B.S.Legs == ELegs::Moving) Yaw = std::atan2(B.V.Y, B.V.X);
			else if (B.bEye && std::fabs(Turn(B.O.Yaw, EyeYaw)) > NeckMax && !(bAnimal && B.S.Legs == ELegs::Frozen)) Yaw = EyeYaw;
			else if (!B.bEye && !B.bGoing && !bAnimal && B.O.State == EState::Calm) Yaw = B.S.Yaw;
			if (Speed < 0.05 && bAlong) Yaw = B.O.Yaw;
			const double Rate = (B.S.Kind == EKind::Cow ? 1.2 : 3.5) * (Speed > 1.5 ? 2.0 : 1.0); // rad/s (estimate)
			const double Turned = Clamp(Turn(B.O.Yaw, Yaw), -Rate * Dt, Rate * Dt);
			B.O.Yaw = std::remainder(B.O.Yaw + Turned, 2.0 * Pi);

			const double Head = B.bEye ? Clamp(Turn(B.O.Yaw, EyeYaw), -NeckMax, NeckMax) : 0.0;
			B.O.HeadYaw = static_cast<float>(B.O.HeadYaw + Clamp(Head - B.O.HeadYaw, -4.0 * Dt, 4.0 * Dt));

			// Steps: the phase follows the ground, so feet slip little; turning on the spot takes small steps too.
			const double Size = B.S.Kind == EKind::Cow ? 1.3 : B.S.Kind == EKind::Deer ? 1.3 : B.S.Kind == EKind::Dog ? (B.S.RadiusM < 0.5 ? 0.5 : 0.8) : 1.3; // m a stride at a walk: twice what a foot swings (Shape), so it holds the ground
			const double StrideM = Size * Clamp(0.35 + 0.65 * Speed / B.T.WalkMps, 0.35, bAnimal ? 2.2 : 1.6);
			const double Ground = std::max(Speed * Dt, std::fabs(Turned) * std::max(0.25, 0.5 * B.S.RadiusM));
			double Phase = B.O.StridePhase + 2.0 * Pi * std::min(Ground / StrideM, 3.5 * Dt); // not more than 3.5 strides a second
			if (Phase >= 2.0 * Pi) Phase -= 2.0 * Pi;
			const double Full = B.S.Legs == ELegs::Moving ? Clamp(StrideM / Size, 0.0, 1.0) * (Speed > 0.05 ? 1.0 : std::fabs(Turned) > 1e-5 ? 0.6 : 0.0) : 0.0;
			B.O.Stride = static_cast<float>(B.O.Stride + Clamp(Full - B.O.Stride, -6.0 * Dt, 6.0 * Dt));
			if (B.O.Stride < 1e-4f) { B.O.Stride = 0.0f; Phase = 0.0; }
			B.O.StridePhase = static_cast<float>(Phase);
			B.O.BobM = static_cast<float>((B.S.Kind == EKind::Cow ? 0.025 : B.S.Kind == EKind::Dog ? 0.012 : 0.03) * B.O.Stride * std::fabs(std::sin(Phase)));
			// A slide is a jump: up and down as a body falls, for the time it has. Not higher than a grown-up hops from standing (0.3 m, estimate).
			const double In = !bAnimal && B.O.State == EState::Slide && B.HopS > 0.0 ? (NowS - B.StateS) / B.HopS : 1.0;
			B.O.HopM = static_cast<float>(In > 0.0 && In < 1.0 ? std::min(9.81 * B.HopS * B.HopS / 8.0, 0.3) * 4.0 * In * (1.0 - In) : std::max(0.0, B.O.HopM - 2.0 * Dt));
			if (Speed > 0.05) B.O.MoveYaw = static_cast<float>(Turn(B.O.Yaw, std::atan2(B.V.Y, B.V.X)));
			const double LeanTo = bAnimal ? 0.0 : Clamp(0.05 * Speed, 0.0, 0.14); // up to 8 degrees (estimate)
			B.O.Lean = static_cast<float>(B.O.Lean + Clamp(LeanTo - B.O.Lean, -0.8 * Dt, 0.8 * Dt));
			if (B.O.State != EState::Cheer)
				B.O.Pose = !bAnimal && bAlong && Speed > 0.3 && B.S.Legs == ELegs::Moving ? EPose::Walk : EPose::Stand;
		}

		static bool Differs(const FLook& A, const FLook& B)
		{
			return A.P.X != B.P.X || A.P.Y != B.P.Y || A.Yaw != B.Yaw || A.HeadYaw != B.HeadYaw || A.Lean != B.Lean || A.BobM != B.BobM || A.HopM != B.HopM
				|| A.Stride != B.Stride || A.StridePhase != B.StridePhase || A.Show != B.Show || A.Pose != B.Pose;
		}
	};

	// ------------------------------------------------------------------ legs and a neck for a model with one pose

	/**
	 * Where a standing model's legs and neck are, in its own metres: X forward, Y left or right, Z up. With this a material
	 * can move a one-pose mesh: the same few lines as Bend, per vertex, from StridePhase, Stride, MoveYaw and HeadYaw.
	 */
	struct FShape
	{
		double HipZ = 0.0;                // legs swing from here
		double FootZ = 0.0;               // and are stiff below here
		double ForeX = 0.0, HindX = 0.0;  // the two pairs; equal for people
		double ReachX = 0.3;              // how far from a pair's middle a vertex still belongs to it
		double Swing = 0.35;              // rad at a full stride
		double LiftM = 0.08;
		double NeckX = 0.0, NeckZ = 0.0;  // the head turns beyond (animals, by X) or above (people, by Z) this
		double NeckSoftM = 0.2;
	};
	/** Measured on the ready models (cow_*, dog_*); people by their height, the deer is an (estimate): there is no model yet. */
	inline FShape Shape(EKind Kind, double HeightM)
	{
		switch (Kind)
		{
		case EKind::Cow: return { 0.80, 0.45, 0.20, -0.98, 0.34, 0.40, 0.07, 0.48, 0.0, 0.32 };
		case EKind::Dog: return HeightM < 0.7 ? FShape{ 0.30, 0.15, 0.13, -0.24, 0.12, 0.40, 0.03, 0.12, 0.0, 0.10 } : FShape{ 0.52, 0.28, 0.27, -0.38, 0.20, 0.38, 0.05, 0.32, 0.0, 0.15 };
		case EKind::Deer: return { 0.80, 0.45, 0.40, -0.45, 0.25, 0.40, 0.08, 0.50, 0.0, 0.25 };
		default: return { 0.53 * HeightM, 0.39 * HeightM, 0.0, 0.0, 10.0, 0.38, 0.06, 0.0, 0.845 * HeightM, 0.035 * HeightM };
		}
	}
	struct FPoint { double X = 0.0, Y = 0.0, Z = 0.0; };
	inline double Ease(double T) { T = Clamp(T, 0.0, 1.0); return T * T * (3.0 - 2.0 * T); }

	inline FPoint Bend(FPoint P, const FShape& S, double Phase, double Stride, double MoveYaw, double HeadYaw)
	{
		const bool bFore = S.ForeX == S.HindX || std::fabs(P.X - S.ForeX) < std::fabs(P.X - S.HindX);
		const double LegX = bFore ? S.ForeX : S.HindX;
		const double W = Ease((S.HipZ - P.Z) / (S.HipZ - S.FootZ)) * Ease((S.ReachX - std::fabs(P.X - LegX)) / (0.35 * S.ReachX));
		if (W > 0.0 && Stride > 0.0)
		{
			// Four feet, one after the other: hind, fore on the same side, then the other side.
			const double Mine = Phase + (P.Y > 0.0 ? Pi : 0.0) + (S.ForeX != S.HindX && bFore ? 0.5 * Pi : 0.0);
			const double A = S.Swing * Stride * W * std::sin(Mine);
			const double Down = S.HipZ - P.Z, Out = std::sin(A) * Down;
			P.X += Out * std::cos(MoveYaw);
			// Sideways they open and close: swung like that they would cross.
			P.Y += (P.Y > 0.0 ? 1.0 : -1.0) * std::sin(0.5 * S.Swing * Stride * W * (0.5 - 0.5 * std::cos(Phase))) * Down * std::fabs(std::sin(MoveYaw));
			P.Z += Down * (1.0 - std::cos(A)) + S.LiftM * Stride * W * std::max(0.0, std::cos(Mine));
		}
		const double N = S.NeckZ > 0.0 ? Ease((P.Z - S.NeckZ) / S.NeckSoftM) : Ease((P.X - S.NeckX) / S.NeckSoftM);
		if (N > 0.0 && HeadYaw != 0.0)
		{
			const double A = HeadYaw * N, C = std::cos(A), Si = std::sin(A), X = P.X - S.NeckX;
			const double Y = P.Y;
			P.X = S.NeckX + X * C - Y * Si;
			P.Y = X * Si + Y * C;
		}
		return P;
	}
}
