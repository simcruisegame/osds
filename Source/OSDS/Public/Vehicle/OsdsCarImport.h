// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * "Add your car": turns one .glb model (for example one made with Meshy) into a player car (OsdsPlayerCars) without
 * the player writing any file. The model is copied into <PlayerCars>/<id>/model.glb, the driving data is a copy of a
 * game car's, and the model is fitted once to prove that it works before the car is offered. The player's own file is
 * never changed. Nothing here opens the network.
 */
namespace OsdsCarImport
{
	struct FFoundModel
	{
		FString Path;
		/** A name made from the file name: "Meshy_AI_Red_Coupe_0512_texture.glb" is "Red Coupe". */
		FString Name;
		int64 Bytes = 0;
		FDateTime Modified;
	};

	struct FResult
	{
		bool bOk = false;
		FString Id;
		FString Name;
		/** One plain sentence for the player when it did not work. */
		FString Problem;
		/** The technical reason, for the log. */
		FString Detail;
	};

	/** The newest .glb files in the player's Downloads folder and on the desktop, newest first. */
	OSDS_API TArray<FFoundModel> FindModels(int32 Max);
	/** The same for given folders (tests). */
	OSDS_API TArray<FFoundModel> FindModelsIn(const TArray<FString>& Folders, int32 Max);

	/** The Windows file window, for a .glb. Empty when the player closes it. Game thread. */
	OSDS_API FString PickFile();

	OSDS_API FString NameFromFile(const FString& File);

	/** Make a player car from a model file that drives like BaseCarId. Slow (it reads and fits the whole model): call it
	 *  off the game thread. On failure nothing stays behind. */
	OSDS_API FResult Import(const FString& File, const FString& BaseCarId);

	/** Is this a car the screen made (not one a player wrote by hand)? */
	OSDS_API bool IsImported(const FString& Id);
	OSDS_API TArray<FString> ImportedIds();

	/** The model faces backwards: turn it round. */
	OSDS_API bool TurnRound(const FString& Id, FString& OutError);
	/** The model lies on its side or its roof: put the next side up that has four wheels under it. Slow, as Import: off the game thread. */
	OSDS_API bool StandUp(const FString& Id, FString& OutError);
	/** Delete the game's copy of an imported car. The player's own file stays. */
	OSDS_API bool Remove(const FString& Id, FString& OutError);

	/** A technical error as one plain sentence the player can act on. */
	OSDS_API FString Plain(const FString& Detail);
}
