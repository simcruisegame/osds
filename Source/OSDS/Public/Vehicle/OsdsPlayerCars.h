// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Player cars: cars a player adds without changing the game's own files.
 *
 * Each car is one folder in the player cars folder, named by the car id:
 *   <PlayerCars>/<id>/car.json           a Car file in the data/cars format; its "id" is the folder name
 *   <PlayerCars>/<id>/presentation.json  one presentation profile (the format of a "cars" entry in
 *                                        Content/Vehicles/CarPresentation.json); "model" is relative to the folder
 *   <PlayerCars>/<id>/<model>.glb|.gltf  the glTF model (wheels named wheel_fl .. wheel_rr), with its .bin and images
 *
 * The folder is <Saved>/PlayerCars, or the one given with -OsdsPlayerCars=<dir>. A car of data/cars with the same
 * id always wins. A player car is only data: the safe-load check refuses a folder that holds anything else.
 */
struct FOsdsPlayerCarCheck
{
	FString Id;
	FString Folder;
	/** Absolute path of the model, set when "model" is a safe path inside the car folder. */
	FString ModelPath;
	/** Every rule the car breaks; empty means it passed. */
	TArray<FString> Problems;
	/** Things that load but may look wrong (not reasons to refuse). */
	TArray<FString> Warnings;
	int64 FolderBytes = 0;
	int64 ModelTriangles = -1;

	bool Passed() const { return Problems.IsEmpty(); }
	/** One line: PLAYERCAR PASS|FAIL id=.. problems=.. */
	FString Summary() const;
};

namespace OsdsPlayerCars
{
	/** Limits of the safe-load check (estimates: about 4 x the largest model the game ships, and far above a
	 *  finished Carstellation car of 84,000 triangles and 24 MB). */
	constexpr int64 MaxJsonBytes = 1024 * 1024;
	constexpr int64 MaxModelBytes = 256ll * 1024 * 1024;
	constexpr int64 MaxFolderBytes = 512ll * 1024 * 1024;
	constexpr int32 MaxFiles = 64;
	constexpr int64 MaxTriangles = 2000000;

	/** The player cars folder (absolute, may not exist). */
	OSDS_API FString Folder();
	/** Tests point the folder somewhere else; an empty string restores the default. */
	OSDS_API void SetFolderOverride(const FString& Dir);

	/** Ids of the folders that hold a car.json (not checked yet), sorted. */
	OSDS_API TArray<FString> FindIds();
	/** True when <Folder>/<Id>/car.json exists and data/cars has no car with this id. */
	OSDS_API bool Exists(const FString& Id);
	OSDS_API FString CarFilePath(const FString& Id);
	OSDS_API FString PresentationFilePath(const FString& Id);

	/** The safe-load check without opening the model: id, files, sizes, paths, Car file and profile JSON.
	 *  bLoadModel also reads the glTF (buffers, triangle count) the way the game will. */
	OSDS_API FOsdsPlayerCarCheck Check(const FString& Id, bool bLoadModel);

	/** True when a string from a player file looks like a path out of the car folder: a "../" step, a drive
	 *  ("C:\", "C:/"), a rooted path ("/x", "\x") or a "file:" URI. Web links in source notes are fine.
	 *  Every string of car.json and presentation.json must pass this. */
	OSDS_API bool IsUnsafePathText(const FString& Text);
}
