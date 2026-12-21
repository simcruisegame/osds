// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

/**
 * The one User-Agent the game sends to every outside service (the map helper sends the same,
 * helper/atlas-cache.mjs `userAgent`): the game's name, version and public page. Generic, with no
 * person's name, address or account in it. The version is ProjectVersion in Config/DefaultGame.ini,
 * the only place that holds it (issue #86).
 */
namespace OsdsUserAgent
{
	/** The text for a version, for example "4.3.0". */
	OSDS_API FString For(const FString& Version);
	/** The text for this build. The first call reads the ini, so call it after the engine has loaded its config (not from a static initialiser). */
	OSDS_API const TCHAR* Get();
}
