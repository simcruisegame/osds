// Copyright OSDS contributors. All Rights Reserved.

#pragma once

// The rules of World/OsdsBeingBrain.h, each as a small scene with a car. Plain C++: OsdsBeingBrainTests.cpp runs them in the
// game's test list, lab/beings/cpp/being_test.cpp without Unreal.

#include "World/OsdsBeingBrain.h"

#include <chrono>
#include <cstdio>
#include <string>
#include <tuple>

namespace OsdsBeingScenes
{
	using namespace OsdsBeings;

	struct FCheck { bool bOk; std::string What; };
	struct FScene { const char* Name; std::vector<FCheck> (*Run)(); };

	inline constexpr double Mph = 0.44704;

	template <class... TArgs>
	std::string Say(const char* Format, TArgs... Args)
	{
		char B[256];
		std::snprintf(B, sizeof(B), Format, Args...);
		return B;
	}

	/** The body's box against a being's circle, worked out apart from the brain's own sum. */
	inline double Gap(const FCar& C, Vec P, double RadiusM)
	{
		const Vec D = P - C.P;
		const double X = Dot(D, C.Face), Y = Cross(C.Face, D);
		return Length({ X - Clamp(X, -C.HalfLenM, C.HalfLenM), Y - Clamp(Y, -C.HalfWidM, C.HalfWidM) }) - RadiusM;
	}
	inline FSpawn At(EKind Kind, Vec P, uint32_t Seed, double RoomM = 20.0)
	{
		FSpawn S;
		S.Kind = Kind;
		S.Seed = Seed;
		S.RadiusM = Kind == EKind::Cow ? 1.2 : Kind == EKind::Deer ? 0.9 : Kind == EKind::Dog ? 0.7 : 0.25;
		S.Room = FRoom::Bake(P, RoomM, 0.5, [](Vec) { return true; });
		return S;
	}
	inline FCar Car(Vec P, double Yaw, double Mps)
	{
		FCar C;
		C.P = P;
		C.Face = Heading(Yaw);
		C.V = C.Face * Mps;
		return C;
	}

	struct FWatch
	{
		double LeastGapM = 1e9;   // while drawn
		double TopMps = 0.0, TopMps2 = 0.0, WentM = 0.0, LeastShow = 1.0, LeastPairM = 1e9;
		bool bSaw[static_cast<int>(EState::Count)] = {};
		bool Saw(EState S) const { return bSaw[static_cast<int>(S)]; }
	};

	/** Drives on for Seconds; Drive(car, t) may steer. Every being is watched in every frame. */
	template <class FDrive>
	FWatch Play(FBrain& B, const std::vector<int>& Ids, const std::vector<FSpawn>& Who, FCar& C, double Seconds, const FDrive& Drive, double Fps = 60.0)
	{
		FWatch W;
		std::vector<Vec> Was, WasV(Ids.size());
		for (const int Id : Ids) Was.push_back(B.Get(Id).P);
		const double Dt = 1.0 / Fps;
		for (double T = 0.0; T < Seconds; T += Dt)
		{
			Drive(C, T);
			C.P = C.P + C.V * Dt;
			B.Step(Dt, &C, 1);
			for (size_t i = 0; i < Ids.size(); ++i)
			{
				const FLook& L = B.Get(Ids[i]);
				if (L.Show > 0.0f) W.LeastGapM = std::min(W.LeastGapM, Gap(C, L.P, Who[i].RadiusM));
				const Vec V = (L.P - Was[i]) * Fps;
				W.TopMps = std::max(W.TopMps, Length(V));
				W.TopMps2 = std::max(W.TopMps2, Length(V - WasV[i]) * Fps);
				W.WentM = std::max(W.WentM, Length(L.P - Who[i].Room.Home));
				W.LeastShow = std::min(W.LeastShow, static_cast<double>(L.Show));
				W.bSaw[static_cast<int>(L.State)] = true;
				WasV[i] = V;
				Was[i] = L.P;
				for (size_t j = 0; j < i; ++j) W.LeastPairM = std::min(W.LeastPairM, Length(L.P - B.Get(Ids[j]).P) - Who[i].RadiusM - Who[j].RadiusM);
			}
		}
		return W;
	}
	inline void Straight(FCar&, double) {}

	// ------------------------------------------------------------------ the promise

	/** A car straight at one: 100 of them with other nerves, standing up to 0.9 m off its middle, any facing. */
	inline std::vector<FCheck> StraightAt(EKind Kind, std::initializer_list<double> Speeds, bool bLegsOnly)
	{
		std::vector<FCheck> Out;
		for (const double Speed : Speeds)
		{
			double Gap = 1e9, Top = 0.0, Show = 1.0;
			int Slides = 0, Ghosts = 0, Moved = 0;
			for (uint32_t Seed = 1; Seed <= 100; ++Seed)
			{
				FBrain B;
				FSpawn S = At(Kind, { 0.0, 1.8 * (Dice(Seed, 90) - 0.5) }, Seed);
				S.Yaw = 6.28 * Dice(Seed, 91);
				const int Id = B.Add(S);
				const double V = Speed * Mph;
				FCar C = Car({ -std::max(30.0, V * 5.0), 0.0 }, 0.0, V);
				const FWatch W = Play(B, { Id }, { S }, C, -C.P.X / V + 2.0, Straight);
				Gap = std::min(Gap, W.LeastGapM); Top = std::max(Top, W.TopMps); Show = std::min(Show, W.LeastShow);
				Slides += B.GetStats().Slides; Ghosts += B.GetStats().Ghosts; Moved += W.WentM > 0.3;
			}
			Out.push_back({ Gap > 0.0 && Ghosts == 0 && Show == 1.0 && Moved == 100 && (!bLegsOnly || Slides == 0),
				Say("%.0f mph: least gap %.2f m, top %.1f m/s, %d of 100 needed the slide, %d faded", Speed, Gap, Top, Slides, Ghosts) });
		}
		return Out;
	}
	inline std::vector<FCheck> CarAtPerson() { return StraightAt(EKind::Person, { 5.0, 30.0, 60.0, 120.0 }, true); }
	inline std::vector<FCheck> CarAtAnimal()
	{
		std::vector<FCheck> Out;
		for (const EKind K : { EKind::Cow, EKind::Dog, EKind::Deer })
			for (FCheck& C : StraightAt(K, { 5.0, 30.0, 60.0 }, false)) Out.push_back(std::move(C));
		return Out;
	}

