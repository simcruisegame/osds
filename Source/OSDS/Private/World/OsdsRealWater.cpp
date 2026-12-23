// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsRealWater.h"

#include <atomic>

#include "Engine/World.h"
#include "EngineUtils.h"
#include "Environment/OsdsEnvironment.h"
#include "Environment/OsdsEnvironmentSubsystem.h"
#include "GameFramework/Pawn.h"
#include "GameFramework/PlayerController.h"
#include "Gameplay/OsdsGameMode.h"
#include "HAL/IConsoleManager.h"
#include "Knowledge/OsdsClimate.h"
#include "Live/OsdsLiveWorldSubsystem.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "Misc/CommandLine.h"
#include "Misc/Optional.h"
#include "Misc/Parse.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "World/OsdsCellContext.h"
#include "World/OsdsGeo.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include "World/OsdsWater.h"
#include "World/OsdsWorldStreamer.h"
#include "World/OsdsWorldSubsystem.h"
#include "World/OsdsWorldTile.h"

#if WITH_EDITOR
#include "Engine/Texture.h"
#include "Materials/MaterialExpressionConstant.h"
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionLocalPosition.h"
#include "Materials/MaterialExpressionPixelDepth.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionSceneDepthWithoutWater.h"
#include "Materials/MaterialExpressionSingleLayerWaterMaterialOutput.h"
#include "Materials/MaterialExpressionTextureCoordinate.h"
#include "Materials/MaterialExpressionTextureObjectParameter.h"
#include "Materials/MaterialExpressionTime.h"
#include "Materials/MaterialExpressionVectorParameter.h"
#include "Materials/MaterialExpressionVertexColor.h"
#include "Materials/MaterialExpressionWorldPosition.h"
#include "Rendering/OsdsShaderSafety.h"
#endif

DEFINE_LOG_CATEGORY_STATIC(LogOsdsRealWater, Log, All);

namespace
{
	TAutoConsoleVariable<int32> CVarRealWater(TEXT("osds.World.RealWater"), 1, // on since 4.4; not timed yet
		TEXT("Lakes, rivers and the sea you can see into, with waves by wind and size, foam, rain rings and ice, in new tiles: 1 on, 0 the painted sheet of before."), ECVF_Default);
	TAutoConsoleVariable<int32> CVarWake(TEXT("osds.World.RealWater.Wake"), 1,
		TEXT("Rings and foam where the car moves in water: 1 on, 0 off. Live."), ECVF_Default);

	/** A drawn game without the material (a package saved before it): the old water stays. */
	std::atomic<bool> bNoWaterMaterial{ false };

	struct FShorePiece { FVector2d A, B; };

	bool InsideRings(const TArray<TArray<FVector2d>>& Rings, const FVector2d& P)
	{
		bool bIn = false;
		for (const TArray<FVector2d>& Ring : Rings)
		{
			for (int32 i = 0, j = Ring.Num() - 1; i < Ring.Num(); j = i++)
			{
				const FVector2d& A = Ring[i];
				const FVector2d& B = Ring[j];
				if ((A.Y > P.Y) != (B.Y > P.Y) && P.X < (B.X - A.X) * (P.Y - A.Y) / (B.Y - A.Y) + A.X) bIn = !bIn;
			}
		}
		return bIn;
	}

	/** Calls Mark(index) for every point of a Stride x Stride grid inside the rings; grid point (i, j) stands at Start + (i, j) * Step. */
	template <typename TMark>
	void FillRings(const TArray<TArray<FVector2d>>& Rings, int32 Stride, double Start, double Step, TMark&& Mark)
	{
		TArray<double> Cuts;
		for (int32 j = 0; j < Stride; ++j)
		{
			const double Y = Start + j * Step;
			Cuts.Reset();
			for (const TArray<FVector2d>& Ring : Rings)
			{
				for (int32 i = 0, k = Ring.Num() - 1; i < Ring.Num(); k = i++)
				{
					const FVector2d& A = Ring[i];
					const FVector2d& B = Ring[k];
					if ((A.Y > Y) != (B.Y > Y)) Cuts.Add((B.X - A.X) * (Y - A.Y) / (B.Y - A.Y) + A.X);
				}
			}
			Cuts.Sort();
			for (int32 c = 0; c + 1 < Cuts.Num(); c += 2)
			{
				const int32 I0 = FMath::Max(0, FMath::CeilToInt32((Cuts[c] - Start) / Step)), I1 = FMath::Min(Stride - 1, FMath::FloorToInt32((Cuts[c + 1] - Start) / Step));
				for (int32 i = I0; i <= I1; ++i) Mark(j * Stride + i);
			}
		}
	}

	struct FWaters
	{
		TArray<const FOsdsLandPolygon*> Polygons;
		TArray<FBox2d> Bounds;
		/** The lines where the map piece (four tiles a side) and its margin end: the water goes on behind them. */
		FBox2d Cut;

		explicit FWaters(const FOsdsTileData& Data)
		{
			constexpr double Margin = 1.0 / 16.0;
			const FVector2d Corner(-static_cast<double>(((Data.Id.X % 4) + 4) % 4), -static_cast<double>(((Data.Id.Y % 4) + 4) % 4));
			Cut = FBox2d(Corner - FVector2d(Margin, Margin), Corner + FVector2d(4.0 + Margin, 4.0 + Margin));
			for (const FOsdsLandPolygon& L : Data.Land)
			{
				if (!OsdsWater::IsDrawn(OsdsWater::ReasonFor(L))) continue;
				FBox2d Box(ForceInit);
				for (const TArray<FVector2d>& Ring : L.Rings) for (const FVector2d& P : Ring) Box += P;
				Polygons.Add(&L);
				Bounds.Add(Box);
			}
		}

		bool Has(const FVector2d& P) const
		{
			for (int32 k = 0; k < Polygons.Num(); ++k) if (Bounds[k].IsInsideOrOn(P) && InsideRings(Polygons[k]->Rings, P)) return true;
			return false;
		}

		bool OnCut(const FVector2d& A, const FVector2d& B) const
		{
			constexpr double Eps = 1.0e-4;
			auto On = [&](double P, double Q, double Line) { return FMath::Abs(P - Line) < Eps && FMath::Abs(Q - Line) < Eps; };
			return On(A.X, B.X, Cut.Min.X) || On(A.X, B.X, Cut.Max.X) || On(A.Y, B.Y, Cut.Min.Y) || On(A.Y, B.Y, Cut.Max.Y);
		}

