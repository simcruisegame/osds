// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The Material layer (ADR 0008, issue #178): every wall, trim, window and roof of a building
 * resolves to one entry of the Material knowledge (data/knowledge/materials.json), and the building
 * shader answers light with that entry's numbers (roughness, specular, wet response) instead of one
 * hand-set look for all of them.
 *
 * A building's mesh carries the entry's ROW in the integer part of UV1.y, above the coarse wall kind
 * (OsdsWallMaterial: the coursing the shader draws): code = coarse + 8 * row. Row 0 is "no entry"
 * (the layer is off, or the surface is not a building material), and the shader then behaves as it
 * did before the layer.
 */
namespace OsdsMaterialLayer
{
	/** The Material knowledge entries a building surface can resolve to; the value is the row (1-based) in the table texture. */
	enum ERow : int32
	{
		None = 0,
		BrickCommon = 1,
		StuccoSmooth,
		StuccoTextured,
		StuccoSandFinish,
		ConcretePainted,   // painted block and render over masonry
		ConcreteCast,      // bare cast and precast concrete
		StoneLimestone,
		VinylSiding,
		WoodSidingPainted,
		MetalPainted,      // painted ribbed panels and roofs
		SteelGalvanized,
		SteelRusted,
		RoofAsphaltShingle,
		RoofTileClay,
		RoofMembrane,
		GlassCurtain,      // the panes of windows and curtain walls
		Count
	};

	/** The coarse wall kinds (the integer's low three bits) are OsdsWallMaterial::Render..Metal, 0-6. */
	inline constexpr int32 CoarseBits = 8;

	/** The Material knowledge id of a row (for example "surface:brick_common"); none for row 0. */
	OSDS_API FName IdOf(int32 Row);
	/** The row of a knowledge id, 0 if it is not a building material. */
	OSDS_API int32 RowOf(FName Id);

	/** What the layer needs of a knowledge entry, read from materials.json and the shading table below. */
	struct FRow
	{
		FName Id;
		FLinearColor Albedo = FLinearColor(0.5f, 0.5f, 0.5f); // linear base colour (a metal's is its F0 colour)
		float F0 = 0.04f;                                     // specular reflectance at normal incidence (dielectrics)
		float Roughness = 0.9f;
		bool bMetal = false;
		float WetAlbedoScale = 1.f, WetRoughness = 0.3f;      // wet: the colour is multiplied, the roughness replaced
		float AgedAlbedoScale = 1.f;
		float Dust = 0.f;                                     // how far dust can blend in
		/** The scan the texture detail comes from (the cell of the atlas, -1 none), how big one tile is, and how strong it is. */
		int32 Cell = -1;
		float TileM = 1.5f;
		float NormalStrength = 0.5f;   // the scan's normal map scale, 0-1
		float RoughnessVariation = 0.5f; // how far the scan's roughness moves the knowledge's roughness, 0-1
		float HeightDepth = 0.5f;      // how strongly low spots in the scan collect dirt, 0-1
	};

	/** The table, one entry per row (index = row); entry 0 is empty. Empty if the knowledge file cannot be read. */
	OSDS_API const TArray<FRow>& Table();
	/** Reads the knowledge from this folder's data/knowledge/materials.json again (tests). */
	OSDS_API void Reload(const FString& KnowledgeJsonPath = FString());

	/**
	 * The table as the shader reads it: 3 texels (RGBA8, linear) per row, one row per table row.
	 *   texel 0: F0 x 10, roughness, roughness variation / 2, 1 for a metal, else the matte floor x 0.4
	 *   texel 1: wet albedo scale / 2.5, wet roughness, aged albedo scale / 2.5, dust
	 *   texel 2: atlas cell + 1 over 16 (0 none), tile size over 4 m, normal strength, height depth
	 */
	inline constexpr int32 TableTexelsPerRow = 3;
	inline constexpr int32 TableRows = 32;
	/**
	 * How smooth a dry, non-metal surface may ever get, whatever the scan or the weathering says (0 for metals and
	 * glass): the one rule that keeps walls from shining like plastic. Flat wall paint reflects at most 5 gloss
	 * units at 60 degrees (Rodda's gloss table); the floors sit on the matte side of that (estimates).
	 */
	OSDS_API float MatteFloor(int32 Row);
	OSDS_API void BuildTexels(TArray<FColor>& OutPixels);

	/** The atlas: 4 x 3 cells of 1024 px, each a CC0 scan (Poly Haven, data/art/cc0, fetched by scripts/fetch-cc0.ps1). */
	inline constexpr int32 AtlasCellPx = 1024;
	inline constexpr int32 AtlasColumns = 4;
	inline constexpr int32 AtlasRows = 3;
	/** The Poly Haven set of each atlas cell (index = Row::Cell), or an empty name. */
	OSDS_API FString AtlasSetOfCell(int32 Cell);
	inline constexpr int32 AtlasCells = AtlasColumns * AtlasRows;

	/** The inputs for choosing the knowledge entry of a wall: the building's own data, else the rules. */
	struct FChoice
	{
		int32 CoarseWall = 0;       // OsdsWallMaterial of the wall (0 render ... 6 metal)
		FName MaterialFact;         // the strongest material:* fact (OSM building:material), or none
		int32 Band = 0;             // EBuildingBand of the place (0 North, 1 South, 2 Dry, 3 Tropic, 4 Wet)
		bool bHouse = false;
		bool bCurtain = false;
		float WoodShare = -1.f;     // of the siding, how much is painted wood (OsdsWallMix); under 0: the rule below
		uint32 Hash = 0;            // the building's stable hash
	};
	/** The row a wall resolves to: the mapped material first (wood or vinyl, plaster or concrete, copper or steel), else the coarse kind with this place's finish. */
	OSDS_API int32 WallRow(const FChoice& In);
	/** The row of a roof: the mapped roof:material first, else the form's and the place's rules. */
	struct FRoofChoice
	{
		FString RoofMaterial;       // OSM roof:material (through Overture), or empty
		bool bPitched = false;
		int32 Band = 0;             // EBuildingBand of the place
		bool bIndustrial = false;
		uint32 Hash = 0;
	};
	OSDS_API int32 RoofRow(const FRoofChoice& In);

	/** UV1.y of a surface: the code (coarse + 8 x row) and the building's seed bin (see OsdsWallMaterial::Pack). */
	inline int32 Code(int32 Coarse, int32 Row) { return Coarse + CoarseBits * Row; }
	inline int32 CoarseOf(int32 Code) { return Code & (CoarseBits - 1); }
	inline int32 RowOfCode(int32 Code) { return Code >> 3; }

	/** The layer is on unless -OsdsNoMaterialLayer (the A/B for the before frames); off also when the knowledge file is missing. */
	OSDS_API bool IsOn();
	OSDS_API void SetOn(bool bOn);
}
