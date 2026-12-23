// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsStreetProps.h"

#include "Dom/JsonObject.h"
#include "Engine/StaticMesh.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "HAL/IConsoleManager.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	int32 FromMap = 0;

	// The asset knowledge map's rows in the catalogue (docs/asset-map.md).
	// Read once, when the catalogue first loads (set it in DefaultEngine.ini [SystemSettings] or -DPCVars).
	TAutoConsoleVariable<int32> CVarAssetMap(TEXT("osds.World.AssetMap"), 1,
		TEXT("1: the catalogue also takes the placeable rows of data/knowledge/assets/carla.json (more CARLA models; ")
		TEXT("osds.World.AssetDressing places most of them). 0: props.json only, as in 4.2."));

	TAutoConsoleVariable<int32> CVarMore(TEXT("osds.World.AssetDressing.More"), 1,
		TEXT("1: more street things (data/knowledge/assets/more.json: planters, cafe tables, cans, scaffolds, blocks, park tables ...), walls along the map's wall lines, barriers and tyres behind the team trucks. ")
		TEXT("0: as in 4.3. Tiles built after the change."));

	TAutoConsoleVariable<int32> CVarWorldProps(TEXT("osds.World.WorldProps"), 1,
		TEXT("1: the props of 4.4 (data/knowledge/assets/world-props.json): cows in pastures, dogs in fenced yards, sunk boulders, street benches, fire pits, garden things, and tools, a generator and work lights in the paddock. ")
		TEXT("0: none of them. Tiles built after the change."));

	TArray<FOsdsCarlaEntry> LoadCatalogue()
	{
		FString Text;
		const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
		TArray<FOsdsCarlaEntry> Out;
		if (FFileHelper::LoadFileToString(Text, *FPaths::Combine(Root, TEXT("data"), TEXT("carla"), TEXT("props.json")))) Out = OsdsCarlaCatalog::Parse(Text);
		// The asset knowledge map's placeable rows (scripts/carla-asset-map.py): the models props.json does not name yet.
		if (CVarAssetMap.GetValueOnAnyThread() != 0
			&& FFileHelper::LoadFileToString(Text, *FPaths::Combine(Root, TEXT("data"), TEXT("knowledge"), TEXT("assets"), TEXT("carla.json"))))
		{
			TSet<FString> Have;
			for (const FOsdsCarlaEntry& E : Out) Have.Add(E.Path);
			for (FOsdsCarlaEntry& E : OsdsCarlaCatalog::Parse(Text))
			{
				// The same model in props.json (a boulder shrunk to a pebble) needs the same maps.
				if (!E.Textures.IsEmpty() && Have.Contains(E.Path))
				{
					for (FOsdsCarlaEntry& Same : Out)
					{
						if (Same.Path != E.Path || Same.bFurniture || !Same.Textures.IsEmpty()) continue;
						Same.Textures = E.Textures;
						Same.Rough = E.Rough;
						Same.Metal = E.Metal;
					}
				}
				if (Have.Contains(E.Path) && E.Where.IsEmpty()) continue;
				Out.Add(MoveTemp(E));
				++FromMap;
			}
			// Kept by hand beside the map (4.4). Always in the catalogue, so the cook has their models; placed while osds.World.AssetDressing.More is 1.
			if (FFileHelper::LoadFileToString(Text, *FPaths::Combine(Root, TEXT("data"), TEXT("knowledge"), TEXT("assets"), TEXT("more.json"))))
			{
				for (FOsdsCarlaEntry& E : OsdsCarlaCatalog::Parse(Text))
				{
					E.bMore = true;
					Out.Add(MoveTemp(E));
				}
			}
			if (FFileHelper::LoadFileToString(Text, *FPaths::Combine(Root, TEXT("data"), TEXT("knowledge"), TEXT("assets"), TEXT("world-props.json"))))
			{
				Out.Append(OsdsCarlaCatalog::Parse(Text));
			}
		}
		return Out;
	}

	FCriticalSection MeshLock;
	TMap<int32, UStaticMesh*> Meshes;
}