		/** The real shores within ReachUnit of the tile, in short pieces (tile units): no map cuts, no lines between two pieces of one water. */
		TArray<FShorePiece> Shores(double SideM, double ReachUnit) const
		{
			TArray<FShorePiece> Out;
			const FBox2d Near(FVector2d(-ReachUnit, -ReachUnit), FVector2d(1.0 + ReachUnit, 1.0 + ReachUnit));
			for (const FOsdsLandPolygon* L : Polygons)
			for (const TArray<FVector2d>& Ring : L->Rings)
			for (int32 i = 0, k = Ring.Num() - 1; i < Ring.Num(); k = i++)
			{
				const FVector2d A = Ring[k], B = Ring[i];
				FBox2d Box(ForceInit);
				Box += A; Box += B;
				if (!Near.Intersect(Box) || OnCut(A, B)) continue;
				const double Length = FVector2d::Distance(A, B);
				if (Length < 1.0e-9) continue;
				const FVector2d Across = FVector2d(-(B - A).Y, (B - A).X) / Length * (0.4 / SideM);
				// Pieces from the segment's own start: every tile cuts it at the same points.
				const int32 Pieces = FMath::Clamp(FMath::CeilToInt32(Length * SideM / 8.0), 1, 4096);
				for (int32 p = 0; p < Pieces; ++p)
				{
					const FVector2d P = A + (B - A) * (static_cast<double>(p) / Pieces), Q = A + (B - A) * (static_cast<double>(p + 1) / Pieces);
					FBox2d Small(ForceInit);
					Small += P; Small += Q;
					if (!Near.Intersect(Small)) continue;
					const FVector2d Mid = (P + Q) * 0.5;
					if (Polygons.Num() > 1 && Has(Mid + Across) && Has(Mid - Across)) continue;
					Out.Add({ P, Q });
				}
			}
			return Out;
		}
	};

	double ToPiece(const FVector2d& P, const FShorePiece& S)
	{
		const FVector2d D = S.B - S.A;
		const double L2 = D.SizeSquared();
		const double T = L2 > 0.0 ? FMath::Clamp(FVector2d::DotProduct(P - S.A, D) / L2, 0.0, 1.0) : 0.0;
		return FVector2d::Distance(P, S.A + D * T);
	}

	TArray<float> Distances(const FWaters& Waters, double SideM, int32 N, double MaxM)
	{
		const int32 Stride = N + 1;
		const double Reach = MaxM / SideM;
		TArray<float> Out;
		Out.Init(static_cast<float>(MaxM), Stride * Stride);
		for (const FShorePiece& S : Waters.Shores(SideM, Reach))
		{
			const int32 I0 = FMath::Max(0, FMath::FloorToInt32((FMath::Min(S.A.X, S.B.X) - Reach) * N)), I1 = FMath::Min(N, FMath::CeilToInt32((FMath::Max(S.A.X, S.B.X) + Reach) * N));
			const int32 J0 = FMath::Max(0, FMath::FloorToInt32((FMath::Min(S.A.Y, S.B.Y) - Reach) * N)), J1 = FMath::Min(N, FMath::CeilToInt32((FMath::Max(S.A.Y, S.B.Y) + Reach) * N));
			for (int32 j = J0; j <= J1; ++j)
			for (int32 i = I0; i <= I1; ++i)
			{
				float& D = Out[j * Stride + i];
				D = FMath::Min(D, static_cast<float>(ToPiece(FVector2d(i, j) / N, S) * SideM));
			}
		}
		TBitArray<> Wet(false, Stride * Stride);
		for (const FOsdsLandPolygon* L : Waters.Polygons) FillRings(L->Rings, Stride, 0.0, 1.0 / N, [&Wet](int32 K) { Wet[K] = true; });
		for (int32 K = 0; K < Out.Num(); ++K) if (!Wet[K]) Out[K] = -Out[K];
		return Out;
	}

	/** 4 x area / edge: the side of a square lake, twice the width of a river. */
	double FetchOf(const FWaters& Waters, const FOsdsLandPolygon& L, double SideM)
	{
		double Area = 0.0, Edge = 0.0;
		for (const TArray<FVector2d>& Ring : L.Rings)
		{
			for (int32 i = 0, k = Ring.Num() - 1; i < Ring.Num(); k = i++)
			{
				if (Waters.OnCut(Ring[k], Ring[i]) && FVector2d::Distance(Ring[k], Ring[i]) > 1.0e-9) return OsdsRealWater::OpenM;
				Area += 0.5 * (Ring[k].X * Ring[i].Y - Ring[i].X * Ring[k].Y);
				Edge += FVector2d::Distance(Ring[k], Ring[i]);
			}
		}
		return Edge > 0.0 ? FMath::Clamp(4.0 * FMath::Abs(Area) / Edge * SideM, 2.0, OsdsRealWater::OpenM) : 2.0;
	}

	FLinearColor KindOf(const FOsdsLandPolygon& L, double FetchM)
	{
		if (OsdsWater::ReasonFor(L) == EOsdsWaterReason::Sea) return FLinearColor(1.f, 0.f, 0.f, 1.f);
		if (L.Class == TEXT("river") || L.Class == TEXT("canal") || L.Class == TEXT("stream")) return FLinearColor(0.f, 1.f, 0.f, 1.f);
		if (L.Class == TEXT("pond") || FetchM < 80.0) return FLinearColor(0.f, 0.f, 1.f, 1.f);
		return FLinearColor(0.f, 0.f, 0.f, 1.f);
	}
}

bool OsdsRealWater::IsOn()
{
	return CVarRealWater.GetValueOnAnyThread() != 0 && !bNoWaterMaterial.load(std::memory_order_relaxed);
}

OsdsRealWater::FSurvey OsdsRealWater::Survey(const FOsdsTileData& Data, double SideM, int32 Cells)
{
	FSurvey Out;
	const FWaters Waters(Data);
	if (Cells <= 0 || SideM <= 0.0 || Waters.Polygons.IsEmpty()) return Out;
	Out.Cells = Cells;
	Out.ShoreM = Distances(Waters, SideM, Cells, ReachM);

	// Kinds and widths on a grid a little wider than the tile, then their mean over about 25 m.
	const int32 Blur = FMath::Max(1, FMath::RoundToInt32(25.0 / (SideM / Cells)));
	const int32 Stride = Cells + 1, Wide = Stride + 2 * Blur;
	TArray<FLinearColor> Kind;
	TArray<float> Fetch;
	Kind.SetNumZeroed(Wide * Wide);
	Fetch.SetNumZeroed(Wide * Wide);
	for (const FOsdsLandPolygon* L : Waters.Polygons)
	{
		const float F = static_cast<float>(FetchOf(Waters, *L, SideM));
		const FLinearColor K = KindOf(*L, F);
		FillRings(L->Rings, Wide, -static_cast<double>(Blur) / Cells, 1.0 / Cells, [&](int32 I) { Kind[I] = K; Fetch[I] = FMath::Max(Fetch[I], F); });
	}
	Out.Kind.SetNumUninitialized(Stride * Stride);
	Out.FetchM.SetNumUninitialized(Stride * Stride);
	for (int32 j = 0; j < Stride; ++j)
	for (int32 i = 0; i < Stride; ++i)
	{
		FLinearColor K(0.f, 0.f, 0.f, 0.f);
		float F = 0.f;
		for (int32 dj = 0; dj <= 2 * Blur; ++dj)
		for (int32 di = 0; di <= 2 * Blur; ++di)
		{
			const int32 At = (j + dj) * Wide + i + di;
			if (Fetch[At] <= 0.f) continue;
			K += Kind[At];
			F += Fetch[At];
		}
		const float Share = K.A > 0.f ? 1.f / K.A : 0.f; // each water point brought A = 1
		Out.Kind[j * Stride + i] = FLinearColor(K.R * Share, K.G * Share, K.B * Share, 1.f);
		Out.FetchM[j * Stride + i] = K.A > 0.f ? F * Share : 20.f;
	}
	return Out;
}

