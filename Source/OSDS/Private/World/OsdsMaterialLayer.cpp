// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsMaterialLayer.h"

#include "Dom/JsonObject.h"
#include "Misc/FileHelper.h"
#include "HAL/CriticalSection.h"
#include "Misc/CommandLine.h"
#include "Misc/ScopeLock.h"
#include "Misc/Parse.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"
#include "World/OsdsTileBuilder.h"
#include "World/OsdsTileData.h"
#include <atomic>

DEFINE_LOG_CATEGORY_STATIC(LogOsdsMaterialLayer, Log, All);

namespace OsdsMaterialLayer
{
	namespace
	{
		struct FEntry
		{
			const TCHAR* Id;
			// How the scan reads on this material (all estimates: tuned against photographs of the real material).
			int32 Cell;
			float TileM, NormalStrength, RoughnessVariation, HeightDepth;
		};
		// Index = row. Cells: 0 grey_plaster, 1 painted_concrete, 2 concrete, 3 weathered_plank_siding,
		// 4 box_profile_metal_sheet, 5 corrugated_iron, 6 rusty_metal, 7 grey_roof_tiles, 8 clay_roof_tiles_02,
		// 9 exterior_wall_cladding_02 (laid like US three-tab shingles), 10 sandstone_blocks_05, 11 white_stucco_02 (Poly Haven, CC0).
		// The wall shader lays the patterned ones (3-5, 7-10) straight, never turned (BuildingCode, "laid").
		// Tile sizes: a tile is the span of real wall the scan covers (estimate: 1-2 m for a 1 K scan, the
		// fine plasters finer). Brick has no cell: its coursing, joints and relief are drawn from the real brick
		// module in the shader (US modular brick, OsdsWallMaterial).
		const FEntry Entries[Count] = {
			{ TEXT(""),                              -1, 1.0f, 0.f,  0.f,  0.f },
			{ TEXT("surface:brick_common"),          -1, 1.0f, 0.f,  0.6f, 0.9f },
			{ TEXT("surface:stucco_smooth"),          0, 1.2f, 0.35f, 0.3f, 0.5f },
			{ TEXT("surface:stucco_textured"),       11, 1.8f, 0.9f,  0.5f, 0.7f },
			{ TEXT("surface:stucco_sand_finish"),     0, 0.8f, 0.7f,  0.5f, 0.6f },
			{ TEXT("surface:concrete_painted"),       1, 1.5f, 0.5f,  0.4f, 0.5f },
			{ TEXT("surface:concrete_slabs"),         2, 2.0f, 0.7f,  0.6f, 0.8f },
			{ TEXT("surface:stone_limestone"),       10, 2.5f, 0.9f,  0.6f, 0.8f },
			{ TEXT("surface:vinyl_siding"),           3, 1.2f, 0.2f,  0.15f, 0.3f },
			{ TEXT("surface:wood_siding_painted"),    3, 1.2f, 0.8f,  0.4f, 0.6f },
			{ TEXT("surface:roof_metal_painted"),     4, 1.0f, 0.3f,  0.3f, 0.3f },
			{ TEXT("surface:steel_galvanized"),       5, 1.2f, 0.5f,  0.6f, 0.4f },
			{ TEXT("surface:steel_rusted"),           6, 1.2f, 0.8f,  0.8f, 0.7f },
			{ TEXT("surface:roof_asphalt_shingle"),   9, 2.0f, 0.8f,  0.5f, 0.8f },
			{ TEXT("surface:roof_tile_clay"),         8, 4.0f, 1.0f,  0.5f, 0.8f },
			{ TEXT("surface:roof_membrane"),         -1, 1.0f, 0.f,  0.2f, 0.3f },
			{ TEXT("surface:glass_curtain"),         -1, 1.0f, 0.f,  0.f,  0.f },
		};
		const TCHAR* AtlasSets[AtlasCells] = {
			TEXT("grey_plaster"), TEXT("painted_concrete"), TEXT("concrete"), TEXT("weathered_plank_siding"),
			TEXT("box_profile_metal_sheet"), TEXT("corrugated_iron"), TEXT("rusty_metal"), TEXT("grey_roof_tiles"),
			TEXT("clay_roof_tiles_02"), TEXT("exterior_wall_cladding_02"), TEXT("sandstone_blocks_05"), TEXT("white_stucco_02"),
		};

