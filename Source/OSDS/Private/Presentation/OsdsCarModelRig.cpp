// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsCarModelRig.h"

#include "Dom/JsonObject.h"
#include "Dom/JsonValue.h"
#include "Internationalization/Regex.h"
#include "Misc/FileHelper.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Presentation/OsdsCarUpright.h"
#include "Presentation/OsdsGltfModel.h"
#include "Presentation/OsdsPresentationProfile.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "Vehicle/CarDefinition.h"

// The rig works in the Godot vehicle frame (X right, Y up, Z rearward,
// metres, right-handed) so it can follow godot-final:game/ModelRig.gd and the
// cars/rig-infra steering-wheel search step by step; Unreal axes are applied
// only when the parts are written out.

FOsdsRigInputs FOsdsRigInputs::FromCar(const FOsdsCarDefinition& Car)
{
	FOsdsRigInputs Inputs;
	Inputs.WheelbaseM = Car.WheelbaseM;
	Inputs.FrontTrackM = Car.FrontTrackM;
	Inputs.RearTrackM = Car.RearTrackM;
	Inputs.TireRadiusM = Car.TireFreeRadiusM();
	Inputs.TireWidthM = Car.TireSectionWidthM;
	Inputs.HubHeightM = Car.SuspensionMountHeightM - Car.StaticSuspensionLengthM;
	// driver_eye is stored in the Godot vehicle frame.
	Inputs.DriverEyeM = FVector(-Car.DriverEyeM.Z, Car.DriverEyeM.X, Car.DriverEyeM.Y);
	return Inputs;
}

int32 FOsdsRigPart::NumTriangles() const
{
	int32 Count = 0;
	for (const FOsdsRigSection& Section : Sections)
	{
		Count += Section.NumTriangles();
	}
	return Count;
}

FBox FOsdsRigPart::LocalBounds() const
{
	FBox Box(ForceInit);
	for (const FOsdsRigSection& Section : Sections)
	{
		for (const FVector3f& P : Section.Positions)
		{
			Box += FVector(P);
		}
	}
	return Box;
}

int64 FOsdsRiggedCar::NumTriangles() const
{
	int64 Count = Body.NumTriangles() + SteeringWheel.NumTriangles();
	for (int32 I = 0; I < 4; ++I)
	{
		Count += Wheels[I].NumTriangles() + Uprights[I].NumTriangles();
	}
	return Count;
}

TArray<FVector> OsdsCarModelRig::HeadLampCentresCm(const FOsdsRiggedCar& Car)
{
	// Lenses ahead of the front axle (white lenses behind the axles are reversing lamps).
	const double FrontAxleX = (Car.HubsCm[0].X + Car.HubsCm[1].X) * 0.5;
	// Fog and driving lamps in the bumper often share the head lamps' lens
	// material: keep the top lens band on each side (a head-lamp lens is under
	// about 22 cm tall; bumper lamps sit lower than that below its top).
	constexpr double LensBandCm = 22.0;
	TArray<FVector> Points;
	double TopZ[2] = {-UE_DOUBLE_BIG_NUMBER, -UE_DOUBLE_BIG_NUMBER};
	for (const FOsdsRigSection& Section : Car.Body.Sections)
	{
		if (Section.Role != EOsdsCarMaterialRole::LampFront) continue;
		for (const FVector3f& Local : Section.Positions)
		{
			const FVector P = Car.Body.PartToVehicle.TransformPosition(FVector(Local));
			if (P.X > FrontAxleX)
			{
				Points.Add(P);
				TopZ[P.Y < 0.0 ? 0 : 1] = FMath::Max(TopZ[P.Y < 0.0 ? 0 : 1], P.Z);
			}
		}
	}
	FBox Sides[2] = {FBox(ForceInit), FBox(ForceInit)};
	for (const FVector& P : Points)
	{
		const int32 Side = P.Y < 0.0 ? 0 : 1;
		if (P.Z > TopZ[Side] - LensBandCm)
		{
			Sides[Side] += P;
		}
	}
	TArray<FVector> Centres;
	if (!Sides[0].IsValid && !Sides[1].IsValid)
	{
		return Centres;
	}
	const FVector Left = Sides[0].IsValid ? Sides[0].GetCenter() : Sides[1].GetCenter() * FVector(1.0, -1.0, 1.0);
	const FVector Right = Sides[1].IsValid ? Sides[1].GetCenter() : Sides[0].GetCenter() * FVector(1.0, -1.0, 1.0);
	Centres.Add(Left);
	Centres.Add(Right);
	return Centres;
}

TArray<FVector4> OsdsCarModelRig::MirrorCentresCm(const FOsdsRiggedCar& Car)
{
	constexpr double CentrelineCm = 30.0;
	FBox Boxes[3] = {FBox(ForceInit), FBox(ForceInit), FBox(ForceInit)};
	for (const FOsdsRigSection& Section : Car.Body.Sections)
	{
		if (Section.Role != EOsdsCarMaterialRole::MirrorGlass) continue;
		for (const FVector3f& Local : Section.Positions)
		{
			const FVector P = Car.Body.PartToVehicle.TransformPosition(FVector(Local));
			Boxes[FMath::Abs(P.Y) < CentrelineCm ? 1 : (P.Y < 0.0 ? 0 : 2)] += P;
		}
	}
	TArray<FVector4> Centres;
	for (const FBox& Box : Boxes)
	{
		Centres.Add(Box.IsValid ? FVector4(Box.GetCenter(), 1.0) : FVector4(0.0, 0.0, 0.0, 0.0));
	}
	return Centres;
}

FOsdsWindscreen OsdsCarModelRig::WindscreenOf(const FOsdsRiggedCar& Car, const FVector& DriverEyeCm)
{
	FOsdsWindscreen Out;
	Out.FrontOfCm = DriverEyeCm.X + 5.0;
	Out.SillCm = DriverEyeCm.Z - 55.0;
	struct FFace { FVector A, B, C; double Area; };
	TArray<FFace> Faces;
	FVector Mean = FVector::ZeroVector;
	double Area = 0.0, InwardArea = 0.0;
	for (const FOsdsRigSection& Section : Car.Body.Sections)
	{
		if (Section.Role != EOsdsCarMaterialRole::Glass && Section.Role != EOsdsCarMaterialRole::GlassDark) continue;
		for (int32 I = 0; I + 2 < Section.Indices.Num(); I += 3)
		{
			FVector P[3], Authored = FVector::ZeroVector;
			for (int32 K = 0; K < 3; ++K)
			{
				const int32 V = static_cast<int32>(Section.Indices[I + K]);
				P[K] = Car.Body.PartToVehicle.TransformPosition(FVector(Section.Positions[V]));
				if (Section.Normals.IsValidIndex(V)) Authored += Car.Body.PartToVehicle.TransformVectorNoScale(FVector(Section.Normals[V]));
			}
			const FVector Middle = (P[0] + P[1] + P[2]) / 3.0;
			// Ahead of the eye by up to an arm and a half, between the sill and a hand over the eye.
			if (Middle.X < Out.FrontOfCm || Middle.X > DriverEyeCm.X + 190.0 || Middle.Z < Out.SillCm || Middle.Z > DriverEyeCm.Z + 45.0) continue;
			FVector Cross = (P[1] - P[0]) ^ (P[2] - P[0]);
			const double Twice = Cross.Size();
			if (Twice < 1e-6) continue;
			Cross /= Twice;
			if (Cross.X < 0.0) Cross = -Cross;
			// A raked pane faces forward and up; side windows and the roof do not.
			if (Cross.X < 0.25 || Cross.Z < 0.0 || FMath::Abs(Cross.Y) > 0.7) continue;
			Faces.Add({P[0], P[1], P[2], Twice * 0.5});
			Mean += Cross * (Twice * 0.5);
			Area += Twice * 0.5;
			if ((Authored | Cross) < 0.0) InwardArea += Twice * 0.5;
		}
	}
	if (Area <= 0.0) return Out;
	Out.Normal = FVector(Mean.X, 0.0, Mean.Z).GetSafeNormal();
	const FVector Rise(-Out.Normal.Z, 0.0, Out.Normal.X);
	double Low = 1e9, High = -1e9, Left = 1e9, Right = -1e9;
	FVector Lowest = FVector::ZeroVector;
	for (const FFace& Face : Faces)
	{
		for (const FVector& P : {Face.A, Face.B, Face.C})
		{
			const double Along = P | Rise;
			if (Along < Low) { Low = Along; Lowest = P; }
			High = FMath::Max(High, Along);
			Left = FMath::Min(Left, P.Y);
			Right = FMath::Max(Right, P.Y);
		}
	}
	Out.BaseCm = FVector(Lowest.X, (Left + Right) * 0.5, Lowest.Z);
	Out.WidthCm = Right - Left;
	Out.HeightCm = High - Low;
	Out.bTwoFaces = InwardArea > 0.25 * Area && InwardArea < 0.75 * Area;
	// Smaller than a hand and a half high or half a metre wide is a visor, not a windshield with wipers (estimate).
	Out.bValid = Out.WidthCm > 50.0 && Out.HeightCm > 20.0;
	return Out;
}

namespace OsdsRigPrivate
{
	// Destinations of a triangle.
	enum : int32
	{
		DestBody = 0,
		DestWheel0 = 1,   // 1..4
		DestUpright0 = 5, // 5..8
		DestSteering = 9,
		DestCount = 10
	};

	const TCHAR* WheelKeys[4] = {TEXT("wheel_fl"), TEXT("wheel_fr"), TEXT("wheel_rl"), TEXT("wheel_rr")};

	// godot-final:game/ModelRig.gd WHEEL_NAMES.
	const TArray<TArray<FString>>& WheelAliases()
	{
		static const TArray<TArray<FString>> Aliases = {
			{TEXT("front left wheel"), TEXT("front_left_wheel"), TEXT("wheel_fl"), TEXT("fl_wheel"), TEXT("wheel.fl"), TEXT("wheelfl"), TEXT("wheel_lf")},
			{TEXT("front right wheel"), TEXT("front_right_wheel"), TEXT("wheel_fr"), TEXT("fr_wheel"), TEXT("wheel.fr"), TEXT("wheelfr"), TEXT("wheel_rf")},
			{TEXT("rear left wheel"), TEXT("rear_left_wheel"), TEXT("wheel_rl"), TEXT("rl_wheel"), TEXT("wheel.rl"), TEXT("wheelrl"), TEXT("wheel_lr")},
			{TEXT("rear right wheel"), TEXT("rear_right_wheel"), TEXT("wheel_rr"), TEXT("rr_wheel"), TEXT("wheel.rr"), TEXT("wheelrr")},
		};
		return Aliases;
	}

	int32 NamedWheel(const FString& Label)
	{
		const TArray<TArray<FString>>& Aliases = WheelAliases();
		for (int32 W = 0; W < 4; ++W)
		{
			for (const FString& Alias : Aliases[W])
			{
				if (Label.Contains(Alias))
				{
					return W;
				}
			}
		}
		return INDEX_NONE;
	}

	struct FJob
	{
		int32 Primitive = INDEX_NONE;
		int32 MaterialIndex = INDEX_NONE;
		EOsdsCarMaterialRole Role = EOsdsCarMaterialRole::Authored;
		FString MaterialName;
		FString Label;
		int32 NamedWheel = INDEX_NONE;
		bool bMirrored = false;
		TArray<FVector> Pos;
		TArray<FVector> Nrm;
		TArray<FVector4> Tan;
		/** Triangle corner lists per destination. */
		TArray<uint32> Dest[DestCount];
	};

	struct FContext
	{
		const FOsdsGltfModel* Model = nullptr;
		const FOsdsCarPresentationProfile* Profile = nullptr;
		FOsdsRigInputs Inputs;
		TArray<FJob> Jobs;
		FOsdsRiggedCar* Out = nullptr;

		void Note(const FString& Line)
		{
			Out->Log.Add(Line);
		}
	};

	FString V3(const FVector& V)
	{
		return FString::Printf(TEXT("(%.3f, %.3f, %.3f)"), V.X, V.Y, V.Z);
	}

	/** A triangle of a job's destination list: job index and offset of its first corner. */
	struct FTriRef
	{
		int32 Job;
		int32 Offset;
	};

	struct FComponent
	{
		TArray<FTriRef> Tris;
		TArray<FVector> Points;
		bool bClipped = false;
		FVector Centroid = FVector::ZeroVector;
	};

	struct FUnionFind
	{
		TArray<int32> Parent;
		int32 Add() { return Parent.Add(Parent.Num()); }
		int32 Find(int32 I)
		{
			while (Parent[I] != I)
			{
				Parent[I] = Parent[Parent[I]];
				I = Parent[I];
			}
			return I;
		}
		void Union(int32 A, int32 B)
		{
			A = Find(A);
			B = Find(B);
			if (A != B)
			{
				Parent[FMath::Max(A, B)] = FMath::Min(A, B);
			}
		}
	};

	/**
	 * Connected parts of the given jobs' triangles in destination Source lying
	 * wholly in a region, with vertices welded by position at 0.5 mm so UV
	 * seams do not split a part. A part touched by a triangle that leaves the
	 * region is marked clipped (cars/rig-infra connected_parts).
	 */
	template <typename FInRegion>
	TArray<FComponent> ConnectedParts(FContext& Context, const TArray<int32>& Which, int32 Source, FInRegion&& InRegion)
	{
		TMap<FIntVector, int32> Weld;
		FUnionFind Sets;
		TArray<FVector> Positions;
		TArray<FTriRef> Tris;
		TArray<int32> TriFirstId;
		TSet<int32> Clipped;
		for (int32 J : Which)
		{
			FJob& Job = Context.Jobs[J];
			const TArray<uint32>& List = Job.Dest[Source];
			TMap<uint32, int32> Local;
			for (int32 K = 0; K + 2 < List.Num(); K += 3)
			{
				int32 Ids[3];
				int32 Outside = 0;
				for (int32 M = 0; M < 3; ++M)
				{
					const uint32 VI = List[K + M];
					int32* Found = Local.Find(VI);
					int32 Id;
					if (Found)
					{
						Id = *Found;
					}
					else
					{
						const FVector& W = Job.Pos[VI];
						if (InRegion(W))
						{
							const FIntVector Key(FMath::RoundToInt(W.X * 2000.0), FMath::RoundToInt(W.Y * 2000.0), FMath::RoundToInt(W.Z * 2000.0));
							if (int32* Existing = Weld.Find(Key))
							{
								Id = *Existing;
							}
							else
							{
								Id = Positions.Add(W);
								Sets.Add();
								Weld.Add(Key, Id);
							}
						}
						else
						{
							Id = -2;
						}
						Local.Add(VI, Id);
					}
					Ids[M] = Id;
					if (Id == -2)
					{
						++Outside;
					}
				}
				if (Outside == 3)
				{
					continue;
				}
				if (Outside > 0)
				{
					for (int32 Id : Ids)
					{
						if (Id >= 0) Clipped.Add(Id);
					}
					continue;
				}
				Tris.Add({J, K});
				TriFirstId.Add(Ids[0]);
				Sets.Union(Ids[0], Ids[1]);
				Sets.Union(Ids[0], Ids[2]);
			}
		}
		TMap<int32, int32> RootToComponent;
		TArray<FComponent> Components;
		for (int32 T = 0; T < Tris.Num(); ++T)
		{
			const int32 Root = Sets.Find(TriFirstId[T]);
			int32* Index = RootToComponent.Find(Root);
			if (!Index)
			{
				Index = &RootToComponent.Add(Root, Components.AddDefaulted());
			}
			Components[*Index].Tris.Add(Tris[T]);
		}
		for (int32 Id = 0; Id < Positions.Num(); ++Id)
		{
			if (const int32* Index = RootToComponent.Find(Sets.Find(Id)))
			{
				FComponent& Component = Components[*Index];
				Component.Points.Add(Positions[Id]);
				Component.Centroid += Positions[Id];
				if (Clipped.Contains(Id))
				{
					Component.bClipped = true;
				}
			}
		}
		for (FComponent& Component : Components)
		{
			if (Component.Points.Num() > 0)
			{
				Component.Centroid /= Component.Points.Num();
			}
		}
		return Components;
	}