TArray<float> OsdsRealWater::ShoreDistance(const FOsdsTileData& Data, double SideM, int32 N, double MaxM)
{
	FWaters Waters(Data);
	if (N <= 0 || SideM <= 0.0) return TArray<float>();
	// A brook narrower than two ground cells can fall between the grid's corners and get no sheet: it stays painted on the ground.
	const double NarrowM = 2.0 * SideM / N;
	for (int32 k = Waters.Polygons.Num() - 1; k >= 0; --k)
	{
		if (FetchOf(Waters, *Waters.Polygons[k], SideM) >= 2.0 * NarrowM) continue; // twice a river's width
		Waters.Polygons.RemoveAt(k);
		Waters.Bounds.RemoveAt(k);
	}
	if (Waters.Polygons.IsEmpty()) return TArray<float>();
	return Distances(Waters, SideM, N, FMath::Min(MaxM, ReachM));
}

void OsdsRealWater::BuildMesh(const FOsdsTileBuild& Build, const FSurvey& Survey, FOsdsMeshData& Out)
{
	const int32 W = Build.WaterCells;
	if (W <= 0 || Survey.Cells != W || Build.WaterLevels.Num() != W * W || Build.TerrainN <= 0) return;
	const int32 Step = FMath::DivideAndRoundUp(Build.TerrainN, W), Stride = W + 1;
	const double Cell = Build.TileSizeM / Build.TerrainN;
	TArray<int32> Corner; // the last vertex made at each corner: shared while the level is the same
	Corner.Init(INDEX_NONE, Stride * Stride);
	auto Vertex = [&](int32 I, int32 J, double Z)
	{
		const int32 K = J * Stride + I;
		const FVector P(FMath::Min(I * Step, Build.TerrainN) * Cell * 100.0, FMath::Min(J * Step, Build.TerrainN) * Cell * 100.0, Z * 100.0);
		if (Corner[K] != INDEX_NONE && FMath::IsNearlyEqual(Out.Positions[Corner[K]].Z, P.Z, 0.01)) return Corner[K];
		return Corner[K] = Out.Add(P, FVector::UpVector, Survey.Kind[K], FVector2D(Survey.ShoreM[K], Survey.FetchM[K]), FVector2D::ZeroVector);
	};
	for (int32 j = 0; j < W; ++j)
	for (int32 i = 0; i < W; ++i)
	{
		const float Z = Build.WaterLevels[j * W + i];
		if (Z < -1.0e5f) continue;
		const int32 A = Vertex(i, j, Z), B = Vertex(i + 1, j, Z), C = Vertex(i + 1, j + 1, Z), D = Vertex(i, j + 1, Z);
		Out.Quad(A, B, C, D, FVector::UpVector);
	}
}

float OsdsRealWater::GroundAlpha(double ShoreM, bool bUnderWater)
{
	if (bUnderWater) return 0.f;
	return static_cast<float>(0.5 + 0.5 * FMath::Clamp((-ShoreM - 0.5) / 2.5, 0.0, 1.0));
}

double OsdsRealWater::LookDepthM(double ShoreM, double SeaShare)
{
	return BedM + FMath::Max(ShoreM, 0.0) * FMath::Lerp(1.0 / 8.0, 1.0 / 20.0, SeaShare);
}

double OsdsRealWater::Shelter(double FetchM)
{
	return FMath::Lerp(0.35, 1.0, FMath::Clamp(FetchM / 600.0, 0.0, 1.0));
}

double OsdsRealWater::WaveHeightM(double WindMs, double FetchM)
{
	const double U = FMath::Max(WindMs, 0.0) * Shelter(FetchM);
	return FMath::Min(0.0016 * U * FMath::Sqrt(FMath::Max(FetchM, 0.0) / 9.81), 0.22 * U * U / 9.81);
}

double OsdsRealWater::PeakLengthM(double WindMs, double FetchM)
{
	const double U = FMath::Max(WindMs * Shelter(FetchM), 0.1);
	const double Omega = 22.0 * FMath::Pow(9.81 * 9.81 / (U * FMath::Max(FetchM, 1.0)), 1.0 / 3.0);
	return UE_DOUBLE_TWO_PI * 9.81 / (Omega * Omega);
}

double OsdsRealWater::IceBelowC(uint8 Koppen, int32 Month, double LatDeg)
{
	const FString Code = OsdsClimate::KoppenCode(Koppen);
	const bool bPolar = Code.StartsWith(TEXT("E"));
	if (Code.IsEmpty() || (!bPolar && !Code.StartsWith(TEXT("D")))) return NoIce;
	const int32 M = LatDeg >= 0.0 ? Month : (Month + 5) % 12 + 1; // northern months
	const TCHAR Third = Code.Len() > 2 ? Code[2] : TEXT('c');
	if (bPolar || Third == TEXT('c') || Third == TEXT('d')) return M == 12 || M <= 4 ? 4.0 : M == 11 || M == 5 ? -3.0 : NoIce;
	if (Third == TEXT('b')) return M <= 2 ? 3.0 : M == 12 || M == 3 ? -3.0 : NoIce;
	return M <= 2 ? -3.0 : NoIce; // hot summers (Chicago, Omaha): ice comes and goes with the cold
}

double OsdsRealWater::SeaSecchiM(double LatDeg)
{
	return FMath::Lerp(8.0, 3.0, FMath::Clamp((FMath::Abs(LatDeg) - 27.0) / 5.0, 0.0, 1.0));
}

#if WITH_EDITOR
namespace
{
	template <typename T>
	T* AddExpression(UMaterial* Material)
	{
		T* Expression = NewObject<T>(Material);
		Material->GetExpressionCollection().AddExpression(Expression);
		return Expression;
	}
	void AddInput(UMaterialExpressionCustom* Custom, const TCHAR* Name, UMaterialExpression* Expression, int32 OutputIndex = 0)
	{
		FCustomInput Input;
		Input.InputName = Name;
		Input.Input.Connect(OutputIndex, Expression);
		Custom->Inputs.Add(Input);
	}
	UMaterialExpression* Scalar(UMaterial* Material, const TCHAR* Name, float Default)
	{
		UMaterialExpressionScalarParameter* P = AddExpression<UMaterialExpressionScalarParameter>(Material);
		P->ParameterName = Name;
		P->DefaultValue = Default;
		return P;
	}
	UMaterialExpression* Vector(UMaterial* Material, const TCHAR* Name, const FLinearColor& Default)
	{
		UMaterialExpressionVectorParameter* P = AddExpression<UMaterialExpressionVectorParameter>(Material);
		P->ParameterName = Name;
		P->DefaultValue = Default;
		return P;
	}

