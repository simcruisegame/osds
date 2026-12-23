// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * Which side of a model is up. glTF says +Y, but some files lie on their side, stand on their nose or are Z up.
 * The shape's proportions do not tell (a van is taller than wide), so the wheels decide: a vehicle stands on them.
 */
namespace OsdsCarUpright
{
	/** The model's side that is up. Order: the player's "Stand it up" steps through it. */
	enum class ESide : uint8 { PlusY, PlusZ, MinusX, PlusX, MinusZ, MinusY, Count };

	/** One surface of the model, in the file's own axes. */
	struct FPart
	{
		TConstArrayView<FVector> Positions;
		TConstArrayView<uint32> Indices;
		/** 0 to 3 when its name says which wheel it belongs to. */
		int32 NamedWheel = INDEX_NONE;
		/** Its material is a tyre's. */
		bool bTyre = false;
	};

	struct FChoice
	{
		ESide Up = ESide::PlusY;
		/** What decided, for the log. */
		const TCHAR* Evidence = TEXT("");
	};

	/**
	 * Strongest evidence first: four named wheels, tyre surfaces, four round tyres on the ground. Without any of them
	 * the file's own up (+Y) stands.
	 */
	OSDS_API FChoice Choose(TConstArrayView<FPart> Parts);

	/** The turn that brings a side up to +Y. */
	OSDS_API FQuat TurnFor(ESide Up);

	/** The side the old rule (the shortest side is up) takes: a second try for a model that does not fit. */
	OSDS_API ESide Shortest(const FVector& Size);

	OSDS_API const TCHAR* ToString(ESide Up);
	OSDS_API bool FromString(const FString& Text, ESide& OutUp);
}
