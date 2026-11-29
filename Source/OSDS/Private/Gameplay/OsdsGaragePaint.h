// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class UOsdsCarPresentationComponent;

namespace OsdsGaragePaint
{
	struct FChoice
	{
		FString Id;
		FString Name;
		FLinearColor BaseColor;
	};

	/** Empty for unsupported cars. Entry zero restores the car's own paint. */
	const TArray<FChoice>& Choices(const FString& CarId);
	int32 LoadChoice(const FString& CarId, const FString& SaveDir);
	bool SaveChoice(const FString& CarId, const FString& SaveDir, int32 Index);
	bool ApplyChoice(UOsdsCarPresentationComponent& Car, int32 Index);
}
