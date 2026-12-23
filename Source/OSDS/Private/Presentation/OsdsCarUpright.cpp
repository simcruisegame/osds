// Copyright OSDS contributors. All Rights Reserved.

#include "Presentation/OsdsCarUpright.h"

// Every threshold here is an estimate, set on the game's own models and made-up shapes (car, van, box truck, bus,
// lifted 4x4, forklift, tuk-tuk), each lying on all six sides.

namespace OsdsCarUprightPrivate
{
	using ESide = OsdsCarUpright::ESide;

	constexpr int32 GridCells = 192; // along the model's longest side: about 2.5 cm on a car
	constexpr float Empty = 1e30f;
	const TCHAR* const Names[] = { TEXT("+y"), TEXT("+z"), TEXT("-x"), TEXT("+x"), TEXT("-z"), TEXT("-y") };
	static_assert(UE_ARRAY_COUNT(Names) == int32(ESide::Count), "every side needs a name");

	ESide SideOf(int32 Axis, bool bPlus)
	{
		return Axis == 0 ? (bPlus ? ESide::PlusX : ESide::MinusX) : Axis == 1 ? (bPlus ? ESide::PlusY : ESide::MinusY) : (bPlus ? ESide::PlusZ : ESide::MinusZ);
	}

	/** The up axis is known: wheels sit low, so the side with more of the vehicle beyond them is up. */
	ESide SideAwayFrom(const FBox& Wheels, const FBox& All, int32 Axis)
	{
		const double Below = Wheels.Min[Axis] - All.Min[Axis], Above = All.Max[Axis] - Wheels.Max[Axis];
		if (FMath::Abs(Above - Below) < 0.05 * (All.Max[Axis] - All.Min[Axis])) return Axis == 0 ? ESide::MinusX : SideOf(Axis, true);
		return SideOf(Axis, Above > Below);
	}

	/** Axes from the smallest to the largest of three sizes. */
	FIntVector Ranked(const FVector& V)
	{
		int32 Order[3] = { 0, 1, 2 };
		for (int32 I = 0; I < 2; ++I) for (int32 J = 0; J < 2 - I; ++J) if (V[Order[J + 1]] < V[Order[J]]) Swap(Order[J], Order[J + 1]);
		return FIntVector(Order[0], Order[1], Order[2]);
	}

	/** Four named wheels: their centres lie in one flat plane, and up is not the way they are thin. */
	bool FromNamedWheels(TConstArrayView<OsdsCarUpright::FPart> Parts, const FBox& All, ESide& Out)
	{
		FBox Wheel[4] = { FBox(ForceInit), FBox(ForceInit), FBox(ForceInit), FBox(ForceInit) };
		for (const OsdsCarUpright::FPart& Part : Parts)
		{
			if (Part.NamedWheel < 0 || Part.NamedWheel > 3) continue;
			for (const FVector& P : Part.Positions) Wheel[Part.NamedWheel] += P;
		}
		FBox Centres(ForceInit), Wheels(ForceInit);
		FVector Sizes = FVector::ZeroVector;
		for (const FBox& Box : Wheel)
		{
			if (!Box.IsValid) return false;
			Centres += Box.GetCenter();
			Wheels += Box;
			Sizes += Box.GetSize();
		}
		const FVector Spread = Centres.GetSize();
		const FIntVector Order = Ranked(Spread);
		const int32 Up = Order.X;
		if (Spread[Up] >= 0.3 * Spread[Order.Y] || Sizes[Up] <= 1.1 * Sizes.GetMin()) return false;
		Out = SideAwayFrom(Wheels, All, Up);
		return true;
	}

	/** Tyre surfaces: a flat layer, as high as one tyre, that reaches the four corners. */
	bool FromTyres(TConstArrayView<OsdsCarUpright::FPart> Parts, const FBox& All, ESide& Out)
	{
		FBox Tyres(ForceInit);
		for (const OsdsCarUpright::FPart& Part : Parts)
		{
			if (Part.bTyre) for (const uint32 I : Part.Indices) Tyres += Part.Positions[I];
		}
		if (!Tyres.IsValid) return false;
		const FVector Size = Tyres.GetSize(), Whole = All.GetSize(), Mid = Tyres.GetCenter();
		const FIntVector Order = Ranked(Size);
		const int32 Up = Order.X, A = Order.Y, B = Order.Z;
		if (Size[Up] >= 0.6 * Size[A] || Size[A] <= 0.4 * Whole[A] || Size[B] <= 0.4 * Whole[B]) return false;
		int64 Count[4] = {}, Total = 0;
		for (const OsdsCarUpright::FPart& Part : Parts)
		{
			if (!Part.bTyre) continue;
			for (const uint32 I : Part.Indices) ++Count[(Part.Positions[I][A] > Mid[A] ? 2 : 0) + (Part.Positions[I][B] > Mid[B] ? 1 : 0)];
			Total += Part.Indices.Num();
		}
		for (const int64 Each : Count) if (Each * 20 <= Total) return false;
		Out = SideAwayFrom(Tyres, All, Up);
		return true;
	}