TArray<FOsdsCarlaEntry> OsdsCarlaCatalog::Parse(const FString& Text)
{
	TArray<FOsdsCarlaEntry> Out;
	const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
	TSharedPtr<FJsonObject> Json;
	if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Json) || !Json.IsValid()) return Out;
	const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
	if (!Json->TryGetArrayField(TEXT("entries"), Rows)) return Out;
	int32 Absent = 0;
	for (const TSharedPtr<FJsonValue>& V : *Rows)
	{
		const TSharedPtr<FJsonObject>* O = nullptr;
		if (!V.IsValid() || !V->TryGetObject(O)) continue;
		FOsdsCarlaEntry E;
		(*O)->TryGetStringField(TEXT("key"), E.Key);
		(*O)->TryGetStringField(TEXT("path"), E.Path);
		(*O)->TryGetStringField(TEXT("kind"), E.Kind);
		(*O)->TryGetStringArrayField(TEXT("bands"), E.Bands);
		(*O)->TryGetNumberField(TEXT("cull_m"), E.CullM);
		(*O)->TryGetBoolField(TEXT("shadow"), E.bShadow);
		(*O)->TryGetBoolField(TEXT("collide"), E.bCollide);
		(*O)->TryGetNumberField(TEXT("min_scale"), E.MinScale);
		(*O)->TryGetNumberField(TEXT("max_scale"), E.MaxScale);
		(*O)->TryGetBoolField(TEXT("furniture"), E.bFurniture);
		(*O)->TryGetNumberField(TEXT("yaw_deg"), E.YawDeg);
		(*O)->TryGetStringField(TEXT("tint"), E.Tint);
		(*O)->TryGetNumberField(TEXT("rough"), E.Rough);
		(*O)->TryGetNumberField(TEXT("metal"), E.Metal);
		(*O)->TryGetStringArrayField(TEXT("textures"), E.Textures);
		(*O)->TryGetNumberField(TEXT("shadow_m"), E.ShadowM);
		(*O)->TryGetNumberField(TEXT("size_m"), E.SizeM);
		(*O)->TryGetNumberField(TEXT("lod"), E.Lod);
		auto Maps = [&O](const TCHAR* Field, TMap<FString, FLinearColor>& Into)
		{
			const TSharedPtr<FJsonObject>* Named = nullptr;
			if (!(*O)->TryGetObjectField(Field, Named)) return;
			for (const auto& Pair : (*Named)->Values)
			{
				const TArray<TSharedPtr<FJsonValue>>* C = nullptr;
				if (Pair.Value.IsValid() && Pair.Value->TryGetArray(C) && C->Num() == 3)
				{
					Into.Add(FString(Pair.Key), FLinearColor((*C)[0]->AsNumber(), (*C)[1]->AsNumber(), (*C)[2]->AsNumber()));
				}
			}
		};
		Maps(TEXT("leaf_maps"), E.LeafMaps);
		Maps(TEXT("bark_maps"), E.BarkMaps);
		const TArray<TSharedPtr<FJsonValue>>* Xyz = nullptr;
		if ((*O)->TryGetArrayField(TEXT("scale_xyz"), Xyz) && Xyz->Num() == 3)
		{
			E.ScaleXYZ = FVector((*Xyz)[0]->AsNumber(), (*Xyz)[1]->AsNumber(), (*Xyz)[2]->AsNumber());
		}
		(*O)->TryGetBoolField(TEXT("late"), E.bLate);
		const TArray<TSharedPtr<FJsonValue>>* Lods = nullptr;
		if ((*O)->TryGetArrayField(TEXT("lods"), Lods))
		{
			for (const TSharedPtr<FJsonValue>& L : *Lods)
			{
				const TSharedPtr<FJsonObject>* Lod = nullptr;
				FString File;
				double FromM = 0.0;
				if (L.IsValid() && L->TryGetObject(Lod) && (*Lod)->TryGetStringField(TEXT("path"), File) && (*Lod)->TryGetNumberField(TEXT("from_m"), FromM) && FromM > 0.0) E.Lods.Emplace(File, FromM);
			}
		}
		const TArray<TSharedPtr<FJsonValue>>* Boxes = nullptr;
		if ((*O)->TryGetArrayField(TEXT("boxes_cm"), Boxes))
		{
			for (const TSharedPtr<FJsonValue>& BoxValue : *Boxes)
			{
				const TArray<TSharedPtr<FJsonValue>>* N = nullptr;
				if (!BoxValue.IsValid() || !BoxValue->TryGetArray(N) || N->Num() != 6) continue;
				E.BoxesCm.Emplace(FVector((*N)[0]->AsNumber(), (*N)[1]->AsNumber(), (*N)[2]->AsNumber()), FVector((*N)[3]->AsNumber(), (*N)[4]->AsNumber(), (*N)[5]->AsNumber()));
			}
		}
		const TArray<TSharedPtr<FJsonValue>>* Native = nullptr;
		if ((*O)->TryGetArrayField(TEXT("native"), Native) && Native->Num() >= 3)
		{
			E.Native = FLinearColor::FromSRGBColor(FColor(static_cast<uint8>((*Native)[0]->AsNumber()), static_cast<uint8>((*Native)[1]->AsNumber()), static_cast<uint8>((*Native)[2]->AsNumber())));
		}
		const TSharedPtr<FJsonObject>* Place = nullptr;
		if ((*O)->TryGetObjectField(TEXT("place"), Place))
		{
			const FJsonObject& P = **Place;
			P.TryGetStringField(TEXT("where"), E.Where);
			P.TryGetStringArrayField(TEXT("places"), E.Places);
			P.TryGetStringArrayField(TEXT("osm"), E.Osm);
			P.TryGetNumberField(TEXT("per_100m"), E.Per100m);
			P.TryGetNumberField(TEXT("spacing_m"), E.SpacingM);
			P.TryGetNumberField(TEXT("setback_m"), E.SetbackM);
			P.TryGetNumberField(TEXT("setback_span_m"), E.SetbackSpanM);
			P.TryGetNumberField(TEXT("depth_m"), E.DepthM);
			P.TryGetNumberField(TEXT("cluster_min"), E.ClusterMin);
			P.TryGetNumberField(TEXT("cluster_max"), E.ClusterMax);
			P.TryGetNumberField(TEXT("cluster_r_m"), E.ClusterRM);
			P.TryGetStringField(TEXT("facing"), E.Facing);
			P.TryGetNumberField(TEXT("yaw_jitter_deg"), E.YawJitterDeg);
			P.TryGetStringArrayField(TEXT("seasons"), E.Seasons);
			P.TryGetNumberField(TEXT("radius_m"), E.RadiusM);
			P.TryGetNumberField(TEXT("length_m"), E.LengthM);
			P.TryGetNumberField(TEXT("z_offset_m"), E.ZOffsetM);
			P.TryGetNumberField(TEXT("row_gap_m"), E.RowGapM);
			P.TryGetNumberField(TEXT("near_trade_m"), E.NearTradeM);
			const TSharedPtr<FJsonObject>* Facts = nullptr;
			if (P.TryGetObjectField(TEXT("facts"), Facts))
			{
				for (const auto& F : (*Facts)->Values) E.Facts.Add(FName(*FString(F.Key)), F.Value->AsNumber());
			}
			E.ClusterMax = FMath::Max(E.ClusterMax, E.ClusterMin);
		}
		(*O)->TryGetStringField(TEXT("tier"), E.Tier);
		if (E.Path.IsEmpty() || E.Kind.IsEmpty()) continue;
		// Each model must really be there (a package cooked without it, a checkout that never
		// fetched the art, a missing model file): otherwise the tiles would place instances of
		// meshes that do not load. Its kind falls back to what the world had before.
		const bool bThere = E.Path.EndsWith(TEXT(".glb"))
			? FPaths::FileExists(FPaths::Combine(Root, E.Path))
			: FPackageName::DoesPackageExist(FString(FPackageName::ObjectPathToPackageName(FStringView(E.Path))));
		if (!bThere)
		{
			++Absent;
			continue;
		}
		Out.Add(MoveTemp(E));
	}
	UE_LOG(LogTemp, Display, TEXT("CARLA catalogue: %d models (%d not in this build)"), Out.Num(), Absent);
	return Out;
}