	// Metres. p carries the tile's anchor: across a tile border it jumps by whole 1664 m, so every wave has a whole number of
	// turns in 1664 m (kq) and every noise a whole number of repeats. The noise is the ground's field noise (mean 0.5).
	const TCHAR* RealWaterCode = TEXT(R"HLSL(
struct FRW
{
	uint2 Pcg(uint2 v)
	{
		v = v * 1664525u + 1013904223u;
		v.x += v.y * 1664525u; v.y += v.x * 1664525u;
		v = v ^ (v >> 16u);
		v.x += v.y * 1664525u; v.y += v.x * 1664525u;
		v = v ^ (v >> 16u);
		return v;
	}
	float2 Hash(float2 c) { return float2(Pcg(uint2(int2(c))) >> 8u) * (1.0 / 16777216.0); }
	// Smooth random hills, n cells in 1664 m: broader than the field noise can go.
	float Hills(float2 p, float n, float2 drift)
	{
		float2 q = p * (n / 1664.0) + drift, i = floor(q), f = q - i;
		f = f * f * (3.0 - 2.0 * f);
		float2 a = i - floor(i / n) * n, b = i + 1.0; b -= floor(b / n) * n;
		return lerp(lerp(Hash(a).x, Hash(float2(b.x, a.y)).x, f.x), lerp(Hash(float2(a.x, b.y)).x, Hash(b).x, f.x), f.y);
	}
	float4 Noise(Texture2D T, SamplerState S, float2 p, float2 dx, float2 dy, float repeats, float2 drift)
	{
		float s = repeats / 1664.0;
		return T.SampleGrad(S, p * s + frac(drift), dx * s, dy * s);
	}
};
const float TAU = 6.2831853;
FRW rw;
float2 p = LP.xy * 0.01 + Anchor.xy;
float2 dx = ddx(p), dy = ddy(p);
float fpx = max(max(length(dx), length(dy)), 1e-4);
float shore = max(UV0.x, 0.0), fetch = max(UV0.y, 2.0);
float sea = saturate(VC.r), river = saturate(VC.g), pond = saturate(VC.b), lake = saturate(1.0 - sea - river - pond);
// The real water under this pixel, straight down (m): the bed, or a car standing in it.
float under = max((Behind / max(Depth, 1.0) - 1.0) * -(CR.z - ResolvedView.TranslatedWorldCameraOrigin.z), 0.0) * 0.01;

// ---- waves
float shelter = lerp(0.35, 1.0, saturate(fetch / 600.0));
float U = Wind.z * shelter;
float hs = min(0.0016 * U * sqrt(fetch / 9.81), 0.0224 * U * U);
hs = lerp(hs, SeaWave.z, sea);
float om = 22.0 * pow(96.24 / (max(U, 0.1) * fetch), 0.33333);
float peak = lerp(TAU * 9.81 / (om * om), max(SeaWave.w, 1.0), sea);
// Slope variance by the wind (Cox and Munk 1954: 0.00512 U), shared evenly over the 12.5 octaves from 60 m to 1 cm.
float octave = 0.00512 * max(U - 0.6, 0.0) / 12.5;
float gust = rw.Hills(p, 52.0, -Wind.xy * Time * 0.05);        // cat's paws, about 32 m, going 1.6 m/s
float gust2 = rw.Hills(p, 13.0, -Wind.xy * Time * 0.016 + 5.0); // and 130 m
// Real crests are short: each wave's phase wanders by up to a turn over some of its lengths, so no crest runs on and nothing weaves.
float wander6 = rw.Hills(p, 277.0, -Wind.xy * Time * 0.06 + 11.0);
float4 wander1 = rw.Noise(FieldNoise, FieldNoiseSampler, p, dx, dy, 4.0, -Wind.xy * Time * 0.0006);
float paws = 0.35 + 0.8 * gust + 0.5 * gust2;
float2 grad = float2(0.0, 0.0);
float rest = octave * 2.6; // under 6 cm: only roughness
const int N = 14;
float2 turn = frac(p / 1664.0); // whole turns drop out before the product: a float has no digits for 27000 of them
int shown = clamp((int)Waves, 4, N);
for (int i = 0; i < N; i++)
{
	float L = 0.06 * pow(1.62, float(N - 1 - i)); // 32 m down to 6 cm
	float active = saturate(2.2 - 1.5 * L / peak);
	if (active <= 0.0) continue;
	float spread = (frac(float(i) * 0.61803 + 0.21) * 2.0 - 1.0) * lerp(0.55, 1.35, float(i) / float(N));
	float2 base = normalize(lerp(Wind.xy, SeaWave.xy, sea * saturate(L / 4.0 - 0.5)) + float2(1e-4, 0.0));
	float cs = cos(spread), sn = sin(spread);
	float2 dir = float2(base.x * cs - base.y * sn, base.x * sn + base.y * cs);
	float2 kq = round(dir * (1664.0 / L));             // whole turns a period
	float turns = max(length(kq), 1.0) / 1664.0;       // a metre
	float k = TAU * turns;
	// Gravity, and surface tension under about 2 cm (7.3e-5 m3/s2).
	float w = sqrt(9.81 * k + 7.3e-5 * k * k * k) / TAU;
	float var = octave * 0.696 * active;                // log2(1.62) octaves
	// The sea's own swell: its height over its length sets the long waves.
	float swell = 3.14159 * SeaWave.z / max(peak, 1.0);
	var = lerp(var, max(var, swell * swell * 0.30 * active), sea * saturate(L / 3.0));
	var *= L < 1.5 ? paws : 1.0;
	float foot = abs(dot(kq, dx)) / 1664.0 + abs(dot(kq, dy)) / 1664.0; // turns a pixel
	float seen = saturate(1.6 - 4.0 * foot) * (i < shown ? 1.0 : 0.0);
	rest += var * (1.0 - seen * seen);
	float wander = L > 3.0 ? 1.6 * gust - 1.3 * gust2 : (L > 0.8 ? 1.9 * wander6 : 3.2 * dot(wander1, float4(i % 2, (i + 1) % 2, 0.5, 0.0)));
	wander *= (i % 3 == 0) ? -1.0 : 1.0;
	float ph = TAU * (dot(frac(kq * turn), float2(1.0, 1.0)) - frac(Time * w) + frac(float(i) * 0.7548) + wander);
	grad += (kq / max(length(kq), 1.0)) * (sqrt(2.0 * var) * seen * cos(ph));
}
// Waves die out in the last centimetres over the ground.
float shallow = saturate(under / 0.12);
grad *= lerp(0.35, 1.0, shallow);
)HLSL" /* MSVC's cap */ R"HLSL(
// ---- rain rings: one drop at a time in each cell, two sizes of cell
float rain = saturate(Wind.w);
if (rain > 0.0)
{
	float near = saturate(2.0 - fpx / 0.02);
	if (near > 0.0)
	{
		for (int r = 0; r < 3; r++)
		{
			float cell = r == 0 ? 0.52 : (r == 1 ? 0.325 : 0.208);                // 3200, 5120 and 8000 cells in 1664 m
			float2 q = p / cell + float2(0.37, 0.71) * r;
			float2 id = floor(q);
			float2 key = id - floor(id / round(1664.0 / cell)) * round(1664.0 / cell) + 9000.0 * r;
			float2 h = rw.Hash(key);
			float t = Time * 1.3 + h.x;
			float2 h2 = rw.Hash(key + float2(floor(t) - floor(floor(t) / 997.0) * 997.0, 31.0));
			float age = frac(t);
			float2 d = (q - id - (0.3 + 0.4 * h2)) * cell;
			float dist = length(d), front = age * 0.30 * cell;
			float ring = (dist - front) / 0.018;
			float amp = 0.42 * near * (1.0 - age) * (1.0 - age) * exp(-ring * ring) * step(h2.x, rain);
			grad += d / max(dist, 1e-3) * amp * cos(ring * 2.6);
		}
	}
	rest += 0.004 * rain * (1.0 - 0.5 * near);
}
// ---- the car: rings from where it was, each growing and dying out
float wakeFoam = 0.0, hole = 0.0;
if (WakeOn > 0.5)
{
	float4 T[8] = { Trail0, Trail1, Trail2, Trail3, Trail4, Trail5, Trail6, Trail7 };
	float2 here = LP.xy * 0.01;
	for (int c = 0; c < 8; c++)
	{
		if (T[c].w <= 0.0) continue;
		float2 d = here - T[c].xy;
		float dist = length(d), age = T[c].z;
		float front = 0.9 + 0.8 * age, wide = 0.7 + 0.35 * age;
		float off = (dist - front) / wide;
		float amp = 0.30 * T[c].w * exp(-age * 0.45) * exp(-off * off) / (1.0 + 0.25 * dist);
		grad += d / max(dist, 0.05) * amp * cos(TAU * (dist / 0.85 - age * 1.36)) * saturate(2.0 - fpx / 0.2);
		wakeFoam = max(wakeFoam, T[c].w * exp(-age * 0.9) * saturate(1.9 - dist));
		hole = max(hole, saturate(3.0 - dist) * saturate(T[c].w * 100.0) * saturate((9.0 - age) / 3.0)); // it closes slowly, never at once
	}
}

// ---- foam: a lace at the water's edge, surf on the sea, white caps in a strong wind
float4 lace = rw.Noise(FieldNoise, FieldNoiseSampler, p, dx, dy, 13.0, -Wind.xy * Time * 0.002);
float4 fine = rw.Noise(FieldNoise, FieldNoiseSampler, p, dx, dy, 53.0, Wind.yx * Time * 0.003);
float web = saturate(1.0 - abs(lace.r - 0.5) * 7.0) * 0.6 + saturate(1.0 - abs(fine.g - 0.5) * 7.0) * 0.55;
// Two fixed beats, mixed: a beat that follows the waves' length would race through thousands of turns whenever the wind changes.
float swash = 0.5 + 0.5 * lerp(sin(TAU * (frac(Time / 3.0) + 2.0 * lace.b)), sin(TAU * (frac(Time / 7.0) + 2.0 * lace.b)), saturate(peak / 12.0));
float edge = saturate(1.0 - under / (0.02 + 0.9 * hs * (0.5 + 0.7 * swash)));
float foam = edge * saturate(hs * 9.0) * saturate(0.35 + web);
float surf = sin(TAU * (shore / 8.5 + frac(Time / 7.0) + 0.9 * lace.g));
foam = max(foam, sea * saturate(hs * 1.3) * saturate(1.0 - shore / 26.0) * smoothstep(0.35, 0.95, surf) * saturate(web * 1.4));
float caps = 3.84e-6 * pow(max(U, 0.01), 3.41) * saturate(fetch / 1000.0);       // Monahan and O'Muircheartaigh 1980
foam = max(foam, saturate((lace.a - (0.80 - 3.0 * caps)) * 14.0) * saturate(caps * 160.0) * saturate(0.3 + web));
foam = max(foam, wakeFoam * saturate(0.25 + web));
foam = saturate(foam) * 0.85;

// ---- ice: still water only
float still = (1.0 - sea) * (1.0 - river) * saturate(2.0 - fetch / 1400.0);
float frost = saturate((IceBelowC - AirC) / 3.0) * still;
float ice = 0.0, snowOn = 0.0;
if (frost > 0.0)
{
	// Its own noise, standing still: the foam's and the gusts' drift with the wind, and ice does not.
	float4 floes = rw.Noise(FieldNoise, FieldNoiseSampler, p, dx, dy, 13.0, float2(0.37, 0.59));
	float broad = rw.Hills(p, 13.0, float2(31.0, 57.0));
	ice = saturate((frost * 1.6 - 0.6 * floes.b - 0.4 * broad) * 5.0) * (1.0 - hole);
	snowOn = smoothstep(0.35, 0.62, floes.g * 0.6 + rw.Hills(p, 52.0, float2(17.0, 43.0)) * 0.4);
}

// ---- how the water takes up light: Kd = 1.7 / Secchi depth (Poole and Atkins 1929). Secchi: lake 1.4 m (US mean 1.57 natural,
// 1.18 made, EPA lakes survey 2007), pond 0.8, river 0.6 (estimates), sea by its place. rgb: what each kind takes more or less of,
// and the share it throws back (estimates).
float3 ext = lake * (1.7 / 1.4) * float3(1.35, 0.85, 1.15) + pond * (1.7 / 0.8) * float3(1.1, 0.85, 1.4)
	+ river * (1.7 / 0.6) * float3(1.0, 0.9, 1.35) + sea * (1.7 / max(SeaSecchi, 0.5)) * float3(2.2, 0.8, 0.7);
float3 back = lake * float3(0.12, 0.26, 0.17) + pond * float3(0.20, 0.27, 0.10) + river * float3(0.30, 0.29, 0.15) + sea * float3(0.05, 0.20, 0.26);
// The bed is 0.6 m down everywhere; away from the shore the water looks as deep as it would be there.
ext *= (0.6 + shore * lerp(0.125, 0.05, sea)) / 0.6;
// Air in the water behind a car.
back = lerp(back, float3(0.45, 0.50, 0.45), 0.5 * saturate(wakeFoam));
Scatter = ext * back * 0.01;
Absorb = ext * (1.0 - back) * 0.01;

grad *= 1.0 - ice;
Nrm = normalize(float3(-grad, 1.0));
// What is too fine to draw is roughness: alpha squared is the slope variance (Beckmann), roughness its root.
Roughness = clamp(sqrt(sqrt(max(rest, 0.0))), 0.03, 0.38);
float3 iceCol = lerp(float3(0.10, 0.14, 0.15), float3(0.62, 0.66, 0.70), snowOn); // dark clear ice under wind-blown snow
float3 white = float3(0.62, 0.65, 0.64) * lerp(0.8, 1.1, fine.r);
float3 top = lerp(iceCol, white, saturate(foam * (1.0 - ice)));
Cover = saturate(max(foam * (1.0 - ice), ice * 0.96));
Roughness = lerp(Roughness, lerp(0.65, lerp(0.18, 0.75, snowOn), ice), Cover);
if (IdView > 0.5) { Cover = 1.0; return float3(0.0, 0.0, 0.6); }
return top;
)HLSL");

