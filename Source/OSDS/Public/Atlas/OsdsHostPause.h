// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

class IHttpResponse;

/**
 * "Slow down" from an outside service, for every request the game sends itself (the map helper has the same care in
 * helper/atlas-cache.mjs). A host that answers 429 or 503 is left alone, all of it, by the whole game:
 * for as long as its Retry-After says (6 hours at most), else for a minute, longer with each refusal in a row,
 * and up to a quarter longer still by chance, so many players do not come back at the same moment.
 *
 * Before a request: IsPaused. After an answer: Heard. A caller that finds a host paused goes on without the answer.
 * Any thread. This computer's own services (a local model) are never paused.
 */
namespace OsdsHostPause
{
	/** "https://Example.org:443/a?b" -> "example.org"; empty when there is none. Pure. */
	OSDS_API FString HostOf(const FString& Url);
	/** A Retry-After header (seconds, or an HTTP date) as seconds from now; below 0 when there is none or it makes no sense. Pure. */
	OSDS_API double RetryAfterSeconds(const FString& Header, const FDateTime& NowUtc);
	/** The pause after the n-th refusal in a row (from 1). RetryAfter below 0: not given. Chance 0 to 1. Pure. */
	OSDS_API double WaitSeconds(int32 Refusals, double RetryAfter, double Chance);
	/** 429 or 503 when the answer says so, else 0. The ArcGIS services also send it as {"error":{"code":429}} with code 200. Pure. */
	OSDS_API int32 RefusalCode(int32 Code, const TArray<uint8>& Body);

	OSDS_API bool IsPaused(const FString& Url);
	/** Seconds until the host may be asked again; 0 when it may be now. */
	OSDS_API double SecondsLeft(const FString& Url);
	/** Note an answer (null: none came). True when the host refused: the answer holds no data, and the host is paused. */
	OSDS_API bool Heard(const FString& Url, const TSharedPtr<IHttpResponse, ESPMode::ThreadSafe>& Response);
	/** The same from the answer's parts. Date: its Date header, the host's own clock for a Retry-After date; this PC's clock when it has none. */
	OSDS_API bool Heard(const FString& Url, int32 Code, const FString& RetryAfter, const TArray<uint8>& Body, const FString& Date = FString());

	/** For the tests: forget a host, and move the clock on. */
	OSDS_API void Forget(const FString& Url);
	OSDS_API void SkipSeconds(double Seconds);
}