	/** Goes by 3 m away, then turns in so late that no legs could do it. */
	inline std::vector<FCheck> LateSwerve()
	{
		std::vector<FCheck> Out;
		for (const double Speed : { 30.0, 60.0 })
			for (const double Late : { 0.6, 0.35 })
			{
				double Gap = 1e9, Top = 0.0;
				int Slides = 0, Ghosts = 0;
				for (uint32_t Seed = 1; Seed <= 100; ++Seed)
				{
					FBrain B;
					const FSpawn S = At(EKind::Person, { 0.0, 0.0 }, Seed);
					const int Id = B.Add(S);
					const double V = Speed * Mph;
					FCar C = Car({ -V * 4.0, 3.0 }, 0.0, V);
					// The nose is to be on it Late seconds after the turn.
					const FWatch W = Play(B, { Id }, { S }, C, 6.0, [&](FCar& K, double)
					{
						const double Nose = Length(K.P - Vec{}) - K.HalfLenM;
						if (K.V.Y == 0.0 && Nose < V * Late) { K.Face = Unit(Vec{} - K.P); K.V = K.Face * V; }
					});
					Gap = std::min(Gap, W.LeastGapM); Top = std::max(Top, W.TopMps);
					Slides += B.GetStats().Slides; Ghosts += B.GetStats().Ghosts;
				}
				Out.push_back({ Gap > 0.0 && Ghosts == 0 && Top <= FBrain::SlideMps + 0.01, Say("%.0f mph, %.2f s warning: least gap %.2f m, top %.1f m/s (%.2f m in a frame), %d slides, %d faded",
					Speed, Late, Gap, Top, Top / 60.0, Slides, Ghosts) });
			}
		return Out;
	}

	/** A jump aside leaves the ground and comes back to it: before 4.5 it slid along the ground like a skate. */
	inline std::vector<FCheck> JumpClear()
	{
		double Top = 0.0, After = 0.0;
		int Jumped = 0;
		for (uint32_t Seed = 1; Seed <= 100; ++Seed)
		{
			FBrain B;
			const FSpawn S = At(EKind::Person, { 0.0, 0.0 }, Seed);
			const int Id = B.Add(S);
			const double V = 30.0 * Mph;
			FCar C = Car({ -V * 4.0, 3.0 }, 0.0, V);
			double High = 0.0;
			Play(B, { Id }, { S }, C, 8.0, [&](FCar& K, double)
			{
				High = std::max(High, static_cast<double>(B.Get(Id).HopM));
				if (K.V.Y == 0.0 && Length(K.P) - K.HalfLenM < 0.35 * V) { K.Face = Unit(Vec{} - K.P); K.V = K.Face * V; } // turns at them 0.35 s away
			});
			Top = std::max(Top, High);
			After = std::max(After, static_cast<double>(B.Get(Id).HopM));
			if (High > 0.02) ++Jumped;
		}
		return { { Top <= 0.3 && After == 0.0, Say("highest jump %.2f m, %.2f m above the ground at the end; %d of 100 jumped", Top, After, Jumped) },
			{ Jumped > 0, "somebody jumps" } };
	}

	/** Round a bend, backwards, and sideways in a slide. */
	inline std::vector<FCheck> OddWays()
	{
		std::vector<FCheck> Out;
		for (int Way = 0; Way < 3; ++Way)
		{
			double Least = 1e9;
			int Ghosts = 0;
			for (uint32_t Seed = 1; Seed <= 60; ++Seed)
			{
				FBrain B;
				const FSpawn S = At(EKind::Person, { 0.0, 0.0 }, Seed);
				const int Id = B.Add(S);
				const double V = 13.4, Rate = Way == 0 ? 0.35 : 0.0;
				// The bend: a circle through the being, begun 1.4 rad before it.
				const double R = V / 0.35;
				FCar C = Way == 0 ? Car({ -R * std::sin(1.4), R * (1.0 - std::cos(1.4)) }, -1.4, V) : Car({ -45.0, 0.3 }, 0.0, V);
				if (Way == 1) C.Face = { -1.0, 0.0 };
				if (Way == 2) C.Face = Heading(1.2);
				C.YawRate = Rate;
				const FWatch W = Play(B, { Id }, { S }, C, 6.0, [&](FCar& K, double)
				{
					if (Rate == 0.0) return;
					const double Y = std::atan2(K.V.Y, K.V.X) + Rate / 60.0;
					K.Face = Heading(Y);
					K.V = K.Face * V;
				});
				Least = std::min(Least, W.LeastGapM);
				Ghosts += B.GetStats().Ghosts;
			}
			const char* N[] = { "round a bend", "backwards", "sideways" };
			Out.push_back({ Least > 0.0 && Ghosts == 0, Say("%s at 30 mph: least gap %.2f m, %d faded", N[Way], Least, Ghosts) });
		}
		return Out;
	}

	/** A sidewalk: a wall on one side (y > 1), the road on the other (y < -1.2). Nobody enters either. */
	inline std::vector<FCheck> WallAndRoad()
	{
		std::vector<FCheck> Out;
		auto Free = [](Vec P) { return P.Y < 1.0 - 0.25 && P.Y > -1.2 + 0.25; };
		for (const double Y : { -1.6, 1.4 }) // the car's middle: half on the sidewalk from the road side; through the wall side
		{
			double Gap = 1e9;
			int Ghosts = 0;
			bool bOut = false;
			for (uint32_t Seed = 1; Seed <= 60; ++Seed)
			{
				FBrain B;
				FSpawn S = At(EKind::Person, { 0.0, Y < 0.0 ? -0.6 : 0.5 }, Seed);
				S.Room = FRoom::Bake(S.Room.Home, 10.0, 0.1, Free);
				const int Id = B.Add(S);
				FCar C = Car({ -50.0, Y }, 0.0, 13.4);
				const FWatch W = Play(B, { Id }, { S }, C, 12.0, [&](FCar&, double) { bOut |= !Free(B.Get(Id).P); });
				Gap = std::min(Gap, W.LeastGapM);
				Ghosts += B.GetStats().Ghosts;
			}
			Out.push_back({ !bOut && Gap > 0.0 && Ghosts == 0, Say("car at y %.1f: least gap %.2f m, %s the free strip, %d faded", Y, Gap, bOut ? "LEFT" : "stayed on", Ghosts) });
		}
		return Out;
	}