	/** Move triangles out of Source, each to its own target, in one pass (offsets stay valid). */
	void MoveTrisTo(FContext& Context, const TArray<TPair<FTriRef, int32>>& Moves, int32 Source)
	{
		TMap<int32, TArray<int8>> Targets;
		for (const TPair<FTriRef, int32>& Move : Moves)
		{
			TArray<int8>& PerTri = Targets.FindOrAdd(Move.Key.Job);
			if (PerTri.Num() == 0)
			{
				PerTri.Init(int8(-1), Context.Jobs[Move.Key.Job].Dest[Source].Num() / 3);
			}
			PerTri[Move.Key.Offset / 3] = int8(Move.Value);
		}
		for (TPair<int32, TArray<int8>>& Pair : Targets)
		{
			FJob& Job = Context.Jobs[Pair.Key];
			TArray<uint32> Keep;
			Keep.Reserve(Job.Dest[Source].Num());
			const TArray<uint32> List = MoveTemp(Job.Dest[Source]);
			for (int32 T = 0; T * 3 + 2 < List.Num(); ++T)
			{
				TArray<uint32>& To = Pair.Value[T] >= 0 ? Job.Dest[Pair.Value[T]] : Keep;
				To.Append({List[T * 3], List[T * 3 + 1], List[T * 3 + 2]});
			}
			Job.Dest[Source] = MoveTemp(Keep);
		}
	}

	void MoveTris(FContext& Context, const TArray<FTriRef>& Tris, int32 Source, int32 Target)
	{
		TArray<TPair<FTriRef, int32>> Moves;
		Moves.Reserve(Tris.Num());
		for (const FTriRef& Tri : Tris)
		{
			Moves.Emplace(Tri, Target);
		}
		MoveTrisTo(Context, Moves, Source);
	}

	/** Eigenvector of the smallest eigenvalue of a symmetric 3x3 matrix (Jacobi). */
	FVector SmallestAxis(double A[3][3])
	{
		double V[3][3] = {{1, 0, 0}, {0, 1, 0}, {0, 0, 1}};
		for (int32 Sweep = 0; Sweep < 12; ++Sweep)
		{
			const int32 Pairs[3][2] = {{0, 1}, {0, 2}, {1, 2}};
			for (const auto& PQ : Pairs)
			{
				const int32 P = PQ[0], Q = PQ[1];
				if (FMath::Abs(A[P][Q]) < 1e-12) continue;
				const double Theta = (A[Q][Q] - A[P][P]) / (2.0 * A[P][Q]);
				const double T = Theta != 0.0 ? FMath::Sign(Theta) / (FMath::Abs(Theta) + FMath::Sqrt(Theta * Theta + 1.0)) : 1.0;
				const double C = 1.0 / FMath::Sqrt(T * T + 1.0), S = T * C;
				for (int32 K = 0; K < 3; ++K)
				{
					const double AKP = A[K][P], AKQ = A[K][Q];
					A[K][P] = C * AKP - S * AKQ;
					A[K][Q] = S * AKP + C * AKQ;
				}
				for (int32 K = 0; K < 3; ++K)
				{
					const double APK = A[P][K], AQK = A[Q][K];
					A[P][K] = C * APK - S * AQK;
					A[Q][K] = S * APK + C * AQK;
				}
				for (int32 K = 0; K < 3; ++K)
				{
					const double VKP = V[K][P], VKQ = V[K][Q];
					V[K][P] = C * VKP - S * VKQ;
					V[K][Q] = S * VKP + C * VKQ;
				}
			}
		}
		int32 I = 0;
		for (int32 K = 1; K < 3; ++K)
		{
			if (A[K][K] < A[I][I]) I = K;
		}
		return FVector(V[0][I], V[1][I], V[2][I]).GetSafeNormal();
	}

	struct FRing
	{
		bool bValid = false;
		FVector Centre = FVector::ZeroVector;
		FVector Normal = FVector::ZeroVector;
		double Radius = 0.0;
		double Quality = 0.0;
		FString Why;
	};

	constexpr double RimRadiusMin = 0.12;
	constexpr double RimRadiusMax = 0.24;