	/** The model seen from below: how high its lowest surface is over the ground, in cells, for each cell of the floor. */
	struct FFloor
	{
		int32 NumA = 0, NumB = 0;
		TArray<float> Height;
		float At(int32 A, int32 B) const { return Height[A * NumB + B]; }
	};

	/** Both ends of one axis in one pass over the triangles: OutLow with the axis up, OutHigh with it down. */
	void Look(TConstArrayView<OsdsCarUpright::FPart> Parts, const FBox& All, int32 Up, double Cell, FFloor& OutLow, FFloor& OutHigh)
	{
		const int32 A = (Up + 1) % 3, B = (Up + 2) % 3;
		const FVector Size = All.GetSize();
		for (FFloor* Floor : { &OutLow, &OutHigh })
		{
			Floor->NumA = int32(Size[A] / Cell) + 1;
			Floor->NumB = int32(Size[B] / Cell) + 1;
			Floor->Height.Init(Empty, Floor->NumA * Floor->NumB);
		}
		for (const OsdsCarUpright::FPart& Part : Parts)
		{
			for (int32 K = 0; K + 2 < Part.Indices.Num(); K += 3)
			{
				const FVector P0 = (Part.Positions[Part.Indices[K]] - All.Min) / Cell;
				const FVector E1 = (Part.Positions[Part.Indices[K + 1]] - All.Min) / Cell - P0, E2 = (Part.Positions[Part.Indices[K + 2]] - All.Min) / Cell - P0;
				// Points on the triangle, no further apart than a cell: a box's flat roof counts as a roof, not as four corners.
				const double Span = FMath::Max(FMath::Max3(0.0, E1[A], E2[A]) - FMath::Min3(0.0, E1[A], E2[A]), FMath::Max3(0.0, E1[B], E2[B]) - FMath::Min3(0.0, E1[B], E2[B]));
				const int32 N = FMath::Clamp(FMath::CeilToInt32(Span), 1, 256);
				for (int32 I = 0; I <= N; ++I)
				{
					for (int32 J = 0; I + J <= N; ++J)
					{
						const FVector P = P0 + E1 * (double(I) / N) + E2 * (double(J) / N);
						const int32 At = FMath::Clamp(int32(P[A]), 0, OutLow.NumA - 1) * OutLow.NumB + FMath::Clamp(int32(P[B]), 0, OutLow.NumB - 1);
						OutLow.Height[At] = FMath::Min(OutLow.Height[At], float(P[Up]));
						OutHigh.Height[At] = FMath::Min(OutHigh.Height[At], float(Size[Up] / Cell - P[Up]));
					}
				}
			}
		}
	}

	/** Does the outline over a contact (cells First to Last, FromAcross to ToAcross wide) rise on both sides as a circle that stands on the ground? */
	bool IsRound(const FFloor& Floor, bool bAlongA, int32 First, int32 Last, int32 FromAcross, int32 ToAcross, double Length)
	{
		auto Outline = [&](int32 Along)
		{
			float Low = Empty;
			for (int32 C = FromAcross; C <= ToAcross; ++C) Low = FMath::Min(Low, bAlongA ? Floor.At(Along, C) : Floor.At(C, Along));
			return double(Low);
		};
		const int32 Num = bAlongA ? Floor.NumA : Floor.NumB, Middle = (First + Last) / 2;
		// A tyre's radius as a share of the vehicle's length: a bus has the smallest, a short lifted 4x4 the largest.
		for (const double Share : { 0.03, 0.045, 0.065, 0.095, 0.14 })
		{
			const double Guess = Share * Length;
			double M[3][3] = {}, V[3] = {}, Reach[2] = {};
			TArray<FVector2D, TInlineAllocator<128>> Arc;
			for (int32 Side = 0; Side < 2; ++Side)
			{
				double Before = 0.0, TwoBefore = 0.0, Steepest = 0.0;
				for (int32 K = Middle + Side; K >= 0 && K < Num; K += Side ? 1 : -1)
				{
					const double H = Outline(K);
					if (H > Guess * 0.45 || H < Before - Guess * 0.05) break;
					// A circle only gets steeper: this is the body's floor. Over two cells, as one is too noisy.
					const double Rise = H - TwoBefore;
					if (Steepest > 0.5 && Rise < Steepest * 0.5) { Arc.Pop(); break; }
					Steepest = FMath::Max(Steepest, Rise);
					TwoBefore = Before;
					Before = FMath::Max(Before, H);
					Reach[Side] = H;
					Arc.Add(FVector2D(K - Middle, H));
				}
			}
			if (Arc.Num() < 5 || FMath::Min(Reach[0], Reach[1]) < Guess * 0.12) continue;
			// Least squares circle (Kasa), as the rig's FitTyre.
			for (const FVector2D& P : Arc)
			{
				const double Row[3] = { P.X, P.Y, 1.0 }, Z = -(P.X * P.X + P.Y * P.Y);
				for (int32 I = 0; I < 3; ++I)
				{
					for (int32 J = 0; J < 3; ++J) M[I][J] += Row[I] * Row[J];
					V[I] += Row[I] * Z;
				}
			}
			const FMatrix44d Mat(FVector(M[0][0], M[0][1], M[0][2]), FVector(M[1][0], M[1][1], M[1][2]), FVector(M[2][0], M[2][1], M[2][2]), FVector::ZeroVector);
			if (FMath::Abs(Mat.Determinant()) < 1e-9) continue;
			const FVector Sol = Mat.Inverse().TransformVector(FVector(V[0], V[1], V[2]));
			const double Cu = -Sol.X * 0.5, Cv = -Sol.Y * 0.5, R2 = Cu * Cu + Cv * Cv - Sol.Z;
			if (R2 <= 0.0) continue;
			const double R = FMath::Sqrt(R2);
			if (R < Guess * 0.7 || R > Guess * 1.4 || FMath::Abs(Cv - R) > R * 0.2) continue;
			double Error = 0.0;
			for (const FVector2D& P : Arc) Error += FMath::Square(FVector2D(P.X - Cu, P.Y - Cv).Size() - R);
			if (FMath::Sqrt(Error / Arc.Num()) < R * 0.08 + 0.15) return true;
		}
		return false;
	}