		// Tile builds call this from worker threads: the first caller loads the table under the lock, and the
		// table is not changed afterwards (Reload and SetOn are for tests, run with no tile build in flight).
		FCriticalSection GLock;
		std::atomic<bool> bOn{ true };
		bool bFlagRead = false;
		TArray<FRow> GTable;
		std::atomic<bool> bLoaded{ false };
		std::atomic<bool> bAttempted{ false };

		double Num(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Group, const TCHAR* Field, double Default)
		{
			const TSharedPtr<FJsonObject>* G = nullptr;
			if (!Obj.IsValid() || !Obj->TryGetObjectField(Group, G) || !G) return Default;
			const TSharedPtr<FJsonObject>* F = nullptr;
			double V = Default;
			if ((*G)->TryGetObjectField(Field, F) && F) (*F)->TryGetNumberField(TEXT("value"), V);
			return V;
		}
		double Num(const TSharedPtr<FJsonObject>& Obj, const TCHAR* Field, double Default)
		{
			const TSharedPtr<FJsonObject>* F = nullptr;
			double V = Default;
			if (Obj.IsValid() && Obj->TryGetObjectField(Field, F) && F) (*F)->TryGetNumberField(TEXT("value"), V);
			return V;
		}
		float Luma(const FLinearColor& C) { return 0.2126f * C.R + 0.7152f * C.G + 0.0722f * C.B; }