const TArray<FOsdsCarlaEntry>& OsdsCarlaCatalog::Entries()
{
	static const TArray<FOsdsCarlaEntry> Catalogue = LoadCatalogue();
	return Catalogue;
}

TArray<int32> OsdsCarlaCatalog::Find(const FString& Kind, const FString& Band)
{
	TArray<int32> Out;
	const TArray<FOsdsCarlaEntry>& All = Entries();
	for (int32 i = 0; i < All.Num(); ++i)
	{
		if (All[i].Kind == Kind && (All[i].Bands.IsEmpty() || All[i].Bands.Contains(Band))) Out.Add(i);
	}
	return Out;
}

UStaticMesh* OsdsCarlaCatalog::Mesh(int32 Index)
{
	const TArray<FOsdsCarlaEntry>& All = Entries();
	if (!All.IsValidIndex(Index)) return nullptr;
	if (All[Index].bLate) return OsdsStreetProps::LateMesh(Index); // not kept here: it may not be loaded yet
	FScopeLock Guard(&MeshLock);
	if (UStaticMesh** Known = Meshes.Find(Index)) return *Known;
	UStaticMesh* M = All[Index].Path.EndsWith(TEXT(".glb"))
		? OsdsStreetProps::LoadModelMesh(All[Index].Path)
		: LoadObject<UStaticMesh>(nullptr, *All[Index].Path, nullptr, LOAD_NoWarn | LOAD_Quiet);
	// Kept for the session: a handful of meshes shared by every tile (a built model is kept by OsdsStreetProps).
	if (M && !All[Index].Path.EndsWith(TEXT(".glb"))) M->AddToRoot();
	Meshes.Add(Index, M);
	return M;
}

