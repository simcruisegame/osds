// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsCarlaCatalog.h"
#include "World/OsdsStreetProps.h"

#include "Dom/JsonObject.h"
#include "Engine/StaticMesh.h"
#include "HAL/FileManager.h"
#include "Misc/FileHelper.h"
#include "Misc/PackageName.h"
#include "Misc/Paths.h"
#include "Misc/ScopeLock.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace
{
	TArray<FOsdsCarlaEntry> LoadCatalogue()
	{
		FString Text;
		const FString Root = FPaths::ConvertRelativePathToFull(FPaths::ProjectDir());
		if (!FFileHelper::LoadFileToString(Text, *FPaths::Combine(Root, TEXT("data"), TEXT("carla"), TEXT("props.json")))) return {};
		return OsdsCarlaCatalog::Parse(Text);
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
		(*O)->TryGetNumberField(TEXT("shadow_m"), E.ShadowM);
		(*O)->TryGetNumberField(TEXT("size_m"), E.SizeM);
		const TArray<TSharedPtr<FJsonValue>>* Xyz = nullptr;
		if ((*O)->TryGetArrayField(TEXT("scale_xyz"), Xyz) && Xyz->Num() == 3)
		{
			E.ScaleXYZ = FVector((*Xyz)[0]->AsNumber(), (*Xyz)[1]->AsNumber(), (*Xyz)[2]->AsNumber());
		}
		const TArray<TSharedPtr<FJsonValue>>* Native = nullptr;
		if ((*O)->TryGetArrayField(TEXT("native"), Native) && Native->Num() >= 3)
		{
			E.Native = FLinearColor::FromSRGBColor(FColor(static_cast<uint8>((*Native)[0]->AsNumber()), static_cast<uint8>((*Native)[1]->AsNumber()), static_cast<uint8>((*Native)[2]->AsNumber())));
		}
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
