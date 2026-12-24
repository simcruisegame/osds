// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/** -OsdsCarParade[=DIR]: every drivable car in turn, changed as the car list does and driven along the road for a few seconds, one picture from the seat and one from behind, one log line each. */
namespace OsdsCarParade
{
	void StartIfAsked(UWorld* World);
}