FString OsdsCarlaCatalog::BandAt(double LatDeg, double LonDeg)
{
	if ((LonDeg < -114.0 && LatDeg < 38.0) || (LonDeg < -103.0 && LonDeg > -122.0 && LatDeg < 40.0)) return TEXT("dry");
	if (LonDeg < -116.0 && LatDeg >= 42.0) return TEXT("wet");
	if ((LatDeg < 28.5 && LonDeg > -83.0) || LonDeg < -150.0) return TEXT("tropic");
	if (LatDeg < 36.5 && LonDeg > -100.0) return TEXT("south");
	if (LonDeg < -103.0) return TEXT("dry");
	return TEXT("north");
}

TArray<int32> OsdsCarlaCatalog::FindWhere(const FString& Where, const FString& Place, const FString& Band)
{
	TArray<int32> Out;
	const bool bMore = MoreOn(), bLate = WorldPropsOn();
	const TArray<FOsdsCarlaEntry>& All = Entries();
	for (int32 i = 0; i < All.Num(); ++i)
	{
		const FOsdsCarlaEntry& E = All[i];
		if (E.Where != Where || (E.bMore && !bMore) || (E.bLate && !bLate)) continue;
		if (!E.Bands.IsEmpty() && !Band.IsEmpty() && !E.Bands.Contains(Band)) continue;
		if (!E.Places.IsEmpty() && !Place.IsEmpty() && !E.Places.Contains(Place)) continue;
		Out.Add(i);
	}
	return Out;
}

bool OsdsCarlaCatalog::MoreOn()
{
	return CVarMore.GetValueOnAnyThread() != 0;
}

bool OsdsCarlaCatalog::WorldPropsOn()
{
	return CVarWorldProps.GetValueOnAnyThread() != 0;
}

int32 OsdsCarlaCatalog::MapEntries()
{
	Entries();
	return FromMap;
}