	/** No way out at all: it is faded out before the car is there, and comes back when the car is gone. */
	inline std::vector<FCheck> NoWayOut()
	{
		double Gap = 1e9, Went = 0.0, Back = 1.0;
		int Ghosts = 0;
		for (uint32_t Seed = 1; Seed <= 40; ++Seed)
		{
			FBrain B;
			FSpawn S = At(EKind::Person, { 0.0, 0.0 }, Seed);
			S.Room = FRoom::Bake({}, 5.0, 0.1, [](Vec P) { return std::fabs(P.Y) < 0.4 && std::fabs(P.X) < 1.0; });
			const int Id = B.Add(S);
			FCar C = Car({ -60.0, 0.0 }, 0.0, 13.4);
			const FWatch W = Play(B, { Id }, { S }, C, 8.0, Straight);
			Gap = std::min(Gap, W.LeastGapM); Went = std::max(Went, W.WentM); Back = std::min(Back, static_cast<double>(B.Get(Id).Show));
			Ghosts += B.GetStats().Ghosts;
		}
		return { { Gap > 0.0 && Ghosts == 40 && Back == 1.0 && Went < 1.1, Say("boxed in: gone with %.2f m to spare, %d of 40 faded, all back after", Gap, Ghosts) } };
	}

	/** A group of 30 in the way: all get clear, and never through each other. */
	inline std::vector<FCheck> Pack()
	{
		std::vector<FCheck> Out;
		for (const double Speed : { 5.0, 10.0, 20.0, 30.0, 45.0, 60.0 })
		{
			FBrain B;
			std::vector<int> Ids;
			std::vector<FSpawn> Who;
			for (uint32_t i = 0; i < 30; ++i)
			{
				Who.push_back(At(EKind::Person, { (i / 5) * 0.9, (i % 5) * 0.8 - 1.6 }, i + 7));
				Ids.push_back(B.Add(Who.back()));
			}
			const double V = Speed * Mph;
			FCar C = Car({ -V * 5.0 - 10.0, 0.0 }, 0.0, V);
			const FWatch W = Play(B, Ids, Who, C, 9.0, Straight);
			Out.push_back({ W.LeastGapM > 0.0 && W.LeastPairM > -0.001 && B.GetStats().Ghosts == 0 && W.TopMps <= FBrain::SlideMps + 0.01, Say("%.0f mph: least gap to the car %.2f m, between two %.2f m, %d slides, %d of 30 faded, top %.1f m/s",
				Speed, W.LeastGapM, W.LeastPairM, B.GetStats().Slides, B.GetStats().Ghosts, W.TopMps) });
		}
		return Out;
	}

	/** A car of the traffic leaves the road while the player's stands 40 m off. */
	inline std::vector<FCheck> OtherCar()
	{
		double Least = 1e9;
		int Ghosts = 0;
		for (uint32_t Seed = 1; Seed <= 60; ++Seed)
		{
			FBrain B;
			const FSpawn S = At(EKind::Person, {}, Seed);
			const int Id = B.Add(S);
			FCar C[2] = { Car({ 0.0, 40.0 }, 0.0, 0.0), Car({ -60.0, 0.2 }, 0.0, 13.4) };
			C[1].bTraffic = true;
			for (int i = 0; i < 480; ++i)
			{
				C[1].P = C[1].P + C[1].V * (1.0 / 60.0);
				B.Step(1.0 / 60.0, C, 2);
				Least = std::min(Least, Gap(C[1], B.Get(Id).P, S.RadiusM));
			}
			Ghosts += B.GetStats().Ghosts;
		}
		return { { Least > 0.0 && Ghosts == 0, Say("another car at it, 30 mph: least gap %.2f m, %d faded", Least, Ghosts) } };
	}

	/** A slow PC and a fast one. */
	inline std::vector<FCheck> SlowFrames()
	{
		std::vector<FCheck> Out;
		for (const double Fps : { 12.0, 30.0, 144.0 })
		{
			double Gap = 1e9;
			for (uint32_t Seed = 1; Seed <= 60; ++Seed)
			{
				FBrain B;
				const FSpawn S = At(EKind::Person, { 0.0, 0.2 }, Seed);
				const int Id = B.Add(S);
				FCar C = Car({ -100.0, 0.0 }, 0.0, 26.8);
				Gap = std::min(Gap, Play(B, { Id }, { S }, C, 6.0, Straight, Fps).LeastGapM);
			}
			Out.push_back({ Gap > 0.0, Say("%.0f frames a second, 60 mph: least gap %.2f m", Fps, Gap) });
		}
		return Out;
	}

	// ------------------------------------------------------------------ people

	/** A car 1 m from the shoulder at 30 mph: most step back, look after it, and are back in their place in the end. */
	inline std::vector<FCheck> StepBackAndSettle()
	{
		int Stepped = 0, Watched = 0, Home = 0, Settled = 0;
		double Far = 0.0, Top = 0.0;
		for (uint32_t Seed = 1; Seed <= 100; ++Seed)
		{
			FBrain B;
			const FSpawn S = At(EKind::Person, { 0.0, 1.95 }, Seed); // 0.75 m of air
			const int Id = B.Add(S);
			FCar C = Car({ -60.0, 0.0 }, 0.0, 13.4);
			const FWatch W = Play(B, { Id }, { S }, C, 25.0, Straight);
			Stepped += W.Saw(EState::StepBack); Watched += W.Saw(EState::Watch); Settled += W.Saw(EState::Settle);
			Home += Length(B.Get(Id).P - S.Room.Home) < 0.1 && B.Get(Id).State == EState::Calm;
			Far = std::max(Far, W.WentM); Top = std::max(Top, W.TopMps);
		}
		return { { Stepped >= 50 && Stepped <= 99 && Watched == Stepped && Settled == Stepped, Say("%d of 100 stepped back, %d looked after it, %d walked back", Stepped, Watched, Settled) },
			{ Home == 100 && Far < 1.5 && Top < 1.9, Say("%d of 100 stand in their place again; furthest %.2f m, top %.2f m/s", Home, Far, Top) } };
	}

	/** Traffic in its lane and a parked car leave people alone. */
	inline std::vector<FCheck> LeftAlone()
	{
		int Moved = 0, Looked = 0;
		for (uint32_t Seed = 1; Seed <= 60; ++Seed)
		{
			FBrain B;
			const FSpawn S = At(EKind::Person, { 0.0, 2.2 }, Seed);
			const int Id = B.Add(S);
			FCar C = Car({ -60.0, 0.0 }, 0.0, 13.4);
			C.bTraffic = true;
			const FWatch W = Play(B, { Id }, { S }, C, 10.0, Straight);
			Moved += W.WentM > 0.0; Looked += W.Saw(EState::Look);
		}
		FBrain B;
		const FSpawn S = At(EKind::Person, { 0.0, 1.3 }, 3);
		const int Id = B.Add(S);
		FCar C = Car({}, 0.0, 0.0);
		const FWatch W = Play(B, { Id }, { S }, C, 5.0, Straight);
		return { { Moved == 0 && Looked == 0, Say("traffic 1 m away: %d of 60 moved, %d stared", Moved, Looked) }, { W.WentM == 0.0, "a parked car beside it: stands" } };
	}