		void Load(const FString& Path)
		{
			GTable.Reset();
			GTable.SetNum(Count);
			bLoaded = false;
			FString Text;
			if (!FFileHelper::LoadFileToString(Text, *Path))
			{
				UE_LOG(LogOsdsMaterialLayer, Warning, TEXT("Material knowledge not readable at %s: the Material layer is off"), *Path);
				return;
			}
			TSharedPtr<FJsonObject> Root;
			if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Text), Root) || !Root.IsValid())
			{
				UE_LOG(LogOsdsMaterialLayer, Warning, TEXT("Material knowledge at %s is not JSON: the Material layer is off"), *Path);
				return;
			}
			const TSharedPtr<FJsonObject>* Mats = nullptr;
			if (!Root->TryGetObjectField(TEXT("materials"), Mats) || !Mats) return;
			int32 Found = 0;
			for (int32 R = 1; R < Count; ++R)
			{
				const FEntry& E = Entries[R];
				const TSharedPtr<FJsonObject>* M = nullptr;
				if (!(*Mats)->TryGetObjectField(E.Id, M) || !M)
				{
					UE_LOG(LogOsdsMaterialLayer, Warning, TEXT("Material knowledge has no %s"), E.Id);
					continue;
				}
				FRow Row;
				Row.Id = E.Id;
				const TSharedPtr<FJsonObject>* A = nullptr;
				if ((*M)->TryGetObjectField(TEXT("albedo_linear"), A) && A)
				{
					const TArray<TSharedPtr<FJsonValue>>* V = nullptr;
					if ((*A)->TryGetArrayField(TEXT("value"), V) && V && V->Num() == 3)
					{
						Row.Albedo = FLinearColor((*V)[0]->AsNumber(), (*V)[1]->AsNumber(), (*V)[2]->AsNumber());
					}
				}
				Row.bMetal = Num(*M, TEXT("metalness"), 0.0) > 0.5;
				Row.F0 = static_cast<float>(Num(*M, TEXT("f0"), 0.04));
				Row.Roughness = static_cast<float>(Num(*M, TEXT("roughness"), 0.9));
				Row.WetAlbedoScale = static_cast<float>(Num(*M, TEXT("wet"), TEXT("albedo_scale"), 1.0));
				Row.WetRoughness = static_cast<float>(Num(*M, TEXT("wet"), TEXT("roughness"), 0.3));
				Row.AgedAlbedoScale = static_cast<float>(Num(*M, TEXT("aged"), TEXT("albedo_scale"), 1.0));
				Row.Dust = static_cast<float>(Num(*M, TEXT("dusty"), TEXT("amount"), 0.0));
				Row.Cell = E.Cell;
				Row.TileM = E.TileM;
				Row.NormalStrength = E.NormalStrength;
				Row.RoughnessVariation = E.RoughnessVariation;
				Row.HeightDepth = E.HeightDepth;
				GTable[R] = Row;
				++Found;
			}
			bLoaded = Found == Count - 1;
			UE_LOG(LogOsdsMaterialLayer, Display, TEXT("Material layer: %d of %d building materials read from %s"), Found, Count - 1, *Path);
		}

		void EnsureLoaded()
		{
			if (bAttempted.load(std::memory_order_acquire)) return;
			FScopeLock Lock(&GLock);
			if (bAttempted.load(std::memory_order_acquire)) return;
			if (!bFlagRead)
			{
				bFlagRead = true;
				bOn = !FParse::Param(FCommandLine::Get(), TEXT("OsdsNoMaterialLayer"));
			}
			Load(FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data/knowledge/materials.json")));
			bAttempted.store(true, std::memory_order_release);
		}

		bool Has(const FString& M, const TCHAR* Part) { return M.Contains(Part); }
	}

	FName IdOf(int32 Row) { return Row > 0 && Row < Count ? FName(Entries[Row].Id) : FName(); }

	int32 RowOf(FName Id)
	{
		for (int32 R = 1; R < Count; ++R) if (Id == FName(Entries[R].Id)) return R;
		return 0;
	}

	const TArray<FRow>& Table()
	{
		EnsureLoaded();
		return GTable;
	}

	void Reload(const FString& Path)
	{
		FScopeLock Lock(&GLock);
		bAttempted.store(true);
		bFlagRead = true; // the command line was read already (or is read by the next IsOn)
		Load(Path.IsEmpty() ? FPaths::Combine(OsdsTileData::RepositoryRoot(), TEXT("data/knowledge/materials.json")) : Path);
	}

	bool IsOn()
	{
		EnsureLoaded();
		return bOn && bLoaded;
	}

	void SetOn(bool bNewOn) { EnsureLoaded(); bOn = bNewOn; }

	FString AtlasSetOfCell(int32 Cell) { return Cell >= 0 && Cell < AtlasCells ? FString(AtlasSets[Cell]) : FString(); }

	float MatteFloor(int32 Row)
	{
		if (Row <= None || Row >= Count || Row == GlassCurtain || Row == SteelGalvanized) return 0.f;
		if (Row <= StoneLimestone) return 0.85f; // brick, render, concrete, stone
		return Row == VinylSiding ? 0.65f : 0.78f; // vinyl has a low sheen; paint, shingle, clay and membrane less
	}

	void BuildTexels(TArray<FColor>& OutPixels)
	{
		EnsureLoaded();
		OutPixels.Init(FColor(0, 0, 0, 0), TableRows * TableTexelsPerRow);
		auto Byte = [](float V) { return static_cast<uint8>(FMath::Clamp(FMath::RoundToInt(V * 255.f), 0, 255)); };
		for (int32 R = 1; R < Count && R < TableRows; ++R)
		{
			const FRow& Row = GTable[R];
			if (Row.Id.IsNone()) continue;
			OutPixels[R * 3 + 0] = FColor(Byte(Row.F0 * 10.f), Byte(Row.Roughness), Byte(Row.RoughnessVariation * 0.5f), Row.bMetal ? 255 : Byte(MatteFloor(R) * 0.4f));
			OutPixels[R * 3 + 1] = FColor(Byte(Row.WetAlbedoScale / 2.5f), Byte(Row.WetRoughness), Byte(Row.AgedAlbedoScale / 2.5f), Byte(Row.Dust));
			OutPixels[R * 3 + 2] = FColor(Row.Cell >= 0 ? Byte((Row.Cell + 1) / 16.f) : 0, Byte(Row.TileM / 4.f), Byte(Row.NormalStrength), Byte(Row.HeightDepth));
		}
	}

	int32 WallRow(const FChoice& In)
	{
		auto Pick3 = [&In](float A, float B) // the share of A, then B, then the rest, of this building's hash
		{
			const float U = static_cast<float>((In.Hash >> 4) & 0xFFFF) / 65536.f;
			return U < A ? 0 : (U < A + B ? 1 : 2);
		};
		const bool bDryish = In.Band == 2 /*Dry*/ || In.Band == 3 /*Tropic*/;
		// Data first.
		if (!In.MaterialFact.IsNone())
		{
			FString M = In.MaterialFact.ToString().ToLower();
			M.RemoveFromStart(TEXT("material:"));
			if (Has(M, TEXT("vinyl"))) return VinylSiding;
			if (Has(M, TEXT("brick"))) return BrickCommon;
			if (Has(M, TEXT("galvaniz")) || Has(M, TEXT("zinc"))) return SteelGalvanized;
			if (Has(M, TEXT("rust")) || Has(M, TEXT("corten"))) return SteelRusted;
			if (Has(M, TEXT("metal")) || Has(M, TEXT("steel")) || Has(M, TEXT("alumin")) || Has(M, TEXT("copper"))) return MetalPainted;
			if (Has(M, TEXT("wood")) || Has(M, TEXT("timber")) || Has(M, TEXT("weatherboard")) || Has(M, TEXT("clapboard")) || Has(M, TEXT("siding"))) return WoodSidingPainted;
			if (Has(M, TEXT("stone")) || Has(M, TEXT("granite")) || Has(M, TEXT("marble")) || Has(M, TEXT("limestone")) || Has(M, TEXT("sandstone"))) return StoneLimestone;
			if (Has(M, TEXT("block")) || Has(M, TEXT("cement"))) return ConcretePainted;
			if (Has(M, TEXT("concrete"))) return ConcreteCast;
			if (Has(M, TEXT("stucco")) || Has(M, TEXT("plaster")) || Has(M, TEXT("render")) || Has(M, TEXT("adobe")))
			{
				return bDryish ? StuccoSandFinish : StuccoSmooth;
			}
		}
		// The rules: the coarse kind the wall was already given by the place's construction statistics.
		switch (In.CoarseWall)
		{
		case 1: return BrickCommon;
		case 2: // lap siding: vinyl in most of the North and Northwest (US Census Survey of Construction), painted wood the rest
			if (In.WoodShare >= 0.f) return Pick3(1.f - In.WoodShare, 0.f) == 0 ? VinylSiding : WoodSidingPainted;
			return Pick3(In.Band == 0 || In.Band == 4 ? 0.65f : 0.5f, 0.f) == 0 ? VinylSiding : WoodSidingPainted;
		case 3: return ConcretePainted;
		case 4: return StoneLimestone;
		case 5: return ConcreteCast;
		case 6:
		{
			const int32 P = Pick3(0.78f, bDryish ? 0.17f : 0.12f);
			return P == 0 ? MetalPainted : (P == 1 ? SteelGalvanized : SteelRusted);
		}
		default: // painted render or stucco: sand finish across the desert and the tropics, a smooth or textured coat elsewhere
		{
			const int32 P = Pick3(bDryish ? 0.55f : 0.15f, 0.35f);
			return P == 0 ? StuccoSandFinish : (P == 1 ? StuccoTextured : StuccoSmooth);
		}
		}
	}

	int32 RoofRow(const FRoofChoice& In)
	{
		FString M = In.RoofMaterial.ToLower();
		if (!M.IsEmpty())
		{
			if (Has(M, TEXT("galvaniz"))) return SteelGalvanized;
			if (Has(M, TEXT("metal")) || Has(M, TEXT("steel")) || Has(M, TEXT("copper")) || Has(M, TEXT("zinc")) || Has(M, TEXT("alumin"))) return MetalPainted;
			if (Has(M, TEXT("tile")) || Has(M, TEXT("clay")) || Has(M, TEXT("terracotta"))) return RoofTileClay;
			if (Has(M, TEXT("shingle")) || Has(M, TEXT("asphalt")) || Has(M, TEXT("slate")) || Has(M, TEXT("wood"))) return RoofAsphaltShingle;
			if (Has(M, TEXT("concrete")) || Has(M, TEXT("membrane")) || Has(M, TEXT("tar")) || Has(M, TEXT("gravel")) || Has(M, TEXT("flat"))) return RoofMembrane;
		}
		if (In.bIndustrial) return ((In.Hash >> 3) & 3) == 0 ? SteelGalvanized : MetalPainted;
		if (In.bPitched) return RoofAsphaltShingle;
		return RoofMembrane;
	}
}
