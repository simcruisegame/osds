// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "PixelFormat.h"
#include <atomic>

class UTexture2D;
struct FOsdsBuiltCar;
struct FOsdsGltfModel;
struct FOsdsRigSection;

/**
 * The pictures of the cars round the player (traffic, parked cars, race liveries), made in steps (#280).
 *
 * A worker reads one file at a time, decodes it, shrinks it to what the car needs on the screen, builds its mips and
 * packs them into blocks. The game thread only makes the texture, one a frame. A car whose pictures are not here yet
 * is not shown yet; a rival in a race is there at once, in its body's own colours until its livery is here. Nothing waits
 * for a file. Liveries are read first, then the smaller files.
 *
 * The player's own car does not come here: it keeps its full pictures (OsdsCarMaterials::LoadTexture).
 * osds.Traffic.TextureSteps 0 is the old way for every car. Game thread only, unless it says otherwise.
 */
namespace OsdsCarTextures
{
	/** What a picture holds. Colour: sRGB, with its alpha when it has one. Normal: glTF's (+Y up). Mask: linear (occlusion, roughness, metal). */
	enum class EKind : uint8 { Colour, Normal, Mask };
	enum class EState : uint8 { Waiting, Ready, Failed };

	/** No picture of these cars is drawn from more than this (4096 of a body is 1.8 mm a texel: less than a pixel from the next lane). */
	constexpr int32 MaxSide = 2048;
	constexpr int32 MinSide = 64;
	/**
	 * Screen pixels on a metre of car: a 1440 px high picture with the game's 45 degree vertical view, 4 m away
	 * (a car beside you in the next lane, estimate).
	 */
	constexpr double PixelsPerMetre = 435.0;

	/** osds.Traffic.TextureSteps. Any thread. */
	OSDS_API bool IsOn();

	/** A picture ready for the graphics card. */
	struct FPicture
	{
		/** Level 0 first: 4 x 4 blocks (BC1; BC3 with alpha; BC5 for normals), or BGRA where the size is not whole blocks. */
		TArray<TArray<uint8>> Mips;
		int32 Width = 0, Height = 0;
		EPixelFormat Format = PF_Unknown;
		bool bSRGB = false;

		OSDS_API int64 Bytes() const;
	};

	// ---- Pure, any thread

	/** The longer side to keep of a picture that lies SpanM metres wide on the car (0: not known): halved while it still has the texels the screen shows. */
	OSDS_API int32 SideFor(int32 Width, int32 Height, double SpanM);
	/** Metres of car that one whole width of the picture covers, over these sections (area-weighted, at most 20 m); 0 when they have no UVs. */
	OSDS_API double MeasureSpanM(const TArray<const FOsdsRigSection*>& Sections);
	/** Shrinks, builds the mips and packs. */
	OSDS_API bool Pack(TArray<FColor>&& Pixels, int32 Width, int32 Height, EKind Kind, int32 Side, FPicture& Out);
	/** One channel of a 4 x 4 block in 8 bytes (BC4: half of BC5, and BC3's alpha), and back (for the tests). */
	OSDS_API void PackChannel(const uint8 In[16], uint8 Out[8]);
	OSDS_API void UnpackChannel(const uint8 In[8], uint8 Out[16]);
	/** Reads and packs a file; false when it cannot be read or Stop was set. */
	OSDS_API bool Read(const FString& File, EKind Kind, double SpanM, FPicture& Out, const std::atomic<bool>* Stop = nullptr);

	// ---- The pictures in the game

	struct FWanted
	{
		FString File;
		EKind Kind = EKind::Colour;
		double SpanM = 0.0;
	};

	/** The pictures the car's materials draw with (what OsdsCarMaterials::MakeInstance and the car's clock and screen load). */
	OSDS_API TArray<FWanted> PicturesOf(const FOsdsBuiltCar& Car);
	/** Asks for an owner's pictures (once; asking again only tells the state). Two owners share one picture of a file. bFirst: before all that are not. */
	OSDS_API EState Want(const FString& Owner, const TArray<FWanted>& Pictures, bool bFirst = false);
	/** Whether a car can be shown now; what is missing of it (its model, its pictures) is started. Always Ready when the switch is off. */
	OSDS_API EState WantCar(const FString& CarId);
	/** The same for the pictures of race livery Index of a car that is built (none: Ready). */
	OSDS_API EState WantLivery(const FOsdsBuiltCar& Car, int32 Index);
	/** The file of race livery Index of one of the model's pictures, "<picture>-livery<Index>.<ext>" beside it (a .glb's own pictures: beside the .glb, by their names); empty when there is no such file. */
	OSDS_API FString LiveryFile(const FOsdsGltfModel& Model, int32 Image, int32 Index);
	/** The owner needs its pictures no more: what no other owner wants is dropped, also while it loads. */
	OSDS_API void Cancel(const FString& Owner);
	/** A car's pictures and liveries (its files may have changed). */
	OSDS_API void ForgetCar(const FString& CarId);
	/** The texture, or null while it is not ready. Never reads a file. */
	OSDS_API UTexture2D* Find(const FString& File, EKind Kind);
	/** One step: at most one texture made, and the next file started. The game does it every frame by itself; a test calls it. True when it made one. */
	OSDS_API bool Pump();
	OSDS_API bool IsIdle();
	/** Before the engine goes: stop, and wait for the file being read. */
	OSDS_API void Shutdown();

	/** Since the start, for the tests and the log. */
	struct FCounts
	{
		int32 Read = 0;
		int32 ReadOnGameThread = 0;
		int32 Made = 0;
	};
	OSDS_API FCounts Counts();
}