	UMaterial* BuildRealWater()
	{
		UTexture* DefaultTexture = LoadObject<UTexture>(nullptr, TEXT("/Engine/EngineResources/DefaultTexture.DefaultTexture"));
		UMaterial* Material = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsRealWaterBuild"), RF_Transient);
		Material->BlendMode = BLEND_Opaque;
		Material->SetShadingModel(MSM_SingleLayerWater);
		Material->bTangentSpaceNormal = false;
		Material->RefractionMethod = RM_PixelNormalOffset; // only the waves bend the view: flat water shows the bed where it is
		UMaterialEditorOnlyData* Data = Material->GetEditorOnlyData();

		UMaterialExpressionCustom* Custom = AddExpression<UMaterialExpressionCustom>(Material);
		Custom->Description = TEXT("OSDS real water");
		Custom->OutputType = CMOT_Float3;
		Custom->Inputs.Reset();
		Custom->AdditionalOutputs.Add({ FName(TEXT("Roughness")), CMOT_Float1 });
		Custom->AdditionalOutputs.Add({ FName(TEXT("Nrm")), CMOT_Float3 });
		Custom->AdditionalOutputs.Add({ FName(TEXT("Cover")), CMOT_Float1 });
		Custom->AdditionalOutputs.Add({ FName(TEXT("Scatter")), CMOT_Float3 });
		Custom->AdditionalOutputs.Add({ FName(TEXT("Absorb")), CMOT_Float3 });
		Custom->Code = RealWaterCode;
		UMaterialExpression* Local = AddExpression<UMaterialExpressionLocalPosition>(Material);
		UMaterialExpression* Colour = AddExpression<UMaterialExpressionVertexColor>(Material);
		AddInput(Custom, TEXT("LP"), Local);
		AddInput(Custom, TEXT("VC"), Colour);
		AddInput(Custom, TEXT("UV0"), AddExpression<UMaterialExpressionTextureCoordinate>(Material));
		UMaterialExpressionWorldPosition* Relative = AddExpression<UMaterialExpressionWorldPosition>(Material);
		Relative->WorldPositionShaderOffset = WPT_CameraRelative;
		AddInput(Custom, TEXT("CR"), Relative);
		AddInput(Custom, TEXT("Depth"), AddExpression<UMaterialExpressionPixelDepth>(Material));
		// The engine does not export this node's class (no MinimalAPI): made by its name, only its plain members are touched.
		UClass* BehindClass = FindObject<UClass>(nullptr, TEXT("/Script/Engine.MaterialExpressionSceneDepthWithoutWater"));
		check(BehindClass);
		UMaterialExpressionSceneDepthWithoutWater* Behind = static_cast<UMaterialExpressionSceneDepthWithoutWater*>(NewObject<UMaterialExpression>(Material, BehindClass));
		Material->GetExpressionCollection().AddExpression(Behind);
		Behind->InputMode = EMaterialSceneAttributeInputMode::OffsetFraction; // no offset: this pixel
		AddInput(Custom, TEXT("Behind"), Behind);
		AddInput(Custom, TEXT("Time"), AddExpression<UMaterialExpressionTime>(Material));
		AddInput(Custom, TEXT("Anchor"), Vector(Material, TEXT("Anchor"), FLinearColor(0.f, 0.f, 0.f, 0.f)));
		// The fourth channel of a vector parameter is not in its first output: an RGBA pin.
		constexpr int32 Rgba = 5;
		AddInput(Custom, TEXT("Wind"), Vector(Material, TEXT("WaterWind"), FLinearColor(1.f, 0.f, 3.f, 0.f)), Rgba);
		AddInput(Custom, TEXT("SeaWave"), Vector(Material, TEXT("SeaWave"), FLinearColor(1.f, 0.f, 0.3f, 8.f)), Rgba);
		AddInput(Custom, TEXT("AirC"), Scalar(Material, TEXT("AirC"), 20.f));
		AddInput(Custom, TEXT("IceBelowC"), Scalar(Material, TEXT("IceBelowC"), static_cast<float>(OsdsRealWater::NoIce)));
		AddInput(Custom, TEXT("SeaSecchi"), Scalar(Material, TEXT("SeaSecchi"), 3.f));
		AddInput(Custom, TEXT("Waves"), Scalar(Material, TEXT("Waves"), 12.f));
		AddInput(Custom, TEXT("IdView"), Scalar(Material, TEXT("IdView"), 0.f));
		AddInput(Custom, TEXT("WakeOn"), Scalar(Material, TEXT("WakeOn"), 0.f));
		for (int32 i = 0; i < UOsdsRealWater::TrailPoints; ++i)
		{
			const FString Name = FString::Printf(TEXT("Trail%d"), i);
			AddInput(Custom, *Name, Vector(Material, *Name, FLinearColor(0.f, 0.f, 0.f, 0.f)), Rgba);
		}
		UMaterialExpressionTextureObjectParameter* Noise = AddExpression<UMaterialExpressionTextureObjectParameter>(Material);
		Noise->ParameterName = TEXT("FieldNoise");
		Noise->Texture = DefaultTexture;
		Noise->SamplerType = SAMPLERTYPE_Color;
		AddInput(Custom, TEXT("FieldNoise"), Noise);
		Custom->RebuildOutputs();

		Data->BaseColor.Connect(0, Custom);
		Data->Roughness.Connect(1, Custom);
		Data->Normal.Connect(2, Custom);
		Data->Opacity.Connect(3, Custom);
		UMaterialExpressionConstant* Specular = AddExpression<UMaterialExpressionConstant>(Material);
		Specular->R = 0.25f; // F0 0.02, water
		Data->Specular.Connect(0, Specular);
		UMaterialExpressionConstant* Bend = AddExpression<UMaterialExpressionConstant>(Material);
		Bend->R = 1.33f;
		Data->Refraction.Connect(0, Bend);
		UMaterialExpressionSingleLayerWaterMaterialOutput* Volume = AddExpression<UMaterialExpressionSingleLayerWaterMaterialOutput>(Material);
		Volume->ScatteringCoefficients.Connect(4, Custom);
		Volume->AbsorptionCoefficients.Connect(5, Custom);

		// The live tide lifts the sea, not the lakes: by the sea's share, so a river's mouth goes up with it.
		UMaterialExpressionCustom* Tide = AddExpression<UMaterialExpressionCustom>(Material);
		Tide->Description = TEXT("OSDS tide");
		Tide->OutputType = CMOT_Float3;
		Tide->Inputs.Reset();
		Tide->Code = TEXT("return float3(0.0, 0.0, SeaLevelCm * VC.r);");
		AddInput(Tide, TEXT("VC"), Colour);
		AddInput(Tide, TEXT("SeaLevelCm"), Scalar(Material, TEXT("SeaLevelCm"), 0.f));
		Tide->RebuildOutputs();
		Data->WorldPositionOffset.Connect(0, Tide);
		Material->PreEditChange(nullptr);
		OsdsShaderSafety::PatchForRayTracing(Material);
		Material->PostEditChange();
		return Material;
	}
}
#endif