	/** Heads turn to a loud car and to the horn; the curious look more. */
	inline std::vector<FCheck> Looking()
	{
		auto Count = [](double Loud, bool bHorn, bool bCurious)
		{
			int N = 0, All = 0;
			for (uint32_t Seed = 1; Seed <= 300; ++Seed)
			{
				if ((Dice(Seed, 2) > 0.5) != bCurious) continue;
				++All;
				FBrain B;
				FSpawn S = At(EKind::Person, { 0.0, 20.0 }, Seed);
				S.Yaw = -Pi / 2.0;
				const int Id = B.Add(S);
				FCar C = Car({ -50.0, 0.0 }, 0.0, 10.0);
				C.Loud = Loud;
				C.bHorn = bHorn;
				bool bTurned = false;
				Play(B, { Id }, { S }, C, 6.0, [&](FCar&, double) { bTurned |= std::fabs(B.Get(Id).HeadYaw) > 0.2f; });
				N += bTurned;
			}
			return 100 * N / std::max(All, 1);
		};
		const int Quiet = Count(0.0, false, false), Curious = Count(0.0, false, true), Loud = Count(1.0, false, false), Horn = Count(0.0, true, false);
		return { { Curious > Quiet && Loud > Quiet && Horn == 100, Say("20 m away heads turn: %d %% of the calm, %d %% of the curious, %d %% when loud, %d %% at the horn", Quiet, Curious, Loud, Horn) } };
	}

	/** The crowd cheers as a car passes, not all in one frame, and stops. */
	inline std::vector<FCheck> Cheering()
	{
		FBrain B;
		std::vector<int> Ids;
		std::vector<FSpawn> Who;
		for (uint32_t i = 0; i < 60; ++i) { Who.push_back(At(EKind::Crowd, { i * 1.0 - 30.0, 9.0 }, i + 1)); Who.back().Room = { Who.back().Room.Home }; Ids.push_back(B.Add(Who.back())); }
		FCar C = Car({ -150.0, 0.0 }, 0.0, 40.0);
		int Most = 0, Step = 0, Last = 0;
		int Poses[5] = {};
		Play(B, Ids, Who, C, 14.0, [&](FCar&, double)
		{
			int N = 0;
			for (const int Id : Ids) N += B.Get(Id).State == EState::Cheer;
			Most = std::max(Most, N); Step = std::max(Step, N - Last); Last = N;
			if (N == 60) for (int& P : Poses) P = 0;
			if (N == 60) for (const int Id : Ids) ++Poses[static_cast<int>(B.Get(Id).Pose)];
		});
		return { { Most >= 55 && Step <= 12 && Last == 0, Say("%d of 60 cheer, at most %d start in one frame, %d still cheer at the end", Most, Step, Last) },
			{ B.GetStats().Ghosts == 0 && B.Get(Ids[0]).P.Y == 9.0, "nobody left the fence" } };
	}

	/** The car stops on its place: it waits, and goes back when the car has left. */
	inline std::vector<FCheck> PlaceTaken()
	{
		FBrain B;
		const FSpawn S = At(EKind::Person, { 0.0, 0.0 }, 5);
		const int Id = B.Add(S);
		FCar C = Car({ -40.0, 0.0 }, 0.0, 9.0);
		const FWatch W = Play(B, { Id }, { S }, C, 30.0, [](FCar& K, double) { if (K.P.X > -1.0) K.V = {}; });
		const double Away = Length(B.Get(Id).P);
		C.V = { 9.0, 0.0 };
		Play(B, { Id }, { S }, C, 20.0, Straight);
		return { { Away > 1.0 && W.LeastGapM > 0.0, Say("a car stands on its place: it waits %.1f m away", Away) },
			{ Length(B.Get(Id).P) < 0.1, "and goes back when the car has left" } };
	}

	// ------------------------------------------------------------------ animals

	/** A car passes a cow at 6 m, 25 mph. */
	inline std::vector<FCheck> CowMovesOff()
	{
		int Looked = 0, Walked = 0, Ran = 0, Further = 0;
		double Top = 0.0;
		for (uint32_t Seed = 1; Seed <= 100; ++Seed)
		{
			FBrain B;
			const FSpawn S = At(EKind::Cow, { 0.0, 7.0 }, Seed, 30.0);
			const int Id = B.Add(S);
			FCar C = Car({ -60.0, 0.0 }, 0.0, 11.0);
			const FWatch W = Play(B, { Id }, { S }, C, 30.0, Straight);
			Looked += W.Saw(EState::Look); Walked += W.Saw(EState::MoveOff); Ran += W.Saw(EState::Run);
			Further += B.Get(Id).P.Y > 9.0 && B.Get(Id).SpeedMps == 0.0f;
			Top = std::max(Top, W.TopMps);
		}
		return { { Looked >= 90 && Walked + Ran >= 40 && Further >= 40 && Further < 100, Say("of 100 cows %d look up, %d walk off, %d run, %d stand further away after; top %.1f m/s", Looked, Walked, Ran, Further, Top) } };
	}

	/** A model that cannot move its legs never travels, except out of a car's path. */
	inline std::vector<FCheck> FrozenStands()
	{
		double Went = 0.0, Hit = 1e9;
		for (uint32_t Seed = 1; Seed <= 60; ++Seed)
		{
			FBrain B;
			FSpawn S = At(EKind::Cow, { 0.0, 5.0 }, Seed, 30.0);
			S.Legs = ELegs::Frozen;
			int Id = B.Add(S);
			FCar C = Car({ -60.0, 0.0 }, 0.0, 11.0);
			C.bHorn = true;
			Went = std::max(Went, Play(B, { Id }, { S }, C, 12.0, Straight).WentM);
			FBrain D;
			S.Room.Home = { 0.0, 0.0 };
			Id = D.Add(S);
			C = Car({ -60.0, 0.0 }, 0.0, 11.0);
			Hit = std::min(Hit, Play(D, { Id }, { S }, C, 12.0, Straight).LeastGapM);
		}
		return { { Went == 0.0, Say("frozen cow, car and horn at 5 m: moved %.2f m", Went) }, { Hit > 0.0, Say("frozen cow in the path: put aside, least gap %.2f m", Hit) } };
	}

