// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Commandlets/Commandlet.h"
#include "OsdsGroundUpscaleCommandlet.generated.h"

/**
 * Times the ground pictures at four times the size (World/OsdsGroundUpscale) on this PC's graphics card, on
 * photographs already in the map cache, and writes before and after crops (scripts/ground-upscale.ps1 runs it under the
 * GPU test lock):
 *   UnrealEditor-Cmd.exe OSDS.uproject -run=OsdsGroundUpscale -Tiles=x_y,x_y [-Crops=<folder>] -AllowCommandletRendering
 * Nothing is downloaded: the helper answers from its cache, or the tile goes without its map lots.
 */
UCLASS()
class UOsdsGroundUpscaleCommandlet : public UCommandlet
{
	GENERATED_BODY()

public:
	UOsdsGroundUpscaleCommandlet();
	virtual int32 Main(const FString& Params) override;
};