const TCHAR* OsdsRealWater::MaterialPath()
{
	return TEXT("/Game/World/Materials/M_OsdsRealWater.M_OsdsRealWater");
}

UMaterialInterface* OsdsRealWater::Material()
{
	static TStrongObjectPtr<UMaterialInterface> Cached;
	if (!Cached.IsValid())
	{
#if WITH_EDITOR
		Cached.Reset(BuildRealWater());
#else
		Cached.Reset(LoadObject<UMaterialInterface>(nullptr, MaterialPath(), nullptr, LOAD_NoWarn | LOAD_Quiet));
#endif
	}
	return Cached.Get();
}

void OsdsRealWater::Warm()
{
	if (!FApp::CanEverRender()) return;
	const bool bMissing = Material() == nullptr;
	bNoWaterMaterial.store(bMissing, std::memory_order_relaxed);
	UE_CLOG(bMissing, LogOsdsRealWater, Error, TEXT("No material for real water (run the OsdsBuildWorldMaterials commandlet): lakes are drawn the old way"));
}

void OsdsRealWater::SetPlace(UMaterialInstanceDynamic& Water, const FOsdsTileBuild& Build)
{
	const double Lat = OsdsGeo::TileRowLatitudeDeg(Build.Tile.Y);
	const FOsdsTileContext* Context = Build.Context.Get();
	Water.SetScalarParameterValue(TEXT("IceBelowC"), Context ? static_cast<float>(IceBelowC(Context->Koppen, Context->Month, Lat)) : static_cast<float>(NoIce));
	Water.SetScalarParameterValue(TEXT("SeaSecchi"), static_cast<float>(SeaSecchiM(Lat)));
}