	/** How many of four separate ground contacts at the corners are round tyres, or -1 without four such contacts. */
	int32 RoundTyres(const FFloor& Floor, double Length)
	{
		int32 Best = -1;
		TArray<FIntPoint> Corner[4];
		for (const double Band : { 0.004, 0.008, 0.016 })
		{
			FIntRect Touch(MAX_int32, MAX_int32, MIN_int32, MIN_int32);
			for (int32 A = 0; A < Floor.NumA; ++A) for (int32 B = 0; B < Floor.NumB; ++B)
			{
				if (Floor.At(A, B) < Band * Length) Touch.Include(FIntPoint(A, B));
			}
			const FIntPoint Span = Touch.Max.X >= Touch.Min.X ? Touch.Max - Touch.Min : FIntPoint(0, 0);
			if (Span.X < 1 || Span.Y < 1 || Span.X < 0.4 * (Floor.NumA - 1) || Span.Y < 0.4 * (Floor.NumB - 1)) continue;
			// Nothing may touch the ground on the middle lines between the wheels.
			for (TArray<FIntPoint>& Cells : Corner) Cells.Reset();
			bool bApart = true;
			for (int32 A = Touch.Min.X; A <= Touch.Max.X && bApart; ++A) for (int32 B = Touch.Min.Y; B <= Touch.Max.Y; ++B)
			{
				if (Floor.At(A, B) >= Band * Length) continue;
				const double Fa = double(A - Touch.Min.X) / Span.X - 0.5, Fb = double(B - Touch.Min.Y) / Span.Y - 0.5;
				if (FMath::Abs(Fa) < 0.1 || FMath::Abs(Fb) < 0.1) { bApart = false; break; }
				Corner[(Fa > 0.0 ? 2 : 0) + (Fb > 0.0 ? 1 : 0)].Add(FIntPoint(A, B));
			}
			if (!bApart || Corner[0].IsEmpty() || Corner[1].IsEmpty() || Corner[2].IsEmpty() || Corner[3].IsEmpty()) continue;
			for (const bool bAlongA : { true, false })
			{
				int32 Round = 0;
				for (int32 C = 0; C < 4; ++C)
				{
					// The outermost contact along the vehicle: a truck's two rear axles are two contacts.
					TArray<bool> Has;
					Has.Init(false, bAlongA ? Floor.NumA : Floor.NumB);
					const bool bLowEnd = bAlongA ? C < 2 : C % 2 == 0;
					int32 From = bLowEnd ? MAX_int32 : -1;
					for (const FIntPoint& P : Corner[C])
					{
						const int32 Along = bAlongA ? P.X : P.Y;
						Has[Along] = true;
						From = bLowEnd ? FMath::Min(From, Along) : FMath::Max(From, Along);
					}
					int32 To = From;
					for (const int32 Step = bLowEnd ? 1 : -1; Has.IsValidIndex(To + Step) && Has[To + Step];) To += Step;
					const int32 First = FMath::Min(From, To), Last = FMath::Max(From, To);
					int32 Near = MAX_int32, Far = -1;
					for (const FIntPoint& P : Corner[C])
					{
						const int32 Along = bAlongA ? P.X : P.Y, Across = bAlongA ? P.Y : P.X;
						if (Along < First || Along > Last) continue;
						Near = FMath::Min(Near, Across);
						Far = FMath::Max(Far, Across);
					}
					Round += IsRound(Floor, bAlongA, First, Last, Near, Far, Length) ? 1 : 0;
				}
				Best = FMath::Max(Best, Round);
			}
		}
		return Best;
	}
}