	inline std::vector<FCheck> DeerRuns()
	{
		int Ran = 0, Froze = 0;
		double Top = 0.0;
		std::vector<double> At40;
		for (uint32_t Seed = 1; Seed <= 200; ++Seed)
		{
			FBrain B;
			const FSpawn S = At(EKind::Deer, { 0.0, 8.0 }, Seed, 60.0);
			const int Id = B.Add(S);
			FCar C = Car({ -100.0, 0.0 }, 0.0, 15.0);
			double RanAt = 0.0;
			const FWatch W = Play(B, { Id }, { S }, C, 12.0, [&](FCar& K, double) { if (RanAt == 0.0 && B.Get(Id).State == EState::Run) RanAt = Length(K.P - B.Get(Id).P); });
			Ran += RanAt > 0.0; Froze += RanAt < 12.0;
			At40.push_back(RanAt);
			Top = std::max(Top, W.TopMps);
		}
		std::sort(At40.begin(), At40.end());
		const double Share = At40[100] / 80.0;
		return { { Share > 0.28 && Share < 0.52 && Froze >= 14 && Froze <= 60, Say("of 200 deer %d run, half of them at %.0f %% of the first distance (study: 40 %%), %d let it within 12 m (study: 17.5 %%), top %.1f m/s", Ran, 100.0 * Share, Froze, Top) } };
	}

	inline std::vector<FCheck> HerdFollows()
	{
		FBrain B;
		std::vector<int> Ids;
		std::vector<FSpawn> Who;
		for (uint32_t i = 0; i < 6; ++i) { Who.push_back(At(EKind::Cow, { (i % 2) * 5.0, 5.0 + i * 5.0 }, i + 30, 40.0)); Ids.push_back(B.Add(Who.back())); }
		FCar C = Car({ -60.0, 0.0 }, 0.0, 14.0);
		C.bHorn = true;
		const FWatch W = Play(B, Ids, Who, C, 15.0, Straight);
		int Far = 0;
		for (size_t i = 3; i < 6; ++i) Far += Length(B.Get(Ids[i]).P - Who[i].Room.Home) > 1.0;
		return { { Far >= 1 && W.LeastPairM > -0.001, Say("%d of the 3 far cows follow the near ones; least gap between two %.2f m", Far, W.LeastPairM) } };
	}

	// ------------------------------------------------------------------ cost and order

	inline std::vector<FCheck> FarIsFree()
	{
		FBrain B;
		for (uint32_t i = 0; i < 5000; ++i) B.Add(At(EKind::Person, { 300.0 + (i % 100) * 2.0, (i / 100) * 2.0 }, i, 0.6));
		FCar C = Car({}, 0.0, 0.0);
		int Thinks = 0, Active = 0, Changed = 0;
		for (int i = 0; i < 120; ++i) { B.Step(1.0 / 60.0, &C, 1); Thinks += B.GetStats().Thinks; Active += B.GetStats().Active; Changed += static_cast<int>(B.GetChanged().size()); }
		return { { Thinks == 0 && Active == 0 && Changed == 0, Say("5,000 people 300 m away: %d thoughts, %d changed", Thinks, Changed) } };
	}