// ---------------------------------------------------------------- the weather and the car

bool UOsdsRealWater::DoesSupportWorldType(const EWorldType::Type WorldType) const
{
	return WorldType == EWorldType::Game || WorldType == EWorldType::PIE;
}

TStatId UOsdsRealWater::GetStatId() const
{
	RETURN_QUICK_DECLARE_CYCLE_STAT(UOsdsRealWater, STATGROUP_Tickables);
}

void UOsdsRealWater::Feed(UMaterialInstanceDynamic& Water) const
{
	FLinearColor Wind = Now.Wind, Swell = Now.Sea;
	Wind.B *= Now.Calm;
	Swell.B *= FMath::Lerp(0.2f, 1.f, Now.Calm);
	Water.SetVectorParameterValue(TEXT("WaterWind"), Wind);
	Water.SetVectorParameterValue(TEXT("SeaWave"), Swell);
	Water.SetScalarParameterValue(TEXT("SeaLevelCm"), Now.SeaLevelCm);
	Water.SetScalarParameterValue(TEXT("AirC"), Now.AirC);
	Water.SetScalarParameterValue(TEXT("Waves"), Now.Waves);
}

void UOsdsRealWater::Tick(float DeltaTime)
{
	Super::Tick(DeltaTime);
	if (!OsdsRealWater::IsOn() || !FApp::CanEverRender()) return;
	TakeTrail(DeltaTime);
	SinceS += DeltaTime;
	if (SinceS < 0.1) return;
	TakeWeather(static_cast<float>(SinceS));
	SinceS = 0.0;
	if (Now == Sent) return;
	Sent = Now;
	for (TActorIterator<AOsdsWorldTile> It(GetWorld()); It; ++It)
	{
		if (UMaterialInstanceDynamic* Water = It->GetRealWater()) Feed(*Water);
	}
}

void UOsdsRealWater::TakeWeather(float DeltaTime)
{
	const UOsdsEnvironmentSubsystem* Environment = UOsdsEnvironmentSubsystem::Get(GetWorld());
	const AOsdsEnvironment* Env = Environment ? Environment->GetEnvironment() : nullptr;
	if (!Env) return;
	const FOsdsWeatherConditions& Weather = Env->GetWeather();
	auto Way = [](float FromDeg)
	{
		// To 15 degrees: a report that moves a little is no reason to turn the waves.
		const float Toward = FMath::DegreesToRadians(FMath::RoundToFloat(FromDeg / 15.f) * 15.f + 180.f);
		return FVector2f(FMath::Sin(Toward), -FMath::Cos(Toward)); // the map: x east, y south
	};
	// For look tests: -OsdsWaterAirC=<C> for the ice.
	static const TOptional<float> ForcedAir = [] { float V = 0.f; return FParse::Value(FCommandLine::Get(), TEXT("OsdsWaterAirC="), V) ? TOptional<float>(V) : TOptional<float>(); }();
	const float AirC = ForcedAir.Get(Weather.TemperatureC);
	const float WindMs = FOsdsWeather::WaterWindMs(Weather);
	WindTo = Way(Weather.WindFromDeg);
	// Without a wave report the sea has what the wind makes over 20 km, 0.2 m at least (estimate).
	float Height = FMath::Max(0.2f, static_cast<float>(OsdsRealWater::WaveHeightM(WindMs, 20000.0))), Length = FMath::Max(5.f, static_cast<float>(OsdsRealWater::PeakLengthM(WindMs, 20000.0)));
	float Level = 0.f;
	SeaTo = WindTo;
	const UOsdsLiveWorldSubsystem* Live = GetWorld()->GetSubsystem<UOsdsLiveWorldSubsystem>();
	if (Live && Live->GetSea().bValid)
	{
		const FOsdsLiveSea& Sea = Live->GetSea();
		Height = FMath::Clamp(Sea.WaveHeightM, 0.05f, 3.f);
		if (Sea.WavePeriodS > 0.5f) Length = FMath::Clamp(1.56f * Sea.WavePeriodS * Sea.WavePeriodS, 3.f, 60.f); // deep water; the shore shortens it
		Level = (Sea.bTideObserved ? Sea.TideM : Sea.SeaLevelM) * 100.f;
		SeaTo = Way(Sea.WaveFromDeg);
	}
	static const IConsoleVariable* Quality = IConsoleManager::Get().FindConsoleVariable(TEXT("sg.ReflectionQuality"));
	const int32 Step = Quality ? FMath::Clamp(Quality->GetInt(), 0, 3) : 2;
	constexpr float Shown[] = { 7.f, 9.f, 12.f, 14.f };
	const float Rain = static_cast<float>(FMath::Clamp(FOsdsWeather::RainRateMmPerH(Weather) / 4.0, 0.0, 1.0)); // all its rings from moderate rain on
	Now.Waves = Shown[Step];
	if (!bStarted)
	{
		bStarted = true;
		Now.Wind = FLinearColor(WindTo.X, WindTo.Y, WindMs, Rain);
		Now.Sea = FLinearColor(SeaTo.X, SeaTo.Y, Height, Length);
		Now.SeaLevelCm = Level;
		Now.AirC = AirC;
		return;
	}
	const bool bTurn = !WindTo.Equals(FVector2f(Now.Wind.R, Now.Wind.G), 0.01f) || !SeaTo.Equals(FVector2f(Now.Sea.R, Now.Sea.G), 0.01f)
		|| FMath::Abs(Length - Now.Sea.A) > 0.2f * Now.Sea.A;
	Now.Calm = FMath::FInterpConstantTo(Now.Calm, bTurn ? 0.f : 1.f, DeltaTime, 0.2f);
	if (bTurn && Now.Calm <= 0.f)
	{
		Now.Wind.R = WindTo.X; Now.Wind.G = WindTo.Y;
		Now.Sea.R = SeaTo.X; Now.Sea.G = SeaTo.Y; Now.Sea.A = Length;
	}
	Now.Wind.B = FMath::FInterpConstantTo(Now.Wind.B, WindMs, DeltaTime, 0.3f);
	Now.Wind.A = FMath::FInterpConstantTo(Now.Wind.A, Rain, DeltaTime, 0.1f);
	Now.Sea.B = FMath::FInterpConstantTo(Now.Sea.B, Height, DeltaTime, 0.05f);
	Now.SeaLevelCm = FMath::FInterpConstantTo(Now.SeaLevelCm, Level, DeltaTime, 2.f);
	Now.AirC = FMath::FInterpConstantTo(Now.AirC, AirC, DeltaTime, 0.2f);
}