OsdsCarUpright::FChoice OsdsCarUpright::Choose(TConstArrayView<FPart> Parts)
{
	using namespace OsdsCarUprightPrivate;
	FBox All(ForceInit);
	FVector TyreSum = FVector::ZeroVector;
	int64 TyrePoints = 0;
	for (const FPart& Part : Parts)
	{
		for (const uint32 I : Part.Indices)
		{
			// A broken file: no grid can be laid over an endless model.
			if (Part.Positions[I].ContainsNaN()) return { ESide::PlusY, TEXT("a position is not a finite number") };
			All += Part.Positions[I];
		}
		if (!Part.bTyre) continue;
		for (const FVector& P : Part.Positions) TyreSum += P;
		TyrePoints += Part.Positions.Num();
	}
	const double Length = All.IsValid ? All.GetSize().GetMax() : 0.0;
	if (!(Length > 0.0)) return { ESide::PlusY, TEXT("nothing to look at") };

	ESide Side;
	if (FromNamedWheels(Parts, All, Side)) return { Side, TEXT("four named wheels") };
	if (FromTyres(Parts, All, Side)) return { Side, TEXT("tyre surfaces") };

	// By shape. A file that follows the standard is done after its own up axis.
	const TCHAR* const Stands = TEXT("four round tyres on the ground");
	const double Cell = Length / GridCells;
	int32 Tyres[int32(ESide::Count)];
	for (const int32 Axis : { 1, 2, 0 })
	{
		FFloor Low, High;
		Look(Parts, All, Axis, Cell, Low, High);
		Tyres[int32(SideOf(Axis, true))] = RoundTyres(Low, GridCells);
		Tyres[int32(SideOf(Axis, false))] = RoundTyres(High, GridCells);
		if (Axis == 1 && Tyres[int32(ESide::PlusY)] >= 3) return { ESide::PlusY, Stands };
	}
	if (Tyres[int32(ESide::PlusY)] < 0)
	{
		ESide Best = ESide::PlusZ;
		for (int32 I = int32(ESide::PlusZ); I < int32(ESide::Count); ++I) if (Tyres[I] > Tyres[int32(Best)]) Best = ESide(I);
		if (Tyres[int32(Best)] >= 3) return { Best, Stands };
	}
	if (TyrePoints > 0 && TyreSum.Y / TyrePoints > All.GetCenter().Y) return { ESide::MinusY, TEXT("no clear wheels, but tyre surfaces on top") };
	return { ESide::PlusY, TEXT("no clear wheels: the file's own up") };
}

FQuat OsdsCarUpright::TurnFor(ESide Up)
{
	const FQuat Over(FVector(1, 0, 0), UE_DOUBLE_PI);
	switch (Up)
	{
	case ESide::MinusY: return Over;
	case ESide::PlusZ: return FQuat(FVector(1, 0, 0), -UE_DOUBLE_HALF_PI);
	case ESide::MinusZ: return Over * FQuat(FVector(1, 0, 0), -UE_DOUBLE_HALF_PI);
	case ESide::MinusX: return FQuat(FVector(0, 0, -1), UE_DOUBLE_HALF_PI);
	case ESide::PlusX: return Over * FQuat(FVector(0, 0, -1), UE_DOUBLE_HALF_PI);
	default: return FQuat::Identity;
	}
}

OsdsCarUpright::ESide OsdsCarUpright::Shortest(const FVector& Size)
{
	if (Size.X < Size.Y && Size.X <= Size.Z) return ESide::MinusX;
	return Size.Z < Size.Y && Size.Z < Size.X ? ESide::PlusZ : ESide::PlusY;
}

const TCHAR* OsdsCarUpright::ToString(ESide Up)
{
	return OsdsCarUprightPrivate::Names[FMath::Clamp(int32(Up), 0, int32(ESide::Count) - 1)];
}

bool OsdsCarUpright::FromString(const FString& Text, ESide& OutUp)
{
	for (int32 I = 0; I < int32(ESide::Count); ++I)
	{
		if (Text.Equals(OsdsCarUprightPrivate::Names[I], ESearchCase::IgnoreCase)) { OutUp = ESide(I); return true; }
	}
	return false;
}