	/** 200 within reach, a car through the middle of them. Counts always; the clock is only printed (a busy PC is no fault). */
	inline std::vector<FCheck> Cost()
	{
		std::vector<FCheck> Out;
		for (int Fast = 0; Fast < 2; ++Fast)
		{
			FBrain B;
			for (uint32_t i = 0; i < 200; ++i)
				B.Add(At(i % 10 == 0 ? EKind::Cow : i % 3 == 0 ? EKind::Crowd : EKind::Person, { (i % 20) * 6.0 - 57.0, (i / 20) * 6.0 - 27.0 }, i + 1));
			FCar C = Car({ Fast ? -80.0 : 0.0, 0.0 }, 0.0, Fast ? 13.4 : 0.0);
			double Sum = 0.0, Worst = 0.0;
			int Thinks = 0, MostThinks = 0, Frames = Fast ? 600 : 600;
			for (int i = 0; i < Frames; ++i)
			{
				C.P = C.P + C.V * (1.0 / 60.0);
				if (C.P.X > 60.0) C.V = { -13.4, 0.0 };
				if (C.P.X < -80.0) C.V = { 13.4, 0.0 };
				if (Fast) C.Face = Unit(C.V);
				const auto T0 = std::chrono::steady_clock::now();
				B.Step(1.0 / 60.0, &C, 1);
				const double Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - T0).count();
				Sum += Ms; Worst = std::max(Worst, Ms);
				Thinks += B.GetStats().Thinks; MostThinks = std::max(MostThinks, B.GetStats().Thinks);
			}
			const double Rate = Thinks / (Frames / 60.0) / 200.0;
			Out.push_back({ Rate < 13.0 && MostThinks < 90, Say("200 beings, car %s: %.4f ms a frame, worst %.3f ms; %.1f thoughts a second each, at most %d in a frame",
				Fast ? "among them" : "parked", Sum / Frames, Worst, Rate, MostThinks) });
		}
		return Out;
	}

	inline std::vector<FCheck> SameAgain()
	{
		auto Run = [](uint32_t First)
		{
			FBrain B;
			std::vector<int> Ids;
			for (uint32_t i = 0; i < 40; ++i) Ids.push_back(B.Add(At(i % 4 ? EKind::Person : EKind::Cow, { i * 1.5, (i % 5) * 2.5 }, First + i)));
			B.Remove(Ids[7]);
			B.Add(At(EKind::Dog, { 4.0, -3.0 }, 99));
			FCar C = Car({ -60.0, 1.0 }, 0.0, 13.0);
			double Sum = 0.0;
			for (int i = 0; i < 900; ++i) { C.P = C.P + C.V * (1.0 / 60.0); B.Step(1.0 / 60.0, &C, 1); for (const int Id : Ids) Sum += B.Get(Id).P.X * (Id + 1) + B.Get(Id).P.Y + B.Get(Id).Yaw; }
			return Sum;
		};
		return { { Run(1) == Run(1) && Run(1) != Run(500), "the same seed does the same, another seed does not" } };
	}

	/** Feet hold the ground: what a stride covers is what the leg swing covers, near enough. */
	inline std::vector<FCheck> Legs()
	{
		const FShape S = Shape(EKind::Cow, 1.45);
		const FPoint Back = Bend({ 0.5, 0.1, 1.2 }, S, 1.0, 1.0, 0.0, 0.0), Foot = Bend({ 0.2, 0.15, 0.0 }, S, 0.0, 1.0, 0.0, 0.0), Still = Bend({ 0.2, 0.15, 0.0 }, S, 1.0, 0.0, 0.0, 0.0);
		double Lo = 1e9, Hi = -1e9, Low = 1e9;
		for (int i = 0; i < 64; ++i) { const FPoint P = Bend({ 0.2, 0.15, 0.0 }, S, 2.0 * Pi * i / 64.0, 1.0, 0.0, 0.0); Lo = std::min(Lo, P.X); Hi = std::max(Hi, P.X); Low = std::min(Low, P.Z); }
		// While a foot is down the body goes half a stride: that is what the foot swings back.
		std::string Slip;
		double Most = 0.0;
		for (const auto& [Kind, HeightM, RadiusM, Name] : { std::tuple{ EKind::Cow, 1.45, 1.2, "cow" }, std::tuple{ EKind::Dog, 0.45, 0.35, "beagle" }, std::tuple{ EKind::Dog, 0.9, 0.7, "shepherd" } })
		{
			FBrain B;
			FSpawn W = At(Kind, {}, 4, 30.0);
			W.RadiusM = RadiusM;
			const int Id = B.Add(W);
			FCar C = Car({ -5.0, 3.0 + 2.0 * RadiusM }, 0.0, 3.0);
			double Went = 0.0, Turns = 0.0, Was = 0.0;
			Vec P;
			Play(B, { Id }, { W }, C, 12.0, [&](FCar& K, double)
			{
				const FLook& L = B.Get(Id);
				if (K.P.X > 8.0) K.V = {};
				double D = L.StridePhase - Was;
				if (D < 0.0) D += 2.0 * Pi;
				if (L.Stride >= 1.0f && L.SpeedMps > 1.0f && L.SpeedMps < 1.4f && D < 1.0) { Went += Length(L.P - P); Turns += D / (2.0 * Pi); }
				Was = L.StridePhase; P = L.P;
			});
			const FShape F = Shape(Kind, HeightM);
			const double Swept = 2.0 * F.HipZ * std::sin(F.Swing), Body = Turns > 0.0 ? 0.5 * Went / Turns : 0.0;
			if (Turns > 0.0) Most = std::max(Most, std::fabs(1.0 - Swept / Body));
			Slip += Say("%s %.2f m for a foot's %.2f; ", Name, Body, Swept);
		}
		return { { Most < 0.15, "walking, half a stride: " + Slip }, { Back.X == 0.5 && Back.Z == 1.2 && Still.X == 0.2 && Still.Z == 0.0 && std::fabs(Foot.X - 0.2) > 0.05, "only the legs swing, and only in motion" },
			{ Hi - Lo > 0.4 && Hi - Lo < 0.8 && Low >= 0.0, Say("a cow's foot travels %.2f m and never goes below the ground (%.3f)", Hi - Lo, Low) } };
	}

	// ------------------------------------------------------------------ joined to the game

	/** A fence and a post cut the free ground, also for one that stands too near to them. */
	inline std::vector<FCheck> FenceAndPost()
	{
		int Over = 0, Past = 0, Lost = 0, Near = 0;
		FRoom R = FRoom::Bake({ 10.0, 5.0 }, 8.0, 0.5, [](Vec) { return true; });
		R.Cut({ -20.0, 7.0 }, { 40.0, 7.0 }, 0.3);
		R.Cut({ 13.0, 5.0 }, { 13.0, 5.0 }, 0.5);
		FRoom Close = FRoom::Bake({ 0.0, 0.0 }, 8.0, 0.5, [](Vec) { return true; });
		Close.Cut({ -20.0, 0.2 }, { 20.0, 0.2 }, 0.4);
		for (double X = -9.0; X <= 9.0; X += 0.05) for (double Y = -9.0; Y <= 9.0; Y += 0.05)
		{
			const Vec P{ 10.0 + X, 5.0 + Y };
			const bool bIn = R.Has(P);
			Over += bIn && P.Y > 6.75;
			Past += bIn && Length(P - Vec{ 13.0, 5.0 }) < 0.4;
			Lost += !bIn && Length(P - Vec{ 10.0, 5.0 }) < 7.5 && P.Y < 4.0 && P.X < 12.0;
			Near += Close.Has({ X, Y }) && Y > 0.1;
		}
		return { { Over == 0 && Past == 0, Say("cut by a fence and a post: %d points past the fence, %d at the post", Over, Past) },
			{ Lost == 0, Say("the open side stays open: %d points lost", Lost) },
			{ Near == 0 && Close.Has({ 0.0, -7.0 }), Say("0.2 m from a fence it may only go away from it: %d points past it", Near) } };
	}

	/** A car on the bridge overhead is nobody's business. */
	inline std::vector<FCheck> UnderTheBridge()
	{
		double Went = 0.0, Show = 1.0, WentLevel = 0.0;
		for (uint32_t Seed = 1; Seed <= 40; ++Seed)
			for (const bool bLevel : { false, true })
			{
				FBrain B;
				const FSpawn S = At(Seed & 1 ? EKind::Cow : EKind::Person, { 0.0, 0.0 }, Seed);
				const int Id = B.Add(S);
				FCar C = Car({ -60.0, 0.0 }, 0.0, 20.0);
				C.Z = bLevel ? 0.6 : 5.6;
				const FWatch W = Play(B, { Id }, { S }, C, 6.0, Straight);
				if (bLevel) WentLevel = std::max(WentLevel, W.WentM);
				else { Went = std::max(Went, W.WentM); Show = std::min(Show, W.LeastShow); }
			}
		return { { Went == 0.0 && Show == 1.0 && WentLevel > 1.0, Say("a car 5.6 m above: moved %.2f m, shown %.0f %%; on its level: up to %.1f m", Went, 100.0 * Show, WentLevel) } };
	}

	/** Somebody the game walks along a sidewalk: a car comes, the brain takes over, brings him back to his way, and he walks on. */
	inline std::vector<FCheck> Walker()
	{
		double Gap1 = 1e9, Jump = 0.0;
		int Taken = 0, Back = 0;
		for (uint32_t Seed = 1; Seed <= 60; ++Seed)
		{
			FBrain B;
			const auto Room = [](double X) { return FRoom::Bake({ std::round(X), 0.0 }, 5.0, 0.4, [](Vec) { return true; }); };
			double X = -10.0;
			FSpawn S = At(EKind::Person, { X, 0.0 }, Seed);
			S.Room = Room(X);
			const int Id = B.Add(S);
			FCar C = Car({ 60.0, -30.0 }, 0.0, 12.0); // comes across the way at 12 m/s, at where he will be
			const double Dt = 1.0 / 60.0, AtX = X + 1.2 * (30.0 / 12.0);
			C.P = { AtX, -30.0 };
			C.Face = { 0.0, 1.0 };
			C.V = C.Face * 12.0;
			bool bTook = false, bOn = false;
			Vec Was = B.Get(Id).P;
			for (double T = 0.0; T < 25.0; T += Dt)
			{
				if (B.IsFree(Id))
				{
					if (bTook && !bOn) { bOn = true; X = std::round(B.Get(Id).P.X); }
					X += 1.2 * Dt;
					B.Carry(Id, Room(X), { X, 0.0 }, 0.0, 0.0);
				}
				else bTook = true;
				C.P = C.P + C.V * Dt;
				B.Step(Dt, &C, 1);
				Gap1 = std::min(Gap1, Gap(C, B.Get(Id).P, S.RadiusM));
				Jump = std::max(Jump, Length(B.Get(Id).P - Was));
				Was = B.Get(Id).P;
			}
			Taken += bTook; Back += bOn;
		}
		return { { Gap1 > 0.0 && Taken == 60 && Back == 60, Say("a walker and a car across his way: least gap %.2f m, %d of 60 step off their way, %d walk on", Gap1, Taken, Back) },
			{ Jump < 0.25, Say("the largest step in one frame: %.2f m", Jump) } };
	}

	/** With a stop round it a cow does not fade, though the car stands against it. */
	inline std::vector<FCheck> Held()
	{
		FBrain B;
		FSpawn S = At(EKind::Cow, { 0.0, 0.0 }, 5);
		S.Room = FRoom();
		const int Id = B.Add(S);
		B.SetHeld(Id, true);
		FCar C = Car({ -10.0, 0.0 }, 0.0, 2.0);
		const FWatch W = Play(B, { Id }, { S }, C, 10.0, [](FCar& K, double) { if (K.P.X > -3.6) K.V = {}; });
		B.SetHeld(Id, false);
		C = Car({ -3.6, 0.0 }, 0.0, 2.0);
		const FWatch W2 = Play(B, { Id }, { S }, C, 1.0, Straight);
		return { { W.LeastShow == 1.0 && W2.LeastShow == 0.0, Say("boxed in with a stop: shown %.0f %%; without it: %.0f %%", 100.0 * W.LeastShow, 100.0 * W2.LeastShow) } };
	}

	// ------------------------------------------------------------------ ordinary driving scares nobody

	/** What people beside a street do while cars only follow it: how many run (from traffic: move at all). Way: 0 round a bend, 1 a stop at the end of the street, 2 a turn at a corner. */
	inline FWatch Street(int Way, bool bTraffic, double Speed, int& Ran, int& Ghosts)
	{
		FWatch All;
		Ran = Ghosts = 0;
		for (uint32_t Seed = 1; Seed <= 100; ++Seed)
		{
			// The car's middle is 1.8 m from the kerb and people stand 1.3 m behind it; the bend and the corner go left (+Y).
			const double R = Way == 0 ? 45.0 : 8.0, Off = 1.8 + 1.3;
			const double A = (Way == 0 ? 0.7 : 1.2) * Dice(Seed, 95);
			const Vec Stand = Way == 1 ? Vec{ 6.0, 6.0 * (Dice(Seed, 95) - 0.5) } : Vec{ (R + Off) * std::sin(A), R - (R + Off) * std::cos(A) };
			FBrain B;
			FSpawn S = At(EKind::Person, Stand, Seed);
			const int Id = B.Add(S);
			FCar C = Car({ -70.0, 0.0 }, 0.0, Speed);
			C.bTraffic = bTraffic;
			double Now = Speed, Yaw = 0.0;
			const FWatch W = Play(B, { Id }, { S }, C, Way == 0 ? 10.0 : 14.0, [&](FCar& K, double)
			{
				const double Dt = 1.0 / 60.0, Was = Now;
				const double End = Way == 1 ? -3.0 : 0.0, Want = Way == 0 ? Speed : Way == 1 ? 0.0 : 5.0;
				// 2.5 m/s2, an ordinary stop.
				if (Yaw == 0.0) { const double Left = std::max(End - K.P.X, 0.0); Now = std::min(Now, std::sqrt(Want * Want + 5.0 * Left)); if (Way == 1 && Now < 0.2) Now = 0.0; }
				K.SlowMps2 = std::max(0.0, (Was - Now) / Dt);
				K.YawRate = Way != 1 && K.P.X >= 0.0 && Yaw < 1.57 ? Now / R : 0.0;
				Yaw += K.YawRate * Dt;
				K.Face = Heading(Yaw);
				K.V = K.Face * Now;
			});
			All.LeastGapM = std::min(All.LeastGapM, W.LeastGapM);
			Ran += bTraffic ? W.WentM > 0.05 : W.Saw(EState::Clear) || W.Saw(EState::Slide);
			Ghosts += B.GetStats().Ghosts;
		}
		return All;
	}
	inline std::vector<FCheck> OrdinaryDriving()
	{
		std::vector<FCheck> Out;
		const char* N[] = { "round a bend", "a stop at the end of the street", "a turn at a corner" };
		for (int Way = 0; Way < 3; ++Way)
			for (const bool bTraffic : { true, false })
			{
				int Ran, Ghosts;
				const FWatch W = Street(Way, bTraffic, 11.2, Ran, Ghosts);
				Out.push_back({ W.LeastGapM > 0.0 && Ghosts == 0 && Ran <= (bTraffic ? 0 : 35), Say("%s, %s, 25 mph: %d of 100 run, least gap %.2f m, %d faded", N[Way], bTraffic ? "traffic" : "the player", Ran, W.LeastGapM, Ghosts) });
			}
		return Out;
	}

	/** 12 cars from a standing start past 70 people in a stand and 40 at a fence, then round the bend behind which some of them are. */
	inline std::vector<FCheck> RaceStart()
	{
		FBrain B;
		std::vector<int> Ids;
		std::vector<FSpawn> Who;
		for (uint32_t i = 0; i < 110; ++i)
		{
			const bool bStand = i < 70;
			// The fence is 12 m outside the edge of the bend (radius 80 m, middle at 200, 80).
			const double A = 0.9 * (i - 70.0) / 40.0;
			FSpawn S = At(EKind::Crowd, bStand ? Vec{ i * 1.1, -16.0 - (i % 4) * 0.8 } : Vec{ 200.0 + 98.5 * std::sin(A), 80.0 - 98.5 * std::cos(A) }, i + 1, 4.0);
			if (bStand) S.Room = FRoom{ S.Room.Home };
			S.bFenced = true;
			S.Z = bStand ? 1.0 + 0.4 * (i % 4) : 0.0;
			Who.push_back(S);
			Ids.push_back(B.Add(S));
		}
		std::vector<FCar> C;
		std::vector<double> Along;
		for (int k = 0; k < 12; ++k) { C.push_back(Car({}, 0.0, 0.0)); Along.push_back(80.0 - k * 8.0); }
		double Went = 0.0, Show = 1.0, Sum = 0.0, Worst = 0.0;
		int Cheer = 0, Most = 0, Frames = 0;
		for (double T = 0.0; T < 14.0; T += 1.0 / 60.0, ++Frames)
		{
			for (int k = 0; k < 12; ++k)
			{
				FCar& K = C[static_cast<size_t>(k)];
				double& S = Along[static_cast<size_t>(k)];
				const double V = T < 2.0 ? 0.0 : std::min(6.0 * (T - 2.0), 31.0), Was = Length(K.V), Off = k % 2 ? 3.5 : -3.5;
				S += V / 60.0;
				const double A = std::max(0.0, S - 200.0) / 80.0;
				K.Face = Heading(A);
				K.P = (S < 200.0 ? Vec{ S, 0.0 } : Vec{ 200.0 + 80.0 * std::sin(A), 80.0 - 80.0 * std::cos(A) }) + Vec{ -K.Face.Y, K.Face.X } * Off;
				K.V = K.Face * V;
				K.YawRate = S < 200.0 ? 0.0 : V / 80.0;
				K.SlowMps2 = std::max(0.0, (Was - V) * 60.0);
				K.Loud = 1.0;
			}
			const auto T0 = std::chrono::steady_clock::now();
			B.Step(1.0 / 60.0, C.data(), 12);
			const double Ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - T0).count();
			Sum += Ms; Worst = std::max(Worst, Ms);
			Cheer = 0;
			for (size_t i = 0; i < Ids.size(); ++i)
			{
				const FLook& L = B.Get(Ids[i]);
				Went = std::max(Went, Length(L.P - Who[i].Room.Home)); Show = std::min(Show, static_cast<double>(L.Show)); Cheer += L.State == EState::Cheer;
			}
			Most = std::max(Most, Cheer);
		}
		return { { Went == 0.0 && Show == 1.0 && Most >= 60, Say("12 cars start: %d of 110 cheer at once, nobody goes from the place (%.2f m), shown %.0f %%", Most, Went, 100.0 * Show) },
			{ true, Say("12 cars and 110 people: %.4f ms a frame, worst %.3f ms", Sum / Frames, Worst) } };
	}

	/** A car goes through the fence: then they do go. */
	inline std::vector<FCheck> ThroughTheFence()
	{
		double Least = 1e9;
		int Ghosts = 0;
		for (uint32_t Seed = 1; Seed <= 60; ++Seed)
		{
			FBrain B;
			FSpawn S = At(EKind::Crowd, { 0.0, 0.3 }, Seed, 4.0);
			S.bFenced = true;
			const int Id = B.Add(S);
			FCar C = Car({ -120.0, 0.0 }, 0.0, 35.0);
			Least = std::min(Least, Play(B, { Id }, { S }, C, 6.0, Straight).LeastGapM);
			Ghosts += B.GetStats().Ghosts;
		}
		return { { Least > 0.0, Say("80 mph through the fence: least gap %.2f m, %d of 60 faded", Least, Ghosts) } };
	}

	/** A busy downtown: 40 people on two sidewalks, 30 cars of the traffic, the player among them. */
	inline std::vector<FCheck> BusyStreet()
	{
		FBrain B;
		for (uint32_t i = 0; i < 200; ++i)
		{
			FSpawn S = At(EKind::Person, { (i / 2) * 1.6 - 80.0, i % 2 ? 7.0 : -7.0 }, i + 1);
			S.Room = FRoom::Bake(S.Room.Home, 4.0, 0.45, [](Vec P) { return std::fabs(P.Y) > 6.0 && std::fabs(P.Y) < 10.0; });
			B.Add(S);
		}
		std::vector<FCar> C;
		for (int k = 0; k < 31; ++k) { C.push_back(Car({ k * 11.0 - 170.0, k % 2 ? 1.8 : -1.8 }, k % 2 ? Pi : 0.0, k ? 9.0 : 12.0)); C.back().bTraffic = k > 0; }
		double Sum = 0.0;
		std::vector<double> All;
		for (int i = 0; i < 900; ++i)
		{
			for (int k = 0; k < 31; ++k)
			{
				FCar& K = C[static_cast<size_t>(k)];
				K.P = K.P + K.V * (1.0 / 60.0);
				// The player drives two wheels on the sidewalk for a while.
				if (k == 0) { const double Yaw = i == 300 ? -0.12 : i == 420 ? 0.12 : 0.0; if (i == 300 || i == 360 || i == 420 || i == 480) { K.Face = Heading(Yaw); K.V = K.Face * 12.0; } }
				if (std::fabs(K.P.X) > 175.0) K.P.X = K.P.X > 0.0 ? -174.0 : 174.0;
			}
			const auto T0 = std::chrono::steady_clock::now();
			B.Step(1.0 / 60.0, C.data(), 31);
			All.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - T0).count());
			Sum += All.back();
		}
		std::sort(All.begin(), All.end());
		return { { true, Say("200 people and 31 cars: %.4f ms a frame, 99 of 100 frames under %.3f ms, worst %.3f ms; %d slides, %d faded", Sum / 900.0, All[891], All[899], B.GetStats().Slides, B.GetStats().Ghosts) } };
	}

	inline const std::vector<FScene>& Scenes()
	{
		static const std::vector<FScene> S = {
			{ "CarStraightAtPerson", CarAtPerson }, { "CarStraightAtAnimal", CarAtAnimal }, { "LateSwerve", LateSwerve }, { "JumpClear", JumpClear }, { "BendReverseSlide", OddWays },
			{ "WallAndRoad", WallAndRoad }, { "NoWayOut", NoWayOut }, { "Pack", Pack }, { "OtherCar", OtherCar }, { "SlowFrames", SlowFrames },
			{ "StepBackAndSettle", StepBackAndSettle }, { "TrafficAndParkedLeftAlone", LeftAlone }, { "Looking", Looking }, { "CrowdCheers", Cheering }, { "PlaceTaken", PlaceTaken },
			{ "CowMovesOff", CowMovesOff }, { "FrozenStands", FrozenStands }, { "DeerRuns", DeerRuns }, { "HerdFollows", HerdFollows },
			{ "FarIsFree", FarIsFree }, { "Cost", Cost }, { "SameAgain", SameAgain }, { "Legs", Legs },
			{ "FenceAndPost", FenceAndPost }, { "UnderTheBridge", UnderTheBridge }, { "Walker", Walker }, { "Held", Held },
			{ "OrdinaryDriving", OrdinaryDriving }, { "RaceStart", RaceStart }, { "ThroughTheFence", ThroughTheFence }, { "BusyStreet", BusyStreet },
		};
		return S;
	}
}