void UOsdsRealWater::TakeTrail(float DeltaTime)
{
	for (FPoint& P : Trail)
	{
		P.Age += DeltaTime;
		if (P.Age > 9.f) P.Strength = 0.f;
	}
	const APlayerController* Player = GetWorld()->GetFirstPlayerController();
	const APawn* Pawn = Player ? Player->GetPawn() : nullptr;
	const AOsdsGameMode* Mode = GetWorld()->GetAuthGameMode<AOsdsGameMode>();
	const UOsdsWorldSubsystem* Worlds = GetWorld()->GetSubsystem<UOsdsWorldSubsystem>();
	const AOsdsWorldStreamer* Streamer = Worlds ? Worlds->GetStreamer() : nullptr;
	AOsdsWorldTile* Tile = Pawn && Streamer ? Streamer->GetTile(Streamer->GetFrame().TileAtWorldCm(Pawn->GetActorLocation())) : nullptr;
	const double Depth = CVarWake.GetValueOnGameThread() != 0 && Tile && Mode ? Mode->WaterDepthAt(*Pawn) : 0.0;
	if (Depth > 0.03)
	{
		const FVector Local = (Pawn->GetActorLocation() - Tile->GetActorLocation()) / 100.0;
		const FVector2d At(Local.X, Local.Y);
		if (TrailTile.Get() != Tile)
		{
			// The old points in the new tile's metres.
			const FVector Shift = TrailTile.IsValid() ? (TrailTile->GetActorLocation() - Tile->GetActorLocation()) / 100.0 : FVector::ZeroVector;
			for (FPoint& P : Trail)
			{
				P.LocalM += FVector2d(Shift.X, Shift.Y);
				if (!TrailTile.IsValid()) P.Strength = 0.f;
			}
			TrailTile = Tile;
		}
		Trail.SetNum(TrailPoints);
		const float Speed = static_cast<float>(Pawn->GetVelocity().Size() / 100.0);
		const FPoint& Last = Trail[(NextPoint + TrailPoints - 1) % TrailPoints];
		// A ring each 1.3 m or each second; a standing car only keeps a faint one. Farther apart at speed, so eight points span the wake.
		if (Last.Strength <= 0.f || FVector2d::Distance(Last.LocalM, At) > FMath::Max(1.3f, 0.35f * Speed) || Last.Age > 1.f)
		{
			Trail[NextPoint] = { At, 0.f, FMath::Clamp(0.04f + Speed / 6.f, 0.04f, 1.f) * static_cast<float>(FMath::Clamp(Depth / 0.3, 0.2, 1.0)) };
			NextPoint = (NextPoint + 1) % TrailPoints;
		}
	}
	// The two oldest points fade while the newest is under way: one that is written over is gone already, nothing pops.
	float Share[TrailPoints];
	{
		const FVector2d Here = TrailTile.IsValid() && Pawn ? FVector2d(Pawn->GetActorLocation() - TrailTile->GetActorLocation()) / 100.0 : FVector2d::ZeroVector;
		const FPoint* Last = Trail.Num() == TrailPoints ? &Trail[(NextPoint + TrailPoints - 1) % TrailPoints] : nullptr;
		const double Space = FMath::Max(1.3, Pawn ? 0.35 * Pawn->GetVelocity().Size() / 100.0 : 0.0);
		const float Way = Last ? FMath::Clamp(FMath::Max(static_cast<float>(FVector2d::Distance(Last->LocalM, Here) / Space), Last->Age), 0.f, 1.f) : 0.f;
		for (int32 i = 0; i < TrailPoints; ++i) Share[i] = FMath::Clamp(((i - NextPoint + TrailPoints) % TrailPoints + 1.f - Way) / 2.f, 0.f, 1.f);
	}
	const bool bAny = TrailTile.IsValid() && Trail.ContainsByPredicate([](const FPoint& P) { return P.Strength > 0.f; });
	if (!bAny && !bTrailShown) return;
	bTrailShown = bAny;
	for (TActorIterator<AOsdsWorldTile> It(GetWorld()); It; ++It)
	{
		UMaterialInstanceDynamic* Water = It->GetRealWater();
		if (!Water) continue;
		const FVector Shift = bAny ? (TrailTile->GetActorLocation() - It->GetActorLocation()) / 100.0 : FVector::ZeroVector;
		// Only the tiles the rings reach.
		const bool bNear = bAny && FMath::Abs(Shift.X) < 1200.0 && FMath::Abs(Shift.Y) < 1200.0;
		Water->SetScalarParameterValue(TEXT("WakeOn"), bNear ? 1.f : 0.f);
		if (!bNear) continue;
		static const FName Names[TrailPoints] = { TEXT("Trail0"), TEXT("Trail1"), TEXT("Trail2"), TEXT("Trail3"), TEXT("Trail4"), TEXT("Trail5"), TEXT("Trail6"), TEXT("Trail7") };
		for (int32 i = 0; i < TrailPoints; ++i)
		{
			const FPoint& P = Trail[i];
			Water->SetVectorParameterValue(Names[i], FLinearColor(static_cast<float>(P.LocalM.X + Shift.X), static_cast<float>(P.LocalM.Y + Shift.Y), P.Age, P.Strength * Share[i]));
		}
	}
}