	/** cars/rig-infra ring_of: a flat closed ring of steering-wheel size facing fore/aft. */
	FRing RingOf(const TArray<FVector>& Pts)
	{
		FRing Ring;
		if (Pts.Num() < 12) { Ring.Why = TEXT("few points"); return Ring; }
		FVector C = FVector::ZeroVector;
		for (const FVector& P : Pts) C += P;
		C /= Pts.Num();
		double Cov[3][3] = {};
		for (const FVector& P : Pts)
		{
			const FVector D = P - C;
			for (int32 I = 0; I < 3; ++I)
				for (int32 J = 0; J < 3; ++J)
					Cov[I][J] += D[I] * D[J];
		}
		const FVector N = SmallestAxis(Cov);
		Ring.Centre = C;
		if (FMath::Abs(N.Z) < 0.55) { Ring.Why = FString::Printf(TEXT("plane normal %s does not face fore/aft"), *N.ToString()); return Ring; }
		TArray<double> Radii;
		double Axial = 0.0;
		for (const FVector& P : Pts)
		{
			const FVector D = P - C;
			const double A = D | N;
			Axial += A * A;
			Radii.Add((D - N * A).Size());
		}
		Radii.Sort();
		const double R = Radii.Num() > 20 ? Radii[FMath::Max(0, int32(Radii.Num() * 0.95) - 1)] : Radii.Last();
		if (R < RimRadiusMin || R > RimRadiusMax) { Ring.Why = FString::Printf(TEXT("radius %.3f"), R); return Ring; }
		if (FMath::Sqrt(Axial / Pts.Num()) > FMath::Max(0.045, 0.4 * R)) { Ring.Why = FString::Printf(TEXT("thick %.3f (radius %.3f)"), FMath::Sqrt(Axial / Pts.Num()), R); return Ring; }
		const FVector Up = (FVector(0, 1, 0) - N * (N | FVector(0, 1, 0))).GetSafeNormal();
		const FVector V = N ^ Up;
		double Edge[16] = {};
		TArray<int32> Sector;
		TArray<double> FlatR;
		Sector.SetNum(Pts.Num());
		FlatR.SetNum(Pts.Num());
		for (int32 I = 0; I < Pts.Num(); ++I)
		{
			const FVector D = Pts[I] - C;
			const FVector Flat = D - N * (D | N);
			Sector[I] = int32(FMath::FloorToDouble((FMath::Atan2(Flat | V, Flat | Up) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 16.0)) % 16;
			FlatR[I] = Flat.Size();
			Edge[Sector[I]] = FMath::Max(Edge[Sector[I]], FlatR[I]);
		}
		int32 Bins = 0, OnRim = 0;
		for (int32 B = 0; B < 16; ++B)
		{
			if (Edge[B] >= R * 0.6) ++Bins;
		}
		for (int32 I = 0; I < Pts.Num(); ++I)
		{
			if (Edge[Sector[I]] >= R * 0.6 && FlatR[I] >= Edge[Sector[I]] * 0.72) ++OnRim;
		}
		const double Share = double(OnRim) / Pts.Num();
		if (Share < (Bins == 16 ? 0.25 : 0.4) || Bins < 15) { Ring.Why = FString::Printf(TEXT("rim share %.2f over %d/16 sectors (radius %.3f)"), Share, Bins, R); return Ring; }
		Ring.bValid = true;
		Ring.Centre = C;
		Ring.Normal = N;
		Ring.Radius = R;
		Ring.Quality = Share * Bins / 16.0;
		return Ring;
	}

	/** +1 when the driver sits right of the centreline (right-hand drive), -1 when left (Godot frame, X right). */
	double DriverSide(const FVector& EyeGodot)
	{
		return EyeGodot.X > 0.0 ? 1.0 : -1.0;
	}

	FRing BestRing(const TArray<FComponent>& Parts, const FVector* Eye, TArray<FString>* Debug = nullptr)
	{
		FRing Best;
		double BestScore = 0.0;
		for (const FComponent& Part : Parts)
		{
			if (Part.Points.Num() < 24 || Part.bClipped) continue;
			const FRing R = RingOf(Part.Points);
			if (!R.bValid)
			{
				if (Debug && Part.Points.Num() > 200)
				{
					Debug->Add(FString::Printf(TEXT("  ring rejected at %s (%d points): %s"), *Part.Centroid.ToString(), Part.Points.Num(), *R.Why));
				}
				continue;
			}
			// On the driver's side of the centreline (the eye's side: left-hand or right-hand drive) and in front of him.
			if (Eye && (R.Centre.X * DriverSide(*Eye) < 0.08 || FMath::Abs(R.Centre.X - Eye->X) > 0.45)) continue;
			const double Score = R.Quality * FMath::Pow(double(Part.Points.Num()), 0.25);
			if (Score > BestScore)
			{
				BestScore = Score;
				Best = R;
			}
		}
		return Best;
	}

	/**
	 * A rim modelled in several pieces (split at the spokes): fit a circle to
	 * every flat, arc-shaped piece facing fore/aft, group pieces that share a
	 * centre and radius, and accept a group that closes at least 13/16 of the
	 * circle.
	 */
	FRing RingFromArcs(const TArray<FComponent>& Parts, const FVector& Eye, TArray<FString>* Debug = nullptr)
	{
		struct FArcFit { FVector Centre; FVector Normal; double Radius; uint32 Sectors; int32 Points; };
		TArray<FArcFit> Fits;
		for (const FComponent& Part : Parts)
		{
			if (Part.bClipped || Part.Points.Num() < 24) continue;
			double Cov[3][3] = {};
			for (const FVector& P : Part.Points)
			{
				const FVector D = P - Part.Centroid;
				for (int32 I = 0; I < 3; ++I)
					for (int32 J = 0; J < 3; ++J)
						Cov[I][J] += D[I] * D[J];
			}
			const FVector N = SmallestAxis(Cov);
			if (Debug && Part.Points.Num() > 100)
			{
				Debug->Add(FString::Printf(TEXT("  arc candidate at %s (%d points), normal %s"), *Part.Centroid.ToString(), Part.Points.Num(), *N.ToString()));
			}
			if (FMath::Abs(N.Z) < 0.55) continue;
			const FVector U = (FVector(0, 1, 0) - N * (N | FVector(0, 1, 0))).GetSafeNormal();
			const FVector V = N ^ U;
			// Kasa circle fit in the plane: u^2 + v^2 + D u + E v + F = 0.
			double M[3][3] = {}, B[3] = {};
			double Axial = 0.0;
			for (const FVector& P : Part.Points)
			{
				const FVector D = P - Part.Centroid;
				const double X = D | U, Y = D | V, Z = -(X * X + Y * Y);
				const double Row[3] = {X, Y, 1.0};
				for (int32 I = 0; I < 3; ++I)
				{
					for (int32 J = 0; J < 3; ++J) M[I][J] += Row[I] * Row[J];
					B[I] += Row[I] * Z;
				}
				Axial += FMath::Square(D | N);
			}
			if (FMath::Sqrt(Axial / Part.Points.Num()) > 0.03) continue;
			const FMatrix44d Mat(FVector(M[0][0], M[0][1], M[0][2]), FVector(M[1][0], M[1][1], M[1][2]), FVector(M[2][0], M[2][1], M[2][2]), FVector::ZeroVector);
			if (FMath::Abs(Mat.Determinant()) < 1e-12) continue;
			const FVector Sol = Mat.Inverse().TransformVector(FVector(B[0], B[1], B[2]));
			const double Cu = -Sol.X * 0.5, Cv = -Sol.Y * 0.5;
			const double R2 = Cu * Cu + Cv * Cv - Sol.Z;
			if (R2 <= 0.0) continue;
			const double Radius = FMath::Sqrt(R2);
			if (Radius < RimRadiusMin || Radius > RimRadiusMax) continue;
			const FVector Centre = Part.Centroid + U * Cu + V * Cv;
			uint32 Sectors = 0;
			bool bArc = true;
			for (const FVector& P : Part.Points)
			{
				const FVector D = P - Centre;
				const FVector Flat = D - N * (D | N);
				if (FMath::Abs(Flat.Size() - Radius) > 0.03) { bArc = false; break; }
				Sectors |= 1u << (int32(FMath::FloorToDouble((FMath::Atan2(Flat | V, Flat | U) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 16.0)) & 15);
			}
			if (Debug) Debug->Add(FString::Printf(TEXT("    circle centre %s radius %.3f, %s, %d sectors"), *Centre.ToString(), Radius, bArc ? TEXT("arc") : TEXT("not an arc"), FMath::CountBits(Sectors)));
			if (bArc) Fits.Add({Centre, N.Z < 0 ? -N : N, Radius, Sectors, Part.Points.Num()});
		}
		FRing Best;
		for (int32 I = 0; I < Fits.Num(); ++I)
		{
			uint32 Union = 0;
			FVector Centre = FVector::ZeroVector, Normal = FVector::ZeroVector;
			double Radius = 0.0, Weight = 0.0;
			for (const FArcFit& Other : Fits)
			{
				if ((Other.Centre - Fits[I].Centre).Size() < 0.04 && FMath::Abs(Other.Radius - Fits[I].Radius) < 0.02 && (Other.Normal | Fits[I].Normal) > 0.9)
				{
					Union |= Other.Sectors;
					Centre += Other.Centre * Other.Points;
					Normal += Other.Normal * Other.Points;
					Radius += Other.Radius * Other.Points;
					Weight += Other.Points;
				}
			}
			if (FMath::CountBits(Union) < 13 || Weight <= 0.0) continue;
			Centre /= Weight;
			if (Centre.X * DriverSide(Eye) < 0.08 || FMath::Abs(Centre.X - Eye.X) > 0.45) continue;
			if (!Best.bValid || Radius / Weight > Best.Radius)
			{
				Best.bValid = true;
				Best.Centre = Centre;
				Best.Normal = Normal.GetSafeNormal();
				Best.Radius = Radius / Weight;
				Best.Quality = FMath::CountBits(Union) / 16.0;
			}
		}
		return Best;
	}

	bool ReadManifestFlip(const FString& ModelPath, TOptional<bool>& OutFlip)
	{
		// data/art/traffic/manifest.json: the traffic lineup's checked front-facing flag.
		const FString ModelDir = FPaths::GetPath(ModelPath);
		const FString Manifest = FPaths::Combine(FPaths::GetPath(ModelDir), TEXT("manifest.json"));
		FString Text;
		if (!FFileHelper::LoadFileToString(Text, *Manifest)) return false;
		TSharedPtr<FJsonObject> Root;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid()) return false;
		const TArray<TSharedPtr<FJsonValue>>* Models = nullptr;
		if (!Root->TryGetArrayField(TEXT("models"), Models) || !Models) return false;
		const FString Id = FPaths::GetCleanFilename(ModelDir);
		for (const TSharedPtr<FJsonValue>& Value : *Models)
		{
			const TSharedPtr<FJsonObject> Entry = Value->AsObject();
			FString EntryId;
			bool bFlip = false;
			if (Entry.IsValid() && Entry->TryGetStringField(TEXT("id"), EntryId) && EntryId == Id && Entry->TryGetBoolField(TEXT("flip"), bFlip))
			{
				OutFlip = bFlip;
				return true;
			}
		}
		return false;
	}

	/**
	 * A tyre's circle from the model's own outline: the lowest points along the car at one wheel, from the contact
	 * outwards, lie on the tyre. Least squares (Kasa). False when they do not make a tyre near the guessed radius.
	 */
	bool FitTyre(const FContext& Context, bool bLongX, double GroundY, double Along0, double Across0, double HalfAcross, double GuessR,
		double& OutAlong, double& OutRadius)
	{
		constexpr int32 Bins = 33;
		const double Reach = GuessR * 1.2, BinSize = 2.0 * Reach / Bins;
		FVector2D Low[Bins];
		bool bHas[Bins] = {};
		for (const FJob& Job : Context.Jobs)
		{
			for (const FVector& P : Job.Pos)
			{
				const double Along = (bLongX ? P.X : P.Z) - Along0, Across = (bLongX ? P.Z : P.X) - Across0;
				if (FMath::Abs(Across) > HalfAcross * 1.01 || FMath::Abs(Along) >= Reach) continue;
				const int32 B = FMath::Clamp(FMath::FloorToInt((Along + Reach) / BinSize), 0, Bins - 1);
				if (!bHas[B] || P.Y - GroundY < Low[B].Y) { Low[B] = FVector2D(Along, P.Y - GroundY); bHas[B] = true; }
			}
		}
		// Up both sides from the contact, while the outline rises and stays low on the tyre.
		TArray<FVector2D> Arc;
		for (const int32 Step : { 1, -1 })
		{
			double Last = 0.0, TwoBefore = 0.0, Steepest = 0.0;
			for (int32 B = Bins / 2 + (Step > 0 ? 0 : -1); B >= 0 && B < Bins; B += Step)
			{
				if (!bHas[B]) continue;
				// Right over the contact of a simple wheel there may be no tread vertex, only its hub's.
				if (Low[B].Y > GuessR * 0.5 && Last < GuessR * 0.1) continue;
				if (Low[B].Y > GuessR * 0.5 || Low[B].Y < Last - GuessR * 0.04) break;
				// A circle only gets steeper: where the outline flattens, a low body's floor begins (as OsdsCarUpright).
				const double Rise = Low[B].Y - TwoBefore;
				if (Steepest > GuessR * 0.05 && Rise < Steepest * 0.5) { Arc.Pop(); break; }
				Steepest = FMath::Max(Steepest, Rise);
				TwoBefore = Last;
				Last = FMath::Max(Last, Low[B].Y);
				Arc.Add(Low[B]);
			}
		}
		if (Arc.Num() < 5) return false;
		double M[3][3] = {}, B[3] = {};
		for (const FVector2D& P : Arc)
		{
			const double Row[3] = { P.X, P.Y, 1.0 }, Z = -(P.X * P.X + P.Y * P.Y);
			for (int32 I = 0; I < 3; ++I)
			{
				for (int32 J = 0; J < 3; ++J) M[I][J] += Row[I] * Row[J];
				B[I] += Row[I] * Z;
			}
		}
		const FMatrix44d Mat(FVector(M[0][0], M[0][1], M[0][2]), FVector(M[1][0], M[1][1], M[1][2]), FVector(M[2][0], M[2][1], M[2][2]), FVector::ZeroVector);
		if (FMath::Abs(Mat.Determinant()) < 1e-18) return false;
		const FVector Sol = Mat.Inverse().TransformVector(FVector(B[0], B[1], B[2]));
		const double Cu = -Sol.X * 0.5, Cv = -Sol.Y * 0.5, R2 = Cu * Cu + Cv * Cv - Sol.Z;
		if (R2 <= 0.0) return false;
		const double R = FMath::Sqrt(R2);
		if (R < GuessR * 0.7 || R > GuessR * 1.45 || FMath::Abs(Cu) > GuessR * 0.4 || FMath::Abs(Cv - R) > GuessR * 0.15) return false;
		OutAlong = Along0 + Cu;
		OutRadius = R;
		return true;
	}

	FString SurfaceLabel(const FOsdsGltfModel& Model, const FOsdsGltfPrimitive& Primitive)
	{
		FString Label = Primitive.OwnerLabel;
		if (Model.Materials.IsValidIndex(Primitive.MaterialIndex))
		{
			const FOsdsGltfMaterial& M = Model.Materials[Primitive.MaterialIndex];
			Label += TEXT(" ") + M.Name;
			for (int32 Image : {M.BaseColorImage, M.EmissiveImage, M.NormalImage})
			{
				if (Model.ImageFiles.IsValidIndex(Image))
				{
					Label += TEXT(" ") + FPaths::GetCleanFilename(Model.ImageFiles[Image]);
				}
			}
		}
		return Label;
	}
}

bool OsdsCarModelRig::Build(const FOsdsGltfModel& Model, const FOsdsCarPresentationProfile& Profile,
	const FOsdsRigInputs& Inputs, FOsdsRiggedCar& OutCar, FString& OutError)
{
	using namespace OsdsRigPrivate;
	OutCar = FOsdsRiggedCar();
	FContext Context;
	Context.Model = &Model;
	Context.Profile = &Profile;
	Context.Inputs = Inputs;
	Context.Out = &OutCar;

	// Step timings (seconds), noted at the end: which step of a heavy model costs the time.
	double StepStart = FPlatformTime::Seconds();
	FString StepTimes;
	auto StepDone = [&StepStart, &StepTimes](const TCHAR* Step) { const double Now = FPlatformTime::Seconds(); StepTimes += FString::Printf(TEXT(" %s %.2f"), Step, Now - StepStart); StepStart = Now; };
	// 1. Every primitive in root space (glTF: +Y up after the exporter's root turn).
	Context.Jobs.Reserve(Model.Primitives.Num());
	for (int32 P = 0; P < Model.Primitives.Num(); ++P)
	{
		const FOsdsGltfPrimitive& Primitive = Model.Primitives[P];
		FJob& Job = Context.Jobs.AddDefaulted_GetRef();
		Job.Primitive = P;
		Job.MaterialIndex = Primitive.MaterialIndex;
		Job.MaterialName = Model.Materials.IsValidIndex(Primitive.MaterialIndex) ? Model.Materials[Primitive.MaterialIndex].Name : FString();
		Job.Label = SurfaceLabel(Model, Primitive);
		Job.Role = Profile.RoleFor(Job.MaterialName, Primitive.OwnerLabel);
		Job.NamedWheel = NamedWheel(Primitive.OwnerLabel);
		const FMatrix& M = Primitive.NodeToRoot;
		Job.bMirrored = M.Determinant() < 0.0;
		const FMatrix NormalMatrix = M.Inverse().GetTransposed();
		Job.Pos.SetNumUninitialized(Primitive.Positions.Num());
		for (int32 I = 0; I < Primitive.Positions.Num(); ++I)
		{
			Job.Pos[I] = M.TransformPosition(FVector(Primitive.Positions[I]));
			// A broken file: one endless position leaves no size, no middle and no scale to work with.
			if (Job.Pos[I].ContainsNaN()) { OutError = TEXT("the model has a position that is not a finite number"); return false; }
		}
		Job.Nrm.SetNumUninitialized(Primitive.Normals.Num());
		for (int32 I = 0; I < Primitive.Normals.Num(); ++I)
		{
			Job.Nrm[I] = NormalMatrix.TransformVector(FVector(Primitive.Normals[I])).GetSafeNormal();
		}
		Job.Tan.SetNumUninitialized(Primitive.Tangents.Num());
		for (int32 I = 0; I < Primitive.Tangents.Num(); ++I)
		{
			const FVector4f& T = Primitive.Tangents[I];
			const FVector Dir = M.TransformVector(FVector(T.X, T.Y, T.Z)).GetSafeNormal();
			Job.Tan[I] = FVector4(Dir, T.W * (Job.bMirrored ? -1.0 : 1.0));
		}
		Job.Dest[DestBody] = Primitive.Indices;
	}

	auto ApplyBasis = [&Context](const FMatrix& Basis)
	{
		const FMatrix NormalBasis = Basis.Inverse().GetTransposed();
		for (FJob& Job : Context.Jobs)
		{
			for (FVector& P : Job.Pos) P = Basis.TransformPosition(P);
			for (FVector& N : Job.Nrm) N = NormalBasis.TransformVector(N).GetSafeNormal();
			for (FVector4& T : Job.Tan)
			{
				const FVector D = Basis.TransformVector(FVector(T.X, T.Y, T.Z)).GetSafeNormal();
				T = FVector4(D, T.W);
			}
		}
	};
	auto Bounds = [&Context]()
	{
		FBox Box(ForceInit);
		for (const FJob& Job : Context.Jobs)
			for (const FVector& P : Job.Pos) Box += P;
		return Box;
	};

	StepDone(TEXT("before-2"));
	// 2. Upright: the side the profile names, else the one the wheels stand on (OsdsCarUpright).
	{
		OsdsCarUpright::FChoice Choice;
		if (Profile.Up.IsSet())
		{
			Choice = { Profile.Up.GetValue(), TEXT("set in the presentation profile") };
		}
		else
		{
			TArray<OsdsCarUpright::FPart> Surfaces;
			for (const FJob& Job : Context.Jobs)
			{
				Surfaces.Add({ Job.Pos, Job.Dest[DestBody], Job.NamedWheel, Job.Role == EOsdsCarMaterialRole::Tyre });
			}
			Choice = OsdsCarUpright::Choose(Surfaces);
		}
		OutCar.Up = Choice.Up;
		Context.Note(FString::Printf(TEXT("upright: %s is up (%s)"), OsdsCarUpright::ToString(Choice.Up), Choice.Evidence));
		if (Choice.Up != OsdsCarUpright::ESide::PlusY)
		{
			ApplyBasis(FRotationMatrix::Make(OsdsCarUpright::TurnFor(Choice.Up)));
		}
	}

	StepDone(TEXT("before-3"));
	// 3. Root-space bounds and the long axis.
	const FBox RootBox = Bounds();
	const FVector Lo = RootBox.Min, Hi = RootBox.Max, Size = RootBox.GetSize();
	const bool bLongX = Size.X > Size.Z;
	Context.Note(FString::Printf(TEXT("bounds %s..%s size %s, long axis %s, %lld triangles"), *V3(Lo), *V3(Hi), *V3(Size),
		bLongX ? TEXT("X") : TEXT("Z"), Model.NumTriangles()));

	StepDone(TEXT("before-4"));
	// 4. Wheel centres, by name or by the ground contacts.
	FVector Centres[4];
	bool bNamed = false;
	// A wheel's middle is its tyre's: the brake, its hose and its duct sit inboard, and with them in the box the
	// pivots of our own cars stood up to 6.5 cm inside their tyres (every one of the four has a tyre, or none is asked).
	bool bNamedTyres = false;
	{
		FBox ByName[4] = {FBox(ForceInit), FBox(ForceInit), FBox(ForceInit), FBox(ForceInit)};
		FBox NamedTyre[4] = {FBox(ForceInit), FBox(ForceInit), FBox(ForceInit), FBox(ForceInit)};
		int32 NamedCount = 0, TyreCount = 0;
		for (const FJob& Job : Context.Jobs)
		{
			if (Job.NamedWheel == INDEX_NONE) continue;
			for (const FVector& P : Job.Pos)
			{
				ByName[Job.NamedWheel] += P;
				if (Job.Role == EOsdsCarMaterialRole::Tyre) NamedTyre[Job.NamedWheel] += P;
			}
		}
		for (int32 W = 0; W < 4; ++W)
		{
			NamedCount += ByName[W].IsValid ? 1 : 0;
			TyreCount += NamedTyre[W].IsValid ? 1 : 0;
		}
		bNamed = NamedCount == 4;
		bNamedTyres = TyreCount == 4;
		if (bNamed)
		{
			for (int32 W = 0; W < 4; ++W) Centres[W] = (bNamedTyres ? NamedTyre[W] : ByName[W]).GetCenter();
		}
	}
	double TyreRadiusModel = 0.0;
	// Welded wheels (Profile.bCutWheels): each tyre's own radius and half width, model units, and the pivot its
	// triangles turn about before they are moved to the car's hub.
	const bool bCut = Profile.bCutWheels && !bNamed;
	double CutRadius[4] = {}, CutHalf[4] = {}, CutScale[4] = { 1.0, 1.0, 1.0, 1.0 };
	FVector CutFrom[4] = {};
	if (!bNamed)
	{
		// ModelRig.gd contact_wheels: the four lowest patches give the axles and track.
		const double Length = bLongX ? Size.X : Size.Z;
		const double GuessR = Inputs.TireRadiusM / (Inputs.WheelbaseM / (Length * 0.58));
		const double Band = Lo.Y + GuessR * 0.12;
		FVector Mid = RootBox.GetCenter();
		FVector Sum[4] = {FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector, FVector::ZeroVector};
		int32 Count[4] = {};
		FBox Contact[4] = {FBox(ForceInit), FBox(ForceInit), FBox(ForceInit), FBox(ForceInit)};
		auto FindContacts = [&]()
		{
			for (int32 G = 0; G < 4; ++G) { Sum[G] = FVector::ZeroVector; Contact[G] = FBox(ForceInit); Count[G] = 0; }
			for (const FJob& Job : Context.Jobs)
			{
				for (const FVector& W : Job.Pos)
				{
					if (W.Y > Band) continue;
					const double Along = bLongX ? W.X - Mid.X : W.Z - Mid.Z;
					const double Across = bLongX ? W.Z - Mid.Z : W.X - Mid.X;
					const int32 G = (Along < 0 ? 0 : 2) + (Across < 0 ? 0 : 1); // n-, n+, p-, p+
					Sum[G] += W;
					Contact[G] += W;
					++Count[G];
				}
			}
			return Count[0] > 0 && Count[1] > 0 && Count[2] > 0 && Count[3] > 0;
		};
		if (!FindContacts())
		{
			// A long tail or forks in front put both axles in one half: part them about the middle of what touches the ground.
			FBox Ground(ForceInit);
			for (const FBox& Each : Contact) Ground += Each;
			Mid = Ground.GetCenter();
			FindContacts();
		}
		for (int32 G = 0; G < 4; ++G)
		{
			if (Count[G] == 0)
			{
				OutError = TEXT("could not find four wheels: a ground-contact quadrant is empty");
				return false;
			}
			Sum[G] /= Count[G];
		}
		const double WB = ((Sum[0] + Sum[1]) * 0.5 - (Sum[2] + Sum[3]) * 0.5).Size();
		TyreRadiusModel = Inputs.TireRadiusM * WB / Inputs.WheelbaseM;
		for (int32 G = 0; G < 4; ++G) Sum[G].Y = Lo.Y + TyreRadiusModel;
		Context.Note(FString::Printf(TEXT("contact patches: %d %d %d %d points, provisional tyre radius %.4f units"),
			Count[0], Count[1], Count[2], Count[3], TyreRadiusModel));
		// Provisional names: front at the positive end (relabelled below).
		Centres[0] = Sum[2];
		Centres[1] = Sum[3];
		Centres[2] = Sum[0];
		Centres[3] = Sum[1];
		// A motorbike or bicycle: its two tyres, each parted down the middle, are not a left and a right wheel. A
		// three-wheeler has one real pair and stays. Share of the wheelbase: a bike's tyre is under 0.15, a bus is 0.3 (estimate).
		const double WidestTrack = bLongX ? FMath::Max(FMath::Abs(Centres[1].Z - Centres[0].Z), FMath::Abs(Centres[3].Z - Centres[2].Z))
			: FMath::Max(FMath::Abs(Centres[1].X - Centres[0].X), FMath::Abs(Centres[3].X - Centres[2].X));
		if (WidestTrack < 0.18 * WB)
		{
			OutError = TEXT("could not find four wheels: both axles have one wheel in the middle");
			return false;
		}

		if (bCut)
		{
			int32 Fitted = 0;
			const int32 ContactOf[4] = { 2, 3, 0, 1 };
			for (int32 W = 0; W < 4; ++W)
			{
				const FVector E = Contact[ContactOf[W]].GetExtent(), C = Contact[ContactOf[W]].GetCenter();
				// A patch longer than a tyre is a stand or a floor under the car, or a body that lies on the ground.
				if ((bLongX ? E.X : E.Z) > TyreRadiusModel)
				{
					OutError = TEXT("could not find four wheels: something flat is under the car");
					return false;
				}
				// The tread's middle and half width, kept to a tyre's range against its radius (estimate).
				double& Across = bLongX ? Centres[W].Z : Centres[W].X;
				Across = bLongX ? C.Z : C.X;
				CutHalf[W] = FMath::Clamp(bLongX ? E.Z : E.X, TyreRadiusModel * 0.22, TyreRadiusModel * 0.55);
				CutRadius[W] = TyreRadiusModel;
				double& Along = bLongX ? Centres[W].X : Centres[W].Z;
				double FitAlong = 0.0, FitR = 0.0;
				// The first guess is the chosen car's tyre; a bus has smaller ones for its length, a forklift or a lifted 4x4 larger.
				for (const double Guess : { 1.0, 0.65, 1.55 })
				{
					if (!FitTyre(Context, bLongX, Lo.Y, Along, Across, CutHalf[W], TyreRadiusModel * Guess, FitAlong, FitR)) continue;
					Along = FitAlong;
					CutRadius[W] = FitR;
					++Fitted;
					break;
				}
				Centres[W].Y = Lo.Y + CutRadius[W];
			}
			Context.Note(FString::Printf(TEXT("welded wheels: %d of 4 tyres measured from the outline, radii %.4f %.4f %.4f %.4f units"),
				Fitted, CutRadius[0], CutRadius[1], CutRadius[2], CutRadius[3]));
		}

		// Refinement (new): the tyre surfaces, when a material says tyre, give
		// the true hub centre and radius instead of the spec's radius.
		FBox TyreBox[4] = {FBox(ForceInit), FBox(ForceInit), FBox(ForceInit), FBox(ForceInit)};
		const double Reach = TyreRadiusModel * 1.6;
		for (const FJob& Job : Context.Jobs)
		{
			if (Job.Role != EOsdsCarMaterialRole::Tyre) continue;
			for (const FVector& P : Job.Pos)
			{
				for (int32 W = 0; W < 4; ++W)
				{
					const FVector D = P - Centres[W];
					if (FMath::Abs(D.X) < Reach && FMath::Abs(D.Z) < Reach && FMath::Abs(D.Y) < Reach)
					{
						TyreBox[W] += P;
						break;
					}
				}
			}
		}
		int32 Refined = 0;
		double RadiusSum = 0.0;
		for (int32 W = 0; W < 4; ++W)
		{
			if (!TyreBox[W].IsValid) continue;
			const FVector E = TyreBox[W].GetExtent();
			const double Along = bLongX ? E.X : E.Z;
			if (Along < TyreRadiusModel * 0.6 || E.Y < TyreRadiusModel * 0.6) continue;
			Centres[W] = TyreBox[W].GetCenter();
			RadiusSum += FMath::Max(Along, E.Y);
			++Refined;
		}
		if (Refined == 4)
		{
			TyreRadiusModel = RadiusSum / 4.0;
			Context.Note(FString::Printf(TEXT("hubs refined from the tyre surfaces: tyre radius %.4f units"), TyreRadiusModel));
		}
	}
	else
	{
		double Sum = 0.0;
		for (const FJob& Job : Context.Jobs)
		{
			// Named wheels: the tyre (or whole wheel) height gives the radius.
			if (Job.NamedWheel == INDEX_NONE || (bNamedTyres && Job.Role != EOsdsCarMaterialRole::Tyre)) continue;
			for (const FVector& P : Job.Pos) Sum = FMath::Max(Sum, P.Y - Centres[Job.NamedWheel].Y);
		}
		TyreRadiusModel = Sum;
	}

	const FVector AxleFront = (Centres[0] + Centres[1]) * 0.5;
	const FVector AxleRear = (Centres[2] + Centres[3]) * 0.5;
	const double WheelbaseModel = (AxleFront - AxleRear).Size();
	const double S = Inputs.WheelbaseM / FMath::Max(WheelbaseModel, 1e-6);
	OutCar.bNamedWheels = bNamed;
	OutCar.ScaleMetresPerUnit = S;
	Context.Note(FString::Printf(TEXT("%s wheels, model wheelbase %.4f units, scale %.5f m/unit"),
		bNamed ? TEXT("named") : TEXT("geometric"), WheelbaseModel, S));

	StepDone(TEXT("before-5"));
	// 5. Frame: forward from the rear axle to the front.
	const FVector MidAxles = (AxleFront + AxleRear) * 0.5;
	FVector Fwd = AxleFront - AxleRear;
	Fwd.Y = 0.0;
	Fwd.Normalize();
	if (Profile.bFlip.IsSet() || bNamed)
	{
		if (Profile.bFlip.Get(false)) Fwd = -Fwd;
	}
	else
	{
		TOptional<bool> ManifestFlip;
		if (ReadManifestFlip(OsdsPresentationProfiles::ModelFullPath(Profile.ModelPath), ManifestFlip) && ManifestFlip.IsSet())
		{
			// cars/rig-infra: geometric wheels put the front at the positive
			// end of the long axis; turn when the manifest's front is the negative end.
			const bool bFrontPositive = bLongX ? !ManifestFlip.GetValue() : ManifestFlip.GetValue();
			if (!bFrontPositive) Fwd = -Fwd;
			Context.Note(FString::Printf(TEXT("front from the manifest: %s end of %s"), bFrontPositive ? TEXT("positive") : TEXT("negative"), bLongX ? TEXT("X") : TEXT("Z")));
		}
	}
	// Evidence check (new): rear lamps sit behind the axle midpoint. When the
	// model's lamp surfaces say the other end is the back, trust the lamps
	// over the manifest; an explicit profile flip or named wheels still win.
	if (!Profile.bFlip.IsSet() && !bNamed)
	{
		double Along = 0.0;
		int32 Count = 0;
		for (const FJob& Job : Context.Jobs)
		{
			if (Job.Role != EOsdsCarMaterialRole::LampRear) continue;
			for (const FVector& P : Job.Pos)
			{
				Along += (P - MidAxles) | Fwd;
				++Count;
			}
		}
		if (Count > 0 && Along / Count > 0.0)
		{
			Fwd = -Fwd;
			Context.Note(FString::Printf(TEXT("rear lamps (%d vertices) sit at the front end: model turned round"), Count));
		}
	}
	const FVector Up(0, 1, 0);
	const FVector Right = (Fwd ^ Up).GetSafeNormal(); // right-handed cross: vehicle +X
	// Welded wheels are brought to the car's own tyre radius, so the body stands on the car's tyres.
	const double CentreY = bCut ? Lo.Y + Inputs.TireRadiusM / S : (Centres[0].Y + Centres[1].Y + Centres[2].Y + Centres[3].Y) * 0.25;
	const FVector OriginModel(MidAxles.X, CentreY, MidAxles.Z);
	const double HubY = Inputs.HubHeightM;
	auto ToVehicle = [&](const FVector& V)
	{
		const FVector D = V - OriginModel;
		return FVector((Right | D) * S, (Up | D) * S + HubY, (-(Fwd | D)) * S);
	};
	for (FJob& Job : Context.Jobs)
	{
		for (FVector& P : Job.Pos) P = ToVehicle(P);
		for (FVector& N : Job.Nrm) N = FVector(Right | N, Up | N, -(Fwd | N)).GetSafeNormal();
		for (FVector4& T : Job.Tan)
		{
			const FVector D(T.X, T.Y, T.Z);
			T = FVector4(FVector(Right | D, Up | D, -(Fwd | D)).GetSafeNormal(), T.W);
		}
	}
	FVector Hub[4];
	for (int32 W = 0; W < 4; ++W) Hub[W] = ToVehicle(Centres[W]);
	// Dials (Godot frame, metres, until step 10): the profile places them in the vehicle frame,
	// as it does a steering-wheel rim; the lateral fit below scales them with the model.
	TArray<FOsdsRiggedCar::FDial> DialsG;
	for (int32 D = 0; D < Profile.Dials.Num(); ++D)
	{
		const FOsdsDialSpec& Spec = Profile.Dials[D];
		FOsdsRiggedCar::FDial& Dial = DialsG.AddDefaulted_GetRef();
		Dial.Spec = D;
		Dial.Normal = Spec.Normal.GetSafeNormal();
		Dial.CentreCm = Spec.Centre + Dial.Normal * Spec.Offset;
		Dial.Up = (Up - Dial.Normal * (Up | Dial.Normal)).GetSafeNormal();
		Dial.RadiusCm = Spec.Radius;
		Context.Note(FString::Printf(TEXT("dial %s: centre %s, facing %s, radius %.3f m"), *Spec.Quantity, *V3(Dial.CentreCm), *V3(Dial.Normal), Dial.RadiusCm));
	}	if (!bNamed || Profile.bRelabelWheels)
	{
		// Left/right and front/rear as the vehicle sees them.
		FVector Relabelled[4];
		double NewRadius[4] = {}, NewHalf[4] = {};
		bool bSeen[4] = {};
		for (int32 W = 0; W < 4; ++W)
		{
			const int32 Key = (Hub[W].Z < 0 ? 0 : 2) + (Hub[W].X < 0 ? 0 : 1);
			Relabelled[Key] = Hub[W];
			NewRadius[Key] = CutRadius[W];
			NewHalf[Key] = CutHalf[W];
			bSeen[Key] = true;
		}
		if (bSeen[0] && bSeen[1] && bSeen[2] && bSeen[3])
		{
			for (int32 W = 0; W < 4; ++W)
			{
				Hub[W] = Relabelled[W];
				CutRadius[W] = NewRadius[W];
				CutHalf[W] = NewHalf[W];
			}
		}
		if (bNamed)
		{
			for (FJob& Job : Context.Jobs)
			{
				if (Job.NamedWheel == INDEX_NONE || Job.Pos.Num() == 0) continue;
				FVector C = FVector::ZeroVector;
				for (const FVector& P : Job.Pos) C += P;
				C /= Job.Pos.Num();
				Job.NamedWheel = (C.Z < 0 ? 0 : 2) + (C.X < 0 ? 0 : 1);
			}
		}
	}
	// Lateral fit (new): many downloads are a few per cent too wide or narrow
	// for their published track. Scale across the car so the mean model track
	// equals the car's, within +-10 % (a bigger miss means a wrong model).
	{
		const double ModelTrack = (FMath::Abs(Hub[1].X - Hub[0].X) + FMath::Abs(Hub[3].X - Hub[2].X)) * 0.5;
		const double CarTrack = (Inputs.FrontTrackM + Inputs.RearTrackM) * 0.5;
		const double Lateral = ModelTrack > 0.1 ? CarTrack / ModelTrack : 1.0;
		if (Profile.bFitTrack && FMath::Abs(Lateral - 1.0) > 0.015 && FMath::Abs(Lateral - 1.0) < 0.10)
		{
			for (FJob& Job : Context.Jobs)
			{
				for (FVector& P : Job.Pos) P.X *= Lateral;
				for (FVector& N : Job.Nrm) N = FVector(N.X / Lateral, N.Y, N.Z).GetSafeNormal();
				for (FVector4& T : Job.Tan) T = FVector4(FVector(T.X * Lateral, T.Y, T.Z).GetSafeNormal(), T.W);
			}
			for (int32 W = 0; W < 4; ++W) Hub[W].X *= Lateral;
			for (FOsdsRiggedCar::FDial& Dial : DialsG) Dial.CentreCm.X *= Lateral;
			OutCar.LateralScale = Lateral;
			Context.Note(FString::Printf(TEXT("lateral fit: model track %.3f m against the car's %.3f m, scaled across by %.4f"), ModelTrack, CarTrack, Lateral));
		}
	}
	const double TyreRadiusM = TyreRadiusModel * S;
	OutCar.ModelTyreRadiusM = TyreRadiusM;
	OutCar.ModelFrontTrackM = FMath::Abs(Hub[1].X - Hub[0].X);
	OutCar.ModelRearTrackM = FMath::Abs(Hub[3].X - Hub[2].X);
	Context.Note(FString::Printf(TEXT("hubs (Godot frame, m): fl %s fr %s rl %s rr %s"), *V3(Hub[0]), *V3(Hub[1]), *V3(Hub[2]), *V3(Hub[3])));
	Context.Note(FString::Printf(TEXT("model vs car: tyre radius %.3f m (car %.3f), front track %.3f m (car %.3f), rear track %.3f m (car %.3f)"),
		TyreRadiusM, Inputs.TireRadiusM, OutCar.ModelFrontTrackM, Inputs.FrontTrackM, OutCar.ModelRearTrackM, Inputs.RearTrackM));

	StepDone(TEXT("before-6"));
	// 6. Hidden surfaces: badges, logos and helpers by name or role.
	TOptional<FRegexPattern> ExtraHide;
	if (!Profile.HidePattern.IsEmpty())
	{
		ExtraHide.Emplace(Profile.HidePattern, ERegexPatternFlags::CaseInsensitive);
	}
	for (FJob& Job : Context.Jobs)
	{
		bool bHide = Job.Role == EOsdsCarMaterialRole::Hidden || OsdsCarMaterialRoles::IsBadgeLabel(Job.Label);
		if (!bHide && ExtraHide.IsSet())
		{
			FRegexMatcher Matcher(ExtraHide.GetValue(), Job.Label);
			bHide = Matcher.FindNext();
		}
		if (bHide)
		{
			OutCar.HiddenSurfaces++;
			OutCar.BadgeTrianglesRemoved += Job.Dest[DestBody].Num() / 3;
			Job.Dest[DestBody].Reset();
			Job.Role = EOsdsCarMaterialRole::Hidden;
		}
	}

	StepDone(TEXT("before-7"));
	// 7. Wheels. Named: whole parts. Geometric: connected parts wholly inside a
	// tyre cylinder (radius + 4 %, within a tyre width of the hub plane); a part
	// that reaches outside (suspension arm, arch liner) stays on the body.
	const double CylinderR = FMath::Max(TyreRadiusM, Inputs.TireRadiusM * 0.85) * 1.04;
	const double HalfWidth = Inputs.TireWidthM * 0.75;
	auto WheelOf = [&](const FVector& P) -> int32
	{
		for (int32 W = 0; W < 4; ++W)
		{
			const FVector D = P - Hub[W];
			if (FMath::Abs(D.X) <= HalfWidth && FMath::Sqrt(D.Y * D.Y + D.Z * D.Z) <= CylinderR) return W;
		}
		return INDEX_NONE;
	};
	int32 MovedToWheels = 0, MovedToUprights = 0;
	TArray<int32> GeometricJobs;
	for (int32 J = 0; J < Context.Jobs.Num(); ++J)
	{
		FJob& Job = Context.Jobs[J];
		if (Job.Dest[DestBody].Num() == 0) continue;
		if (bNamed)
		{
			if (Job.NamedWheel != INDEX_NONE)
			{
				// What holds the caliper stands still with it: parts named for it (a race car's upright and duct), and
				// brake parts that are not round the axle (hose, pads, bolts: the middle over 5 cm off it, estimate).
				bool bUpright = Job.Role == EOsdsCarMaterialRole::BrakeCaliper || Job.Label.Contains(TEXT("caliper"));
				if (!bUpright && Job.Label.Contains(TEXT("brake")))
				{
					const FVector Off = FBox(Job.Pos).GetCenter() - Hub[Job.NamedWheel];
					bUpright = FMath::Sqrt(Off.Y * Off.Y + Off.Z * Off.Z) > 0.05;
				}
				Job.Dest[(bUpright ? DestUpright0 : DestWheel0) + Job.NamedWheel] = MoveTemp(Job.Dest[DestBody]);
				Job.Dest[DestBody].Reset();
			}
			else if (Job.Role == EOsdsCarMaterialRole::BrakeCaliper || Job.Label.Contains(TEXT("caliper")))
			{
				// Separately named calipers follow the nearest hub.
				FVector C = FVector::ZeroVector;
				for (const FVector& P : Job.Pos) C += P;
				C /= FMath::Max(1, Job.Pos.Num());
				int32 Nearest = 0;
				for (int32 W = 1; W < 4; ++W)
				{
					if ((C - Hub[W]).SizeSquared() < (C - Hub[Nearest]).SizeSquared()) Nearest = W;
				}
				if ((C - Hub[Nearest]).Size() < TyreRadiusM * 1.2)
				{
					Job.Dest[DestUpright0 + Nearest] = MoveTemp(Job.Dest[DestBody]);
					Job.Dest[DestBody].Reset();
				}
			}
			continue;
		}
		// Only jobs with a vertex near a hub can contribute.
		bool bNear = false;
		for (const FVector& P : Job.Pos)
		{
			if (WheelOf(P) != INDEX_NONE)
			{
				bNear = true;
				break;
			}
		}
		if (bNear) GeometricJobs.Add(J);
	}
	if (bCut)
	{
		for (int32 W = 0; W < 4; ++W)
		{
			// The tyre's bulge and the rim's lip stand a little outside the tread (estimate).
			const double R = CutRadius[W] * S * 1.03, Half = CutHalf[W] * S * OutCar.LateralScale * 1.15 + 0.01;
			auto Inside = [&](const FVector& P)
			{
				const FVector D = P - Hub[W];
				return FMath::Abs(D.X) <= Half && D.Y * D.Y + D.Z * D.Z <= R * R;
			};
			for (FJob& Job : Context.Jobs)
			{
				TArray<uint32>& From = Job.Dest[DestBody];
				TArray<uint32>& To = Job.Dest[DestWheel0 + W];
				int32 Kept = 0;
				for (int32 K = 0; K + 2 < From.Num(); K += 3)
				{
					const uint32 T[3] = { From[K], From[K + 1], From[K + 2] };
					const int32 Corners = (Inside(Job.Pos[T[0]]) ? 1 : 0) + (Inside(Job.Pos[T[1]]) ? 1 : 0) + (Inside(Job.Pos[T[2]]) ? 1 : 0);
					if (Corners == 3 || (Corners == 2 && Inside((Job.Pos[T[0]] + Job.Pos[T[1]] + Job.Pos[T[2]]) / 3.0)))
					{
						To.Append(T, 3);
						++MovedToWheels;
					}
					else
					{
						for (int32 I = 0; I < 3; ++I) From[Kept++] = T[I];
					}
				}
				From.SetNum(Kept);
			}
			CutFrom[W] = Hub[W];
			CutScale[W] = FMath::Clamp(Inputs.TireRadiusM / FMath::Max(CutRadius[W] * S, 1e-3), 0.6, 1.6);
			Hub[W].Y = HubY;
		}
		Context.Note(FString::Printf(TEXT("welded wheels: %d triangles cut out, scaled %.3f %.3f %.3f %.3f to the car's tyre"),
			MovedToWheels, CutScale[0], CutScale[1], CutScale[2], CutScale[3]));
	}
	else if (!bNamed && GeometricJobs.Num() > 0)
	{
		const TArray<FComponent> Parts = ConnectedParts(Context, GeometricJobs, DestBody, [&](const FVector& P) { return WheelOf(P) != INDEX_NONE; });
		TArray<FTriRef> ToWheel[4], ToUpright[4], HubEmblems;
		int32 ClippedParts = 0;
		for (const FComponent& Part : Parts)
		{
			if (Part.bClipped || Part.Points.Num() == 0)
			{
				ClippedParts += Part.bClipped ? 1 : 0;
				continue;
			}
			const int32 W = WheelOf(Part.Points[0]);
			bool bSame = W != INDEX_NONE;
			for (const FVector& P : Part.Points)
			{
				if (WheelOf(P) != W)
				{
					bSame = false;
					break;
				}
			}
			if (!bSame) continue;
			// Spinning or not: a caliper (by role) or any other off-axis part
			// sitting inboard of the wheel's centre plane does not turn with
			// the wheel. Lug nuts and valves sit outboard and do.
			const EOsdsCarMaterialRole Role = Context.Jobs[Part.Tris[0].Job].Role;
			const FVector D = Part.Centroid - Hub[W];
			const double Radial = FMath::Sqrt(D.Y * D.Y + D.Z * D.Z);
			double Extent = 0.0;
			for (const FVector& P : Part.Points) Extent = FMath::Max(Extent, (P - Part.Centroid).Size());
			const double Outboard = D.X * FMath::Sign(Hub[W].X);
			const bool bSymmetricRole = Role == EOsdsCarMaterialRole::Tyre || Role == EOsdsCarMaterialRole::WheelAlloy || Role == EOsdsCarMaterialRole::BrakeDisc;
			const bool bUpright = Role == EOsdsCarMaterialRole::BrakeCaliper ||
				(!bSymmetricRole && Radial > 0.04 && Radial > 0.5 * Extent && Outboard < 0.01 && Extent > 0.03);
			// A maker's emblem on the centre cap: a small part of another material
			// sitting on the axle at the outer face.
			const bool bEmblem = Profile.bAutoBadges && !bSymmetricRole && Radial < 0.02 && Extent < 0.035 && Outboard > 0.02;
			if (bEmblem)
			{
				HubEmblems.Append(Part.Tris);
				continue;
			}
			(bUpright ? ToUpright[W] : ToWheel[W]).Append(Part.Tris);
		}
		TArray<TPair<FTriRef, int32>> Moves;
		for (int32 W = 0; W < 4; ++W)
		{
			MovedToWheels += ToWheel[W].Num();
			MovedToUprights += ToUpright[W].Num();
			for (const FTriRef& Tri : ToWheel[W]) Moves.Emplace(Tri, DestWheel0 + W);
			for (const FTriRef& Tri : ToUpright[W]) Moves.Emplace(Tri, DestUpright0 + W);
		}
		for (const FTriRef& Tri : HubEmblems) Moves.Emplace(Tri, DestSteering); // a bin, emptied below
		MoveTrisTo(Context, Moves, DestBody);
		for (FJob& Job : Context.Jobs) Job.Dest[DestSteering].Reset();
		OutCar.BadgeTrianglesRemoved += HubEmblems.Num();
		Context.Note(FString::Printf(TEXT("wheel cut: %d connected parts near the hubs (%d reach outside and stay), %d triangles spin, %d steer without spinning, %d centre-cap emblem triangles removed"),
			Parts.Num(), ClippedParts, MovedToWheels, MovedToUprights, HubEmblems.Num()));
	}

	StepDone(TEXT("before-7b"));
	// 7b. Emblems (new, general): makers put their badge on the centreline of
	// the nose and tail. A small, thin, detached part there (not paint, glass
	// or a lamp) is a badge; a part that is joined to anything bigger stays.
	if (Profile.bAutoBadges)
	{
		FBox BodyBox(ForceInit);
		TArray<int32> Candidates;
		for (int32 J = 0; J < Context.Jobs.Num(); ++J)
		{
			const FJob& Job = Context.Jobs[J];
			for (uint32 VI : Job.Dest[DestBody]) BodyBox += Job.Pos[VI];
			using R = EOsdsCarMaterialRole;
			const bool bSkip = Job.Role == R::Paint || Job.Role == R::Glass || Job.Role == R::GlassDark || Job.Role == R::LampFront ||
				Job.Role == R::LampRear || Job.Role == R::LampAmber || Job.Role == R::Tyre || Job.Role == R::MirrorGlass;
			if (!bSkip && Job.Dest[DestBody].Num() > 0) Candidates.Add(J);
		}
		const double Length = BodyBox.GetSize().Z;
		const double FrontLimit = BodyBox.Min.Z + Length * 0.13, RearLimit = BodyBox.Max.Z - Length * 0.13;
		const TArray<FComponent> Parts = ConnectedParts(Context, Candidates, DestBody, [&](const FVector& P)
		{
			return FMath::Abs(P.X) < 0.16 && (P.Z < FrontLimit || P.Z > RearLimit) && P.Y > HubY - 0.1;
		});
		TArray<FTriRef> Gone;
		int32 Emblems = 0;
		for (const FComponent& Part : Parts)
		{
			if (Part.bClipped || Part.Points.Num() < 8) continue;
			FBox Box(ForceInit);
			for (const FVector& P : Part.Points) Box += P;
			const FVector PartSize = Box.GetSize();
			const double Largest = FMath::Max3(PartSize.X, PartSize.Y, PartSize.Z);
			double Cov[3][3] = {};
			for (const FVector& P : Part.Points)
			{
				const FVector D = P - Part.Centroid;
				for (int32 I = 0; I < 3; ++I)
					for (int32 J = 0; J < 3; ++J)
						Cov[I][J] += D[I] * D[J];
			}
			const FVector Thin = SmallestAxis(Cov);
			double ThinLo = TNumericLimits<double>::Max(), ThinHi = TNumericLimits<double>::Lowest();
			for (const FVector& P : Part.Points)
			{
				const double A = (P - Part.Centroid) | Thin;
				ThinLo = FMath::Min(ThinLo, A);
				ThinHi = FMath::Max(ThinHi, A);
			}
			const double Thinnest = ThinHi - ThinLo;
			if (FMath::Abs(Part.Centroid.X) < 0.05 && Largest < 0.14 && Largest > 0.015 && Thinnest < 0.025)
			{
				Gone.Append(Part.Tris);
				++Emblems;
				Context.Note(FString::Printf(TEXT("emblem removed: '%s' part %s, %.0f x %.0f x %.0f mm"), *Context.Jobs[Part.Tris[0].Job].MaterialName,
					*V3(GodotToUnrealCm(Part.Centroid) / 100.0), PartSize.Z * 1000.0, PartSize.X * 1000.0, PartSize.Y * 1000.0));
			}
		}
		MoveTris(Context, Gone, DestBody, DestSteering);
		for (FJob& Job : Context.Jobs) Job.Dest[DestSteering].Reset();
		OutCar.BadgeTrianglesRemoved += Gone.Num();
	}

	StepDone(TEXT("before-8"));
	// 8. Badge areas from the profile (boxes in the Unreal vehicle frame, metres).
	for (const FOsdsBadgeArea& Area : Profile.BadgeAreas)
	{
		TArray<int32> Which;
		for (int32 J = 0; J < Context.Jobs.Num(); ++J)
		{
			if (!Area.Material.IsEmpty() && Context.Jobs[J].MaterialName != Area.Material) continue;
			if (Context.Jobs[J].Dest[DestBody].Num() > 0) Which.Add(J);
		}
		int32 Removed = 0;
		if (!Area.bHasBox)
		{
			for (int32 J : Which)
			{
				Removed += Context.Jobs[J].Dest[DestBody].Num() / 3;
				Context.Jobs[J].Dest[DestBody].Reset();
			}
		}
		else
		{
			const FVector A = UnrealMToGodot(Area.Box.Min), B = UnrealMToGodot(Area.Box.Max);
			const FBox Box(A.ComponentMin(B), A.ComponentMax(B));
			const TArray<FComponent> Parts = ConnectedParts(Context, Which, DestBody, [&Box](const FVector& P) { return Box.IsInsideOrOn(P); });
			TArray<FTriRef> Gone;
			for (const FComponent& Part : Parts)
			{
				if (!Part.bClipped) Gone.Append(Part.Tris);
			}
			Removed = Gone.Num();
			// "Destination" 9 is reused as a bin here, then emptied.
			MoveTris(Context, Gone, DestBody, DestSteering);
			for (int32 J : Which) Context.Jobs[J].Dest[DestSteering].Reset();
		}
		OutCar.BadgeTrianglesRemoved += Removed;
		Context.Note(FString::Printf(TEXT("badge '%s': %d triangles removed"), *Area.Note, Removed));
	}

	StepDone(TEXT("before-8a"));
	// 8a. A dial's own needle, when the model welds it into the dash: the parts of the named material
	// lying wholly inside the dial that reach its hub. Numerals, ticks and captions stand off the hub
	// and stay; the turning needle mesh takes the needle's place.
	for (const FOsdsRiggedCar::FDial& Dial : DialsG)
	{
		if (!Profile.Dials.IsValidIndex(Dial.Spec) || Profile.Dials[Dial.Spec].HideModelNeedle.IsEmpty()) continue;
		const FOsdsDialSpec& Spec = Profile.Dials[Dial.Spec];
		TArray<int32> Which;
		for (int32 J = 0; J < Context.Jobs.Num(); ++J)
		{
			if (Context.Jobs[J].MaterialName == Spec.HideModelNeedle && Context.Jobs[J].Dest[DestBody].Num() > 0) Which.Add(J);
		}
		// The dial's centre sits Offset off the face, toward the driver.
		const FVector DialHub = Dial.CentreCm;
		const double Reach = 1.15 * Dial.RadiusCm + Spec.Offset;
		const double Root = 0.15 * Dial.RadiusCm + Spec.Offset + 0.002;
		const TArray<FComponent> Parts = ConnectedParts(Context, Which, DestBody, [&DialHub, Reach](const FVector& P) { return FVector::Dist(P, DialHub) <= Reach; });
		TArray<FTriRef> Gone;
		for (const FComponent& Part : Parts)
		{
			if (Part.bClipped) continue;
			double Nearest = TNumericLimits<double>::Max();
			for (const FVector& P : Part.Points) Nearest = FMath::Min(Nearest, FVector::Dist(P, DialHub));
			if (Nearest <= Root) Gone.Append(Part.Tris);
		}
		MoveTris(Context, Gone, DestBody, DestSteering);
		for (int32 J : Which) Context.Jobs[J].Dest[DestSteering].Reset();
		Context.Note(FString::Printf(TEXT("dial %s: the model's own needle, %d triangles removed"), *Spec.Quantity, Gone.Num()));
	}

	StepDone(TEXT("before-8b"));
	// 8b. Surfaces that change role: their triangles move to a copy of the
	// author material with the new role, so they get their own instance.
	auto GiveRole = [&Context, &Model, &OutCar](const TArray<FTriRef>& Taken, EOsdsCarMaterialRole Role)
	{
		// The steering destination is empty until step 9: use it as the hand-over bin.
		MoveTris(Context, Taken, DestBody, DestSteering);
		const int32 JobCount = Context.Jobs.Num();
		for (int32 J = 0; J < JobCount; ++J)
		{
			if (Context.Jobs[J].Dest[DestSteering].Num() == 0) continue;
			const int32 Source = Context.Jobs[J].MaterialIndex;
			int32 Extra = INDEX_NONE;
			for (int32 E = 0; E < OutCar.ExtraMaterials.Num(); ++E)
			{
				if (OutCar.ExtraMaterials[E].Source == Source && OutCar.ExtraMaterials[E].Role == Role) Extra = Model.Materials.Num() + E;
			}
			if (Extra == INDEX_NONE)
			{
				Extra = Model.Materials.Num() + OutCar.ExtraMaterials.Num();
				OutCar.ExtraMaterials.Add({Source, Role});
			}
			FJob Copy = Context.Jobs[J];
			for (TArray<uint32>& List : Copy.Dest) List.Reset();
			Copy.Dest[DestBody] = MoveTemp(Context.Jobs[J].Dest[DestSteering]);
			Context.Jobs[J].Dest[DestSteering].Reset();
			Copy.MaterialIndex = Extra;
			Copy.Role = Role;
			Copy.MaterialName += FString(TEXT("#")) + OsdsCarMaterialRoles::ToString(Role);
			Context.Jobs.Add(MoveTemp(Copy));
		}
	};

	// Role areas from the profile: parts of an atlas material that are really
	// another surface (a tail-lamp lens) take that role and can light.
	for (const FOsdsRoleArea& Area : Profile.RoleAreas)
	{
		TArray<int32> Which;
		for (int32 J = 0; J < Context.Jobs.Num(); ++J)
		{
			if (!Area.Material.IsEmpty() && Context.Jobs[J].MaterialName != Area.Material) continue;
			if (Context.Jobs[J].Role == EOsdsCarMaterialRole::Hidden) continue;
			if (Context.Jobs[J].Dest[DestBody].Num() > 0) Which.Add(J);
		}
		const FVector A = UnrealMToGodot(Area.Box.Min), B = UnrealMToGodot(Area.Box.Max);
		const FBox Box(A.ComponentMin(B), A.ComponentMax(B));
		const TArray<FComponent> Parts = ConnectedParts(Context, Which, DestBody, [&Box](const FVector& P) { return Box.IsInsideOrOn(P); });
		TArray<FTriRef> Taken;
		int32 TakenParts = 0;
		for (const FComponent& Part : Parts)
		{
			if (Part.bClipped) continue;
			Taken.Append(Part.Tris);
			++TakenParts;
			if (FParse::Param(FCommandLine::Get(), TEXT("OsdsRigDebug")))
			{
				FBox PartBox(ForceInit);
				for (const FVector& P : Part.Points) PartBox += GodotToUnrealCm(P) / 100.0;
				Context.Note(FString::Printf(TEXT("  role area part %s..%s, %d triangles"), *V3(PartBox.Min), *V3(PartBox.Max), Part.Tris.Num()));
			}
		}
		GiveRole(Taken, Area.Role);
		Context.Note(FString::Printf(TEXT("role area '%s': %d parts, %d triangles -> %s"), *Area.Note, TakenParts, Taken.Num(),
			OsdsCarMaterialRoles::ToString(Area.Role)));
	}

	// White lenses behind the axles are reversing (and plate) lamps, not head
	// lamps: they stay clear glass instead of lighting with the head lamps.
	{
		TArray<FTriRef> Reverse;
		for (int32 J = 0; J < Context.Jobs.Num(); ++J)
		{
			const FJob& Job = Context.Jobs[J];
			if (Job.Role != EOsdsCarMaterialRole::LampFront) continue;
			const TArray<uint32>& List = Job.Dest[DestBody];
			for (int32 K = 0; K + 2 < List.Num(); K += 3)
			{
				// Godot frame: +Z is rearward of the axle midpoint.
				if (Job.Pos[List[K]].Z > 0.0 && Job.Pos[List[K + 1]].Z > 0.0 && Job.Pos[List[K + 2]].Z > 0.0) Reverse.Add({J, K});
			}
		}
		if (Reverse.Num() > 0)
		{
			GiveRole(Reverse, EOsdsCarMaterialRole::Glass);
			Context.Note(FString::Printf(TEXT("white lenses behind the axles (reversing lamps): %d triangles kept unlit"), Reverse.Num()));
		}
	}

	StepDone(TEXT("before-9"));
	// Each job's material role, once: looked up per triangle (a string match per lookup) it took
	// 22 s of the NB's 30 s build, on every start.
	TArray<EOsdsCarMaterialRole> JobRoles;
	JobRoles.SetNum(Context.Jobs.Num());
	for (int32 J = 0; J < Context.Jobs.Num(); ++J) JobRoles[J] = Profile.RoleFor(Context.Jobs[J].MaterialName, Context.Jobs[J].Label);
	// 9. The cabin steering wheel (cars/rig-infra find_steering_wheel).
	FTransform SteeringPivotG = FTransform::Identity; // Godot frame basis+origin (as a plain matrix carrier)
	FVector SteerCentre = FVector::ZeroVector, SteerN = FVector::ZeroVector, SteerUp = FVector::ZeroVector;
	if (!Profile.bSteeringWheelNone)
	{
		const FVector Eye = UnrealMToGodot(Inputs.DriverEyeM);
		const double FrontZ = (Hub[0].Z + Hub[1].Z) * 0.5;
		const double RearZ = (Hub[2].Z + Hub[3].Z) * 0.5;
		const double HalfW = FMath::Max(FMath::Abs(Hub[0].X), FMath::Abs(Hub[1].X)) + 0.2;
		FRing Ring;
		FString How;
		bool bTakenByNode = false;
		TArray<int32> BodyJobs;
		for (int32 J = 0; J < Context.Jobs.Num(); ++J)
		{
			if (Context.Jobs[J].Dest[DestBody].Num() > 0) BodyJobs.Add(J);
		}
		if (Profile.bHasSteeringWheelRim)
		{
			Ring.bValid = true;
			Ring.Centre = UnrealMToGodot(Profile.SteeringWheelCentreM);
			Ring.Normal = UnrealMToGodot(Profile.SteeringWheelAxis).GetSafeNormal();
			Ring.Radius = Profile.SteeringWheelRadiusM;
			How = TEXT("set in the presentation profile");
			// A node named beside the ring: those meshes are the wheel, turned on the profile's own centre and axis.
			if (!Profile.SteeringWheelNode.IsEmpty())
			{
				for (int32 J : BodyJobs)
				{
					FJob& Job = Context.Jobs[J];
					if (!Job.Label.Contains(Profile.SteeringWheelNode.ToLower())) continue;
					Job.Dest[DestSteering].Append(Job.Dest[DestBody]);
					Job.Dest[DestBody].Reset();
					bTakenByNode = true;
				}
			}
		}
		else
		{
			const FRegexPattern Pattern(TEXT("steer|wheel_s(?![a-z])|volant|lenkrad|lenkung|stuur|volante"), ERegexPatternFlags::CaseInsensitive);
			TArray<int32> NamedParts;
			for (int32 J : BodyJobs)
			{
				const FString& Label = Context.Jobs[J].Label;
				bool bWanted;
				if (!Profile.SteeringWheelNode.IsEmpty())
				{
					bWanted = Label.Contains(Profile.SteeringWheelNode.ToLower());
				}
				else
				{
					FRegexMatcher Matcher(Pattern, Label);
					bWanted = Matcher.FindNext();
				}
				if (bWanted) NamedParts.Add(J);
			}
			if (NamedParts.Num() > 0)
			{
				const TArray<FComponent> Parts = ConnectedParts(Context, NamedParts, DestBody, [](const FVector&) { return true; });
				Ring = BestRing(Parts, nullptr);
				if (!Ring.bValid)
				{
					TArray<FVector> All;
					for (const FComponent& Part : Parts) All.Append(Part.Points);
					Ring = RingOf(All);
				}
				if (Ring.bValid)
				{
					for (int32 J : NamedParts)
					{
						Context.Jobs[J].Dest[DestSteering].Append(Context.Jobs[J].Dest[DestBody]);
						Context.Jobs[J].Dest[DestBody].Reset();
					}
					How = TEXT("by name");
					bTakenByNode = !Profile.SteeringWheelNode.IsEmpty();
				}
			}
			if (!Ring.bValid)
			{
				// The driver's half of the cabin (left for left-hand drive, right for right-hand drive).
				const double Side = DriverSide(Eye);
				const double InnerX = 0.05 * Side, OuterX = HalfW * Side;
				const FBox Region(FVector(FMath::Min(InnerX, OuterX), HubY + 0.15, FrontZ - 0.1),
					FVector(FMath::Max(InnerX, OuterX), HubY + 1.65, FrontZ - 0.1 + (RearZ - FrontZ) * 0.6));
				const TArray<FComponent> Parts = ConnectedParts(Context, BodyJobs, DestBody, [&Region](const FVector& P) { return Region.IsInsideOrOn(P); });
				TArray<FString> Debug;
				Ring = BestRing(Parts, &Eye, FParse::Param(FCommandLine::Get(), TEXT("OsdsRigDebug")) ? &Debug : nullptr);
				for (const FString& Line : Debug) Context.Note(Line);
				How = TEXT("by geometry");
				TArray<FString> ArcDebug;
				const FRing FromArcs = RingFromArcs(Parts, Eye, FParse::Param(FCommandLine::Get(), TEXT("OsdsRigDebug")) ? &ArcDebug : nullptr);
				for (const FString& Line : ArcDebug) Context.Note(Line);
				if (FromArcs.bValid && (!Ring.bValid || FromArcs.Radius > Ring.Radius * 1.15))
				{
					Ring = FromArcs;
					How = TEXT("by geometry, from rim arcs");
				}
			}
		}
		if (Ring.bValid)
		{
			FVector N = Ring.Normal;
			if (N.Z < 0.0) N = -N; // toward the driver, who sits behind the wheel
			FVector Centre = Ring.Centre;
			double R = Ring.Radius;
			StepDone(TEXT("before-9-ring"));
			// The rim may be split into arcs, or the first ring found may be a
			// horn ring inside it: look for arcs around the same axis that
			// together close a bigger circle, and take the rim's radius.
			{
				TArray<int32> Open;
				for (int32 J = 0; J < Context.Jobs.Num(); ++J)
				{
					if (Context.Jobs[J].Dest[DestBody].Num() > 0) Open.Add(J);
				}
				const FBox Wide(Centre - FVector(0.3), Centre + FVector(0.3));
				const TArray<FComponent> Pieces = ConnectedParts(Context, Open, DestBody, [&Wide](const FVector& P) { return Wide.IsInsideOrOn(P); });
				const FVector U0 = (FVector(0, 1, 0) - N * (N | FVector(0, 1, 0))).GetSafeNormal();
				const FVector V0 = N ^ U0;
				struct FArc { double Radius; uint32 Sectors; };
				TArray<FArc> Arcs;
				for (const FComponent& Piece : Pieces)
				{
					if (Piece.bClipped || Piece.Points.Num() < 12) continue;
					double RMin = 1e9, RMax = 0.0;
					uint32 Sectors = 0;
					bool bFlat = true;
					for (const FVector& V : Piece.Points)
					{
						const FVector D = V - Centre;
						const double A = D | N;
						if (FMath::Abs(A) > 0.07) { bFlat = false; break; }
						const FVector Flat = D - N * A;
						const double Rad = Flat.Size();
						RMin = FMath::Min(RMin, Rad);
						RMax = FMath::Max(RMax, Rad);
						const int32 Sector = int32(FMath::FloorToDouble((FMath::Atan2(Flat | V0, Flat | U0) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 16.0)) & 15;
						Sectors |= 1u << Sector;
					}
					if (!bFlat || RMax > RimRadiusMax * 1.05 || RMax < R * 1.1 || RMin < 0.6 * RMax) continue;
					Arcs.Add({RMax, Sectors});
				}
				Arcs.Sort([](const FArc& A, const FArc& B) { return A.Radius > B.Radius; });
				if (FParse::Param(FCommandLine::Get(), TEXT("OsdsRigDebug")))
				{
					for (const FArc& Arc : Arcs) Context.Note(FString::Printf(TEXT("  rim arc radius %.3f, %d sectors"), Arc.Radius, FMath::CountBits(Arc.Sectors)));
					Context.Note(FString::Printf(TEXT("  %d pieces near the ring"), Pieces.Num()));
				}
				for (int32 I = 0; I < Arcs.Num(); ++I)
				{
					uint32 Union = 0;
					for (const FArc& Other : Arcs)
					{
						if (FMath::Abs(Other.Radius - Arcs[I].Radius) < 0.02) Union |= Other.Sectors;
					}
					if (FMath::CountBits(Union) >= 13)
					{
						Context.Note(FString::Printf(TEXT("steering wheel rim found outside the first ring: radius %.3f m (was %.3f m)"), Arcs[I].Radius, R));
						R = Arcs[I].Radius;
						break;
					}
				}
			}
			// A deep-dish wheel (the 1965 Mustang's): the hub lies several centimetres behind the rim's
			// plane and the spokes run back to it as a cone. The slab below (8.5 cm toward the dash, sized
			// for a flat wheel) then holds the rim and the spokes but not the hub: the Mustang's hub and horn
			// button, 10 cm behind its rim, stood still while rim and spokes turned round them. Measure the
			// dish on the model: the hub's face is the body's nearest point to the driver close to the column
			// (within 30 % of the rim's radius; nothing but the wheel is between the driver and the hub).
			// DishM is how far that face lies behind the rim's plane, 0 for a flat wheel (less than 3 cm),
			// at most 16 cm (estimate: no road car's wheel is dished deeper), so the column shroud, the
			// stalks and the gauges further back stay. A declared wheel (profile parts or node) is not guessed.
			double DishM = 0.0;
			if (Profile.SteeringWheelParts.Num() == 0 && !bTakenByNode)
			{
				double HubFace = -1.0;
				int32 HubPoints = 0;
				for (const FJob& Job : Context.Jobs)
				{
					for (const uint32 VI : Job.Dest[DestBody])
					{
						const FVector D = Job.Pos[VI] - Centre;
						const double Axial = D | N;
						if (Axial < -0.20 || Axial > 0.09 || (D - N * Axial).Size() > 0.3 * R) continue;
						HubFace = FMath::Max(HubFace, Axial);
						++HubPoints;
					}
				}
				if (HubPoints >= 12 && HubFace < -0.03)
				{
					DishM = FMath::Min(-HubFace, 0.16);
					Context.Note(FString::Printf(TEXT("steering wheel: deep dish, the hub's face is %.3f m behind the rim's plane; the turning slab follows the dish"), DishM));
				}
			}
			// How far toward the dash the wheel reaches at a radius: the flat wheel's slab (BaseM), and for
			// a dished wheel the cone its spokes follow from the rim's plane back to the hub.
			auto DishAt = [&](double Radial)
			{
				return DishM * FMath::Clamp(1.0 - (Radial - 0.3 * R) / (0.6 * R), 0.0, 1.0);
			};
			auto InDisc = [&](const FVector& V, double AxialMin, double AxialMax, double RadiusLimit)
			{
				const FVector D = V - Centre;
				const double Axial = D | N;
				const double Radial = (D - N * Axial).Size();
				return Axial >= AxialMin - DishAt(Radial) && Axial <= AxialMax && Radial <= RadiusLimit;
			};
			const FVector RimU = (FVector(0, 1, 0) - N * (N | FVector(0, 1, 0))).GetSafeNormal();
			const FVector RimV = N ^ RimU;
			// A wheel the car declares (the profile's mesh islands, or the model's named node) is taken
			// whole and nothing else turns; otherwise it is guessed from a disc around the rim.
			if (Profile.SteeringWheelParts.Num() > 0)
			{
				for (const FOsdsWheelIslands& Wanted : Profile.SteeringWheelParts)
				{
					TArray<int32> Which;
					for (int32 J = 0; J < Context.Jobs.Num(); ++J)
					{
						if (Context.Jobs[J].Dest[DestBody].Num() > 0) Which.Add(J);
					}
					const FVector A = UnrealMToGodot(Wanted.Box.Min), B = UnrealMToGodot(Wanted.Box.Max);
					const FBox Box(A.ComponentMin(B), A.ComponentMax(B));
					TArray<FTriRef> Taken;
					for (const FComponent& Island : ConnectedParts(Context, Which, DestBody, [&Box](const FVector& P) { return Box.IsInsideOrOn(P); }))
					{
						bool bWanted = !Island.bClipped;
						for (const FTriRef& Tri : Island.Tris)
						{
							if (!bWanted) break;
							bWanted = Wanted.Materials.Contains(Context.Jobs[Tri.Job].MaterialName);
						}
						if (bWanted) Taken.Append(Island.Tris);
					}
					if (Taken.Num() == 0)
					{
						OutError = FString::Printf(TEXT("steering wheel: the profile's part (%s) matches no mesh island"), *FString::Join(Wanted.Materials, TEXT(", ")));
						return false;
					}
					MoveTris(Context, Taken, DestBody, DestSteering);
					Context.Note(FString::Printf(TEXT("steering wheel: %d triangles of %s declared by the profile"), Taken.Num(), *FString::Join(Wanted.Materials, TEXT(", "))));
				}
			}
			else if (!bTakenByNode)
			{
				const FBox Near(Centre - FVector(R + 0.15), Centre + FVector(R + 0.15));
				TArray<int32> Remaining;
				for (int32 J = 0; J < Context.Jobs.Num(); ++J)
				{
					if (Context.Jobs[J].Dest[DestBody].Num() > 0) Remaining.Add(J);
				}
				const TArray<FComponent> Parts = ConnectedParts(Context, Remaining, DestBody, [&Near](const FVector& P) { return Near.IsInsideOrOn(P); });
				TArray<FTriRef> Turning;
				int32 CutTriangles = 0;
				StepDone(TEXT("before-9-find"));
				// Parts wholly inside the wheel's cylinder turn with it.
				TArray<const FComponent*> Joined;
				bool bHubTurns = false;
				// Sectors (of 16 around the column) where a turning part reaches the rim.
				uint32 RimSectors = 0;
				for (const FComponent& Part : Parts)
				{
					bool bInside = !Part.bClipped;
					for (const FVector& V : Part.Points)
					{
						if (!bInside) break;
						// A wheel's rim, spokes, hub and badge lie within about 8 cm of the rim's plane toward
						// the dash; the cluster's hood and faces beyond that stay (the NB's are 8-12 cm deep).
						bInside = InDisc(V, -0.085, 0.09, R * 1.08);
					}
					if (!bInside)
					{
						Joined.Add(&Part);
						continue;
					}
					// Instrument faces, their marks and lamps, and glass, are never part of a wheel.
					for (const FTriRef& Tri : Part.Tris)
					{
						const EOsdsCarMaterialRole TriRole = JobRoles[Tri.Job];
						if (TriRole != EOsdsCarMaterialRole::Gauge && TriRole != EOsdsCarMaterialRole::Glass) Turning.Add(Tri);
					}
					for (const FVector& V : Part.Points)
					{
						if (InDisc(V, -0.12, 0.09, R * 0.3))
						{
							bHubTurns = true;
						}
						const FVector D = V - Centre;
						const FVector Flat = D - N * (D | N);
						if (Flat.Size() > R * 0.85)
						{
							RimSectors |= 1u << (int32(FMath::FloorToDouble((FMath::Atan2(Flat | RimV, Flat | RimU) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 16.0)) & 15);
						}
					}
				}
				StepDone(TEXT("before-9-joined"));
				// Spokes and hub welded to the column (the rim alone was found), or a
				// loose badge turning while rim and spokes are welded to the column (the
				// NB's Nardi wheel): cut the triangles inside the wheel's disc from the
				// parts that reach the hub; the column and the dash beyond the disc stay.
				if (!bHubTurns || FMath::CountBits(RimSectors) < 13)
				{
					// The original cut (spokes welded to the column, nothing turning yet) keeps its depth.
					const double CutDepthM = bHubTurns ? 0.045 : 0.09;
					for (const FComponent* Part : Joined)
					{
						bool bReachesHub = false;
						for (const FVector& V : Part->Points)
						{
							if (InDisc(V, -0.12, 0.09, R * 0.3))
							{
								bReachesHub = true;
								break;
							}
						}
						if (!bReachesHub) continue;
						for (const FTriRef& Tri : Part->Tris)
						{
							const FJob& Job = Context.Jobs[Tri.Job];
							const TArray<uint32>& List = Job.Dest[DestBody];
							// Instrument faces, their marks and lamps, and glass are never part of a wheel, however
							// near the hub they sit: the NB's white dial marks were cut with its rim and turned with it.
							const EOsdsCarMaterialRole CutRole = JobRoles[Tri.Job];
							if (CutRole == EOsdsCarMaterialRole::Gauge || CutRole == EOsdsCarMaterialRole::Glass) continue;
							// Only a slab around the rim's plane: the gauges and the column
							// shroud a few centimetres further from the driver stay put.
							if (InDisc(Job.Pos[List[Tri.Offset]], -CutDepthM, 0.09, R * 1.08) && InDisc(Job.Pos[List[Tri.Offset + 1]], -CutDepthM, 0.09, R * 1.08) &&
								InDisc(Job.Pos[List[Tri.Offset + 2]], -CutDepthM, 0.09, R * 1.08))
							{
								Turning.Add(Tri);
								++CutTriangles;
							}
						}
					}
				}
				{
					StepDone(TEXT("before-9-cut"));
					// The wheel itself turns, but pieces of it welded to something outside its disc (a
					// spoke's trim touching the column shroud: the NB's leather and black trim) were left
					// behind and sat still on the spokes as the wheel turned over them. Take the triangles of
					// those parts that lie in the wheel's own slab (8.5 cm toward the dash, as deep as the spokes reach, so nothing still pokes through them as they turn to 9 cm toward the
					// driver, out to the rim), except the column behind the hub; never instruments or glass.
					int32 Tidied = 0;
					TSet<uint64> Taken;
					for (const FTriRef& Tri : Turning) Taken.Add((uint64(uint32(Tri.Job)) << 32) | uint32(Tri.Offset));
					for (const FComponent* Part : Joined)
					{
						for (const FTriRef& Tri : Part->Tris)
						{
							if (Taken.Contains((uint64(uint32(Tri.Job)) << 32) | uint32(Tri.Offset))) continue;
							const FJob& Job = Context.Jobs[Tri.Job];
							const EOsdsCarMaterialRole TidyRole = JobRoles[Tri.Job];
							if (TidyRole == EOsdsCarMaterialRole::Gauge || TidyRole == EOsdsCarMaterialRole::Glass) continue;
							const TArray<uint32>& List = Job.Dest[DestBody];
							bool bIn = true;
							for (int32 M = 0; M < 3 && bIn; ++M)
							{
								const FVector& V = Job.Pos[List[Tri.Offset + M]];
								const FVector D = V - Centre;
								const double Axial = D | N;
								const double Radial = (D - N * Axial).Size();
								bIn = InDisc(V, -0.085, 0.09, R * 1.08) && !(Radial < 0.25 * R && Axial < -0.03 - DishM);
							}
							if (bIn)
							{
								Turning.Add(Tri);
								++Tidied;
							}
						}
					}
					if (Tidied > 0)
					{
						Context.Note(FString::Printf(TEXT("steering wheel: %d triangles of the wheel's slab taken from parts welded to the column"), Tidied));
					}
				}
				if (CutTriangles > 0)
				{
					Context.Note(FString::Printf(TEXT("steering wheel: %d triangles cut from parts joined to the column"), CutTriangles));
					TMap<FString, int32> ByMaterial;
					TMap<FString, double> DeepestBy;
					double Deepest = 0.0;
					for (const FTriRef& Tri : Turning)
					{
						const FJob& Job = Context.Jobs[Tri.Job];
						++ByMaterial.FindOrAdd(Job.MaterialName);
						double& D = DeepestBy.FindOrAdd(Job.MaterialName);
						D = FMath::Min(D, (Job.Pos[Job.Dest[DestBody][Tri.Offset]] - Centre) | N);
						Deepest = FMath::Min(Deepest, (Job.Pos[Job.Dest[DestBody][Tri.Offset]] - Centre) | N);
					}
					FString Summary;
					for (const TPair<FString, int32>& Pair : ByMaterial) Summary += FString::Printf(TEXT(" %s %d (to %.3f)"), *Pair.Key, Pair.Value, DeepestBy.FindRef(Pair.Key));
					Context.Note(FString::Printf(TEXT("steering wheel turning parts by material:%s; deepest %.3f m toward the dash"), *Summary, Deepest));
				}
				MoveTris(Context, Turning, DestBody, DestSteering);
				StepDone(TEXT("before-9-tidy"));
				// What stays behind inside the wheel's own disc (a few centimetres either side of the rim's
				// plane): pieces left there sit still while the wheel turns over them.
				{
					TMap<FString, FVector> Left;
					for (int32 J = 0; J < Context.Jobs.Num(); ++J)
					{
						const FJob& Job = Context.Jobs[J];
						const TArray<uint32>& List = Job.Dest[DestBody];
						for (int32 K = 0; K + 2 < List.Num(); K += 3)
						{
							if (InDisc(Job.Pos[List[K]], -0.1, 0.09, R * 1.08) && InDisc(Job.Pos[List[K + 1]], -0.1, 0.09, R * 1.08) && InDisc(Job.Pos[List[K + 2]], -0.1, 0.09, R * 1.08))
							{
								const FVector D = Job.Pos[List[K]] - Centre;
								const double Axial = D | N;
								FVector& Still = Left.FindOrAdd(Job.MaterialName);
								Still.X += 1; Still.Y = FMath::Max(Still.Y, (D - N * Axial).Size()); Still.Z = FMath::Min(Still.Z, Axial);
							}
						}
					}
					// Diagnostic (-OsdsHideStillInDisc): take those still pieces out (instruments and glass
					// kept), to tell whether the dark bits on the spokes in sunlight are their shadows.
					if (FParse::Param(FCommandLine::Get(), TEXT("OsdsHideStillInDisc")))
					{
						int32 Hidden = 0;
						for (FJob& Job : Context.Jobs)
						{
							const EOsdsCarMaterialRole StillRole = Profile.RoleFor(Job.MaterialName, Job.Label);
							if (StillRole == EOsdsCarMaterialRole::Gauge || StillRole == EOsdsCarMaterialRole::Glass) continue;
							TArray<uint32>& List = Job.Dest[DestBody];
							TArray<uint32> Kept;
							for (int32 K = 0; K + 2 < List.Num(); K += 3)
							{
								if (InDisc(Job.Pos[List[K]], -0.1, 0.09, R * 1.08) && InDisc(Job.Pos[List[K + 1]], -0.1, 0.09, R * 1.08) && InDisc(Job.Pos[List[K + 2]], -0.1, 0.09, R * 1.08)) { ++Hidden; continue; }
								Kept.Add(List[K]); Kept.Add(List[K + 1]); Kept.Add(List[K + 2]);
							}
							if (Kept.Num() != List.Num()) List = MoveTemp(Kept);
						}
						Context.Note(FString::Printf(TEXT("steering wheel: diagnostic, %d still triangles inside the wheel's disc hidden"), Hidden));
					}
					FString LeftSummary;
					for (const TPair<FString, FVector>& Pair : Left) LeftSummary += FString::Printf(TEXT(" %s %d (r to %.3f, ax to %.3f)"), *Pair.Key, int32(Pair.Value.X), Pair.Value.Y, Pair.Value.Z);
					Context.Note(FString::Printf(TEXT("steering wheel disc, left still:%s"), *LeftSummary));
				}
			}
			int32 Moved = 0;
			for (const FJob& Job : Context.Jobs) Moved += Job.Dest[DestSteering].Num() / 3;
			StepDone(TEXT("before-9-still"));
			// The pivot and the axis from the rim itself: the found (or profile) ring can sit a few
			// centimetres off the hub and a few degrees off the column, and a wheel turned about the
			// wrong point wobbles (the hub swinging, the rim tilting). The rim's vertices (an annulus
			// near R) give the plane (least squares) and the centre (a circle fit in that plane).
			{
				TArray<FVector> RimPoints;
				TArray<FString> RimMaterial;
				TMap<FString, FVector4> RimBy;
				TMap<FString, uint32> RimSectorsBy;
				for (const FJob& Job : Context.Jobs)
				{
					const TArray<uint32>& List = Job.Dest[DestSteering];
					for (const uint32 VI : List)
					{
						const FVector D = Job.Pos[VI] - Centre;
						const double Axial = D | N;
						const double Radial = (D - N * Axial).Size();
						if (Radial > 0.8 * R && Radial < 1.15 * R && FMath::Abs(Axial) < 0.06)
						{
							RimPoints.Add(Job.Pos[VI]);
							RimMaterial.Add(Job.MaterialName);
							const FVector Flat = D - N * Axial;
							RimSectorsBy.FindOrAdd(Job.MaterialName) |= 1u << (int32(FMath::FloorToDouble((FMath::Atan2(Flat | RimV, Flat | RimU) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 16.0)) & 15);
							FVector4& Tally = RimBy.FindOrAdd(Job.MaterialName);
							Tally.X += 1; Tally.Y += Radial; Tally.Z += Axial;
						}
					}
				}
				FString RimSummary;
				for (const TPair<FString, FVector4>& Pair : RimBy) RimSummary += FString::Printf(TEXT(" %s %d (r %.3f, ax %.3f)"), *Pair.Key, int32(Pair.Value.X), Pair.Value.Y / Pair.Value.X, Pair.Value.Z / Pair.Value.X);
				Context.Note(FString::Printf(TEXT("steering wheel rim annulus:%s"), *RimSummary));
				// The rim is the material that rings the column (most sectors, then most points); a horn pad
				// or a spoke's root of another material reaching into the annulus is not the rim.
				{
					FString Best;
					int32 BestSectors = -1, BestPoints = -1;
					for (const TPair<FString, uint32>& Pair : RimSectorsBy)
					{
						const int32 Sec = FMath::CountBits(Pair.Value), Pts = int32(RimBy.FindRef(Pair.Key).X);
						// Among materials that ring the column (14 of 16 sectors or more), the one with the most points.
						const bool bRings = Sec >= 14, bBestRings = BestSectors >= 14;
						if ((bRings && !bBestRings) || (bRings == bBestRings && (bRings ? Pts > BestPoints : (Sec > BestSectors || (Sec == BestSectors && Pts > BestPoints))))) { Best = Pair.Key; BestSectors = Sec; BestPoints = Pts; }
					}
					if (BestSectors >= 12)
					{
						TArray<FVector> Kept;
						for (int32 I = 0; I < RimPoints.Num(); ++I) if (RimMaterial[I] == Best) Kept.Add(RimPoints[I]);
						RimPoints = MoveTemp(Kept);
						Context.Note(FString::Printf(TEXT("steering wheel rim: '%s' (%d of 16 sectors)"), *Best, BestSectors));
					}
				}
				// Three passes: after each fit keep only the points on the rim's tube (within 1.5 cm of
				// its plane and 2 cm of its median radius), so a hood, a stalk or a spoke's root that
				// reaches into the annulus does not pull the axis.
				double RimMedian = -1.0;
				// A yoke has no circle to fit: through its few corner points the fit turned the formula car's column by
				// 4.2 deg. Its column is the declared one; its centre is the middle of its extent across and up.
				const bool bYoke = Profile.SteeringWheelYokeM.IsSet();
				if (bYoke)
				{
					const FVector YokeUp = (FVector(0, 1, 0) - N * (N | FVector(0, 1, 0))).GetSafeNormal();
					const FVector YokeAcross = N ^ YokeUp;
					FBox2D Extent(ForceInit);
					for (const FJob& Job : Context.Jobs)
					{
						for (const uint32 VI : Job.Dest[DestSteering])
						{
							const FVector D = Job.Pos[VI] - Centre;
							Extent += FVector2D(D | YokeAcross, D | YokeUp);
						}
					}
					if (Extent.bIsValid)
					{
						const FVector2D Mid = Extent.GetCenter();
						Centre += YokeAcross * Mid.X + YokeUp * Mid.Y;
						Context.Note(FString::Printf(TEXT("steering wheel: a yoke, %.1f x %.1f cm; centre moved %.1f cm"),
							Extent.GetSize().X * 100.0, Extent.GetSize().Y * 100.0, Mid.Size() * 100.0));
					}
				}
				for (int32 Pass = 0; Pass < 3 && !bYoke; ++Pass)
				{
				// Every pass: the rim's outer edge, the farthest steering-wheel point from the column in
				// each of 64 sectors near the rim's plane. The outer edge of a rim is a clean circle
				// whatever its materials (the NB's leather ring and its black inner ring are not
				// concentric enough to fit either one alone), and no spoke or pad reaches it.
				{
					const FVector EdgeU = (FVector(0, 1, 0) - N * (N | FVector(0, 1, 0))).GetSafeNormal();
					const FVector EdgeV = N ^ EdgeU;
					FVector Edge[64];
					double EdgeR[64];
					for (int32 K = 0; K < 64; ++K) EdgeR[K] = -1.0;
					for (const FJob& Job : Context.Jobs)
					{
						const TArray<uint32>& List = Job.Dest[DestSteering];
						for (const uint32 VI : List)
						{
							const FVector D = Job.Pos[VI] - Centre;
							const double Axial = D | N;
							if (FMath::Abs(Axial) > 0.06) continue;
							const FVector Flat = D - N * Axial;
							const double Radial = Flat.Size();
							if (Radial < 0.7 * R || Radial > 1.25 * R) continue;
							const int32 K = int32(FMath::FloorToDouble((FMath::Atan2(Flat | EdgeV, Flat | EdgeU) + UE_DOUBLE_PI) / UE_DOUBLE_TWO_PI * 64.0)) & 63;
							if (Radial > EdgeR[K]) { EdgeR[K] = Radial; Edge[K] = Job.Pos[VI]; }
						}
					}
					RimPoints.Reset();
					for (int32 K = 0; K < 64; ++K) if (EdgeR[K] > 0.0) RimPoints.Add(Edge[K]);
				}
				if (RimPoints.Num() >= 24)
				{
					FVector Mean = FVector::ZeroVector;
					for (const FVector& P : RimPoints) Mean += P;
					Mean /= RimPoints.Num();
					// Covariance; the plane's normal is its smallest eigenvector (Jacobi rotations).
					double A[3][3] = {};
					for (const FVector& P : RimPoints)
					{
						const FVector D = P - Mean;
						const double V[3] = { D.X, D.Y, D.Z };
						for (int32 I = 0; I < 3; ++I) for (int32 J = 0; J < 3; ++J) A[I][J] += V[I] * V[J];
					}
					double E[3][3] = { {1, 0, 0}, {0, 1, 0}, {0, 0, 1} };
					for (int32 Sweep = 0; Sweep < 30; ++Sweep)
					{
						for (int32 P = 0; P < 2; ++P)
						{
							for (int32 Q = P + 1; Q < 3; ++Q)
							{
								if (FMath::Abs(A[P][Q]) < 1e-15) continue;
								const double Theta = 0.5 * FMath::Atan2(2.0 * A[P][Q], A[Q][Q] - A[P][P]);
								const double Cs = FMath::Cos(Theta), Sn = FMath::Sin(Theta);
								for (int32 K = 0; K < 3; ++K)
								{
									const double Akp = A[K][P], Akq = A[K][Q];
									A[K][P] = Cs * Akp - Sn * Akq;
									A[K][Q] = Sn * Akp + Cs * Akq;
								}
								for (int32 K = 0; K < 3; ++K)
								{
									const double Apk = A[P][K], Aqk = A[Q][K];
									A[P][K] = Cs * Apk - Sn * Aqk;
									A[Q][K] = Sn * Apk + Cs * Aqk;
								}
								for (int32 K = 0; K < 3; ++K)
								{
									const double Ekp = E[K][P], Ekq = E[K][Q];
									E[K][P] = Cs * Ekp - Sn * Ekq;
									E[K][Q] = Sn * Ekp + Cs * Ekq;
								}
							}
						}
					}
					int32 Smallest = 0;
					for (int32 I = 1; I < 3; ++I) if (A[I][I] < A[Smallest][Smallest]) Smallest = I;
					FVector Fitted(E[0][Smallest], E[1][Smallest], E[2][Smallest]);
					Fitted = Fitted.GetSafeNormal();
					if ((Fitted | N) < 0.0) Fitted = -Fitted;
					// The centre: a least-squares circle (Kasa) in the fitted plane.
					const FVector U = (FVector(0, 1, 0) - Fitted * (Fitted | FVector(0, 1, 0))).GetSafeNormal();
					const FVector W = Fitted ^ U;
					double Suu = 0, Suv = 0, Svv = 0, Su = 0, Sv = 0, Suuu = 0, Svvv = 0, Suvv = 0, Svuu = 0;
					const double Count = RimPoints.Num();
					for (const FVector& P : RimPoints)
					{
						const double X = (P - Mean) | U, Y = (P - Mean) | W;
						Suu += X * X; Svv += Y * Y; Suv += X * Y; Su += X; Sv += Y;
						Suuu += X * X * X; Svvv += Y * Y * Y; Suvv += X * Y * Y; Svuu += Y * X * X;
					}
					// Solve [Suu Suv; Suv Svv] [a b] = 0.5 [Suuu + Suvv; Svvv + Svuu] (points about their mean).
					const double Det = Suu * Svv - Suv * Suv;
					if (Det > 1e-12 && FMath::Acos(FMath::Clamp(Fitted | N, -1.0, 1.0)) < FMath::DegreesToRadians(15.0))
					{
						const double Ra = 0.5 * (Suuu + Suvv), Rb = 0.5 * (Svvv + Svuu);
						const double Ca = (Ra * Svv - Rb * Suv) / Det, Cb = (Rb * Suu - Ra * Suv) / Det;
						const FVector FittedCentre = Mean + U * Ca + W * Cb;
						const double Shift = FVector::Dist(FittedCentre, Centre);
						if (Shift < 0.1)
						{
							Context.Note(FString::Printf(TEXT("steering wheel pivot from the rim (%d points): centre moved %.1f cm, column turned %.1f deg"),
								RimPoints.Num(), Shift * 100.0, FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(Fitted | N, -1.0, 1.0)))));
							Centre = FittedCentre;
							N = Fitted;
						}
					}
				}
				}
			}
			// (After the rim fit: the hub's own centre and axis, not the profile's ring.)
			StepDone(TEXT("before-9-pivot"));
			// A badge on the hub drawn in an instrument material (the NB model's horn pad carries an
			// "ND" emblem in its gauge texture "white"): instruments are kept still, so it stayed, and
			// it is the wrong generation's badge. Gauge-material triangles on the hub itself (within
			// 30 % of the rim's radius of the axis, no deeper than 3 cm behind the rim's plane) are
			// no instrument: the cluster lies well behind the wheel. They go.
			{
				int32 HubBadge = 0;
				for (FJob& Job : Context.Jobs)
				{
					if (Profile.RoleFor(Job.MaterialName, Job.Label) != EOsdsCarMaterialRole::Gauge) continue;
					TArray<uint32>& List = Job.Dest[DestBody];
					TArray<uint32> Kept;
					Kept.Reserve(List.Num());
					for (int32 K = 0; K + 2 < List.Num(); K += 3)
					{
						bool bOnHub = true;
						for (int32 M = 0; M < 3 && bOnHub; ++M) bOnHub = InDisc(Job.Pos[List[K + M]], -0.03, 0.09, 0.3 * R);
						if (bOnHub) { ++HubBadge; continue; }
						Kept.Add(List[K]); Kept.Add(List[K + 1]); Kept.Add(List[K + 2]);
					}
					if (Kept.Num() != List.Num()) List = MoveTemp(Kept);
				}
				if (HubBadge > 0) Context.Note(FString::Printf(TEXT("steering wheel: %d instrument-material triangles on the hub removed (a badge, not an instrument)"), HubBadge));
			}
			SteerCentre = Centre;
			SteerN = N;
			SteerUp = (FVector(0, 1, 0) - N * (N | FVector(0, 1, 0))).GetSafeNormal();
			OutCar.bHasSteeringWheel = Moved > 0;
			OutCar.SteeringWheelRadiusM = R;
			Context.Note(FString::Printf(TEXT("steering wheel %s: centre %s, column %s (%.0f deg from horizontal), rim radius %.3f m, %d triangles"),
				*How, *V3(Centre), *V3(N), FMath::RadiansToDegrees(FMath::Asin(FMath::Clamp(N.Y, -1.0, 1.0))), R, Moved));
		}
		else
		{
			Context.Note(TEXT("steering wheel: not found"));
		}
		// A declared wheel is that wheel or an error, never a guess.
		const bool bNodeMissed = !Profile.SteeringWheelNode.IsEmpty() && !bTakenByNode;
		if (bNodeMissed || (Profile.SteeringWheelParts.Num() > 0 && !Ring.bValid))
		{
			OutError = bNodeMissed ? FString::Printf(TEXT("steering wheel: the profile's node '%s' was not taken by name"), *Profile.SteeringWheelNode)
				: FString(TEXT("steering wheel: the profile declares parts but no rim was found; give centre, axis and radius"));
			return false;
		}
	}

	StepDone(TEXT("before-10"));
	// 10. Write the parts in Unreal axes (X forward, Y right, Z up, cm).
	for (int32 W = 0; W < 4; ++W)
	{
		OutCar.HubsCm[W] = GodotToUnrealCm(Hub[W]);
		OutCar.Wheels[W].Name = FName(WheelKeys[W]);
		OutCar.Wheels[W].PartToVehicle = FTransform(OutCar.HubsCm[W]);
		OutCar.Uprights[W].Name = FName(FString(WheelKeys[W]) + TEXT("_upright"));
		OutCar.Uprights[W].PartToVehicle = FTransform(OutCar.HubsCm[W]);
	}
	for (const FOsdsRiggedCar::FDial& G : DialsG)
	{
		FOsdsRiggedCar::FDial& Dial = OutCar.Dials.AddDefaulted_GetRef();
		Dial.Spec = G.Spec;
		Dial.CentreCm = GodotToUnrealCm(G.CentreCm);
		Dial.Normal = GodotToUnrealDir(G.Normal);
		Dial.Up = GodotToUnrealDir(G.Up);
		Dial.RadiusCm = G.RadiusCm * 100.0;
	}
	OutCar.Body.Name = TEXT("body");
	OutCar.SteeringWheel.Name = TEXT("steering_wheel");
	if (OutCar.bHasSteeringWheel)
	{
		const FVector X = GodotToUnrealDir(-SteerN);  // along the column, away from the driver
		const FVector Z = GodotToUnrealDir(SteerUp);   // the rim's top
		const FVector Y = Z ^ X;
		OutCar.SteeringWheel.PartToVehicle = FTransform(X, Y, Z, GodotToUnrealCm(SteerCentre));
	}

	FOsdsRigPart* Parts[DestCount] = {&OutCar.Body,
		&OutCar.Wheels[0], &OutCar.Wheels[1], &OutCar.Wheels[2], &OutCar.Wheels[3],
		&OutCar.Uprights[0], &OutCar.Uprights[1], &OutCar.Uprights[2], &OutCar.Uprights[3],
		&OutCar.SteeringWheel};
	TArray<int32> Remap;
	FBox VehicleBox(ForceInit);
	for (int32 DestIndex = 0; DestIndex < DestCount; ++DestIndex)
	{
		FOsdsRigPart& Part = *Parts[DestIndex];
		const FTransform& Pivot = Part.PartToVehicle;
		TMap<int32, int32> SectionOfMaterial;
		for (FJob& Job : Context.Jobs)
		{
			const TArray<uint32>& List = Job.Dest[DestIndex];
			if (List.Num() == 0) continue;
			const int32* Existing = SectionOfMaterial.Find(Job.MaterialIndex);
			const int32 SectionIndex = Existing ? *Existing : SectionOfMaterial.Add(Job.MaterialIndex, Part.Sections.AddDefaulted());
			FOsdsRigSection& Section = Part.Sections[SectionIndex];
			Section.MaterialIndex = Job.MaterialIndex;
			Section.Role = Job.Role;
			const FOsdsGltfPrimitive& Primitive = Model.Primitives[Job.Primitive];
			const bool bHasNormals = Job.Nrm.Num() == Job.Pos.Num();
			const bool bHasTangents = Job.Tan.Num() == Job.Pos.Num();
			const bool bHasUV = Primitive.UV0.Num() == Job.Pos.Num();
			// Sections merged from several jobs must agree on optional streams.
			if (Section.Positions.Num() > 0 && (Section.Tangents.Num() > 0) != bHasTangents) Section.Tangents.Reset();
			Remap.Init(INDEX_NONE, Job.Pos.Num());
			// Winding: glTF counter-clockwise fronts stay front faces under the X/Y/Z axis change
			// (Unreal takes (P2-P0)x(P1-P0) as the outward normal; checked with two-sided materials,
			// whose facing sign turns the shading normal). Only a mirrored node flips it.
			const bool bFlip = Job.bMirrored;
			for (int32 K = 0; K + 2 < List.Num(); K += 3)
			{
				const uint32 Corners[3] = {List[K], bFlip ? List[K + 2] : List[K + 1], bFlip ? List[K + 1] : List[K + 2]};
				for (uint32 VI : Corners)
				{
					if (Remap[VI] == INDEX_NONE)
					{
						Remap[VI] = Section.Positions.Num();
						FVector At = Job.Pos[VI];
						if (bCut && DestIndex >= DestWheel0 && DestIndex < DestWheel0 + 4)
						{
							const int32 W = DestIndex - DestWheel0;
							FVector D = At - CutFrom[W];
							// A corner of a cut triangle may stand outside the tyre: bring it onto the tyre's circle, so the wheel is round.
							const double Out = FMath::Sqrt(D.Y * D.Y + D.Z * D.Z) / FMath::Max(CutRadius[W] * S, 1e-3);
							if (Out > 1.0) { D.Y /= Out; D.Z /= Out; }
							At = Hub[W] + FVector(D.X, D.Y * CutScale[W], D.Z * CutScale[W]);
						}
						const FVector U = GodotToUnrealCm(At);
						VehicleBox += U;
						Section.Positions.Add(FVector3f(Pivot.InverseTransformPositionNoScale(U)));
						const FVector Nu = bHasNormals ? Pivot.InverseTransformVectorNoScale(GodotToUnrealDir(Job.Nrm[VI])) : FVector::UpVector;
						Section.Normals.Add(FVector3f(Nu));
						if (bHasTangents && (Section.Tangents.Num() > 0 || Section.Positions.Num() == 1))
						{
							const FVector4& T = Job.Tan[VI];
							const FVector Tu = Pivot.InverseTransformVectorNoScale(GodotToUnrealDir(FVector(T.X, T.Y, T.Z)));
							Section.Tangents.Add(FVector4f(Tu.X, Tu.Y, Tu.Z, T.W)); // as Epic's glTF importer: sign kept, green channel flipped
						}
						Section.UV0.Add(bHasUV ? Primitive.UV0[VI] : FVector2f::ZeroVector);
					}
					Section.Indices.Add(Remap[VI]);
				}
			}
			if (Section.Tangents.Num() != Section.Positions.Num()) Section.Tangents.Reset();
		}
	}
	const FVector BoxSize = VehicleBox.GetSize() / 100.0;
	OutCar.ModelLengthM = BoxSize.X;
	OutCar.ModelWidthM = BoxSize.Y;
	OutCar.ModelHeightM = VehicleBox.Max.Z / 100.0 - (Inputs.HubHeightM - TyreRadiusM);
	Context.Note(FString::Printf(TEXT("fitted size %.3f x %.3f m, roof %.3f m above the tyre contact; body %d, wheels %d/%d/%d/%d, uprights %d, steering wheel %d triangles"),
		OutCar.ModelLengthM, OutCar.ModelWidthM, OutCar.ModelHeightM, OutCar.Body.NumTriangles(),
		OutCar.Wheels[0].NumTriangles(), OutCar.Wheels[1].NumTriangles(), OutCar.Wheels[2].NumTriangles(), OutCar.Wheels[3].NumTriangles(),
		OutCar.Uprights[0].NumTriangles() + OutCar.Uprights[1].NumTriangles() + OutCar.Uprights[2].NumTriangles() + OutCar.Uprights[3].NumTriangles(),
		OutCar.SteeringWheel.NumTriangles()));

	StepDone(TEXT("before-11"));
	// 11. Material census: where each author material ended up (Unreal frame, m).
	for (int32 MaterialIndex = 0; MaterialIndex < Model.Materials.Num(); ++MaterialIndex)
	{
		int32 Tris[DestCount] = {};
		FBox Box(ForceInit);
		EOsdsCarMaterialRole Role = EOsdsCarMaterialRole::Authored;
		bool bUsed = false;
		for (const FJob& Job : Context.Jobs)
		{
			if (Job.MaterialIndex != MaterialIndex) continue;
			bUsed = true;
			Role = Job.Role;
			for (int32 D = 0; D < DestCount; ++D) Tris[D] += Job.Dest[D].Num() / 3;
			for (uint32 VI : Job.Dest[DestBody]) Box += GodotToUnrealCm(Job.Pos[VI]) / 100.0;
		}
		if (!bUsed) continue;
		Context.Note(FString::Printf(TEXT("material '%s' -> %s: body %d, wheels %d, uprights %d, steering %d; body box %s..%s"),
			*Model.Materials[MaterialIndex].Name, OsdsCarMaterialRoles::ToString(Role), Tris[0],
			Tris[1] + Tris[2] + Tris[3] + Tris[4], Tris[5] + Tris[6] + Tris[7] + Tris[8], Tris[9],
			Box.IsValid ? *V3(Box.Min) : TEXT("-"), Box.IsValid ? *V3(Box.Max) : TEXT("-")));
	}
	if (OutCar.Body.IsEmpty())
	{
		OutError = TEXT("the fitted body is empty");
		return false;
	}
	for (int32 W = 0; W < 4; ++W)
	{
		if (OutCar.Wheels[W].IsEmpty())
		{
			OutError = FString::Printf(TEXT("wheel %s received no triangles"), WheelKeys[W]);
			return false;
		}
	}
	StepDone(TEXT("11"));
	Context.Note(FString::Printf(TEXT("rig step times (s, each up to the named step):%s"), *StepTimes));
	return true;
}
