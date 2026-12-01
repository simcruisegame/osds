// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"

namespace OsdsDlss
{
	/** Starts NGX on the D3D12 device. False, with the reason, where DLSS cannot run. */
	bool Initialize(FString& OutWhyNot);
	void Shutdown();
	/** The feature could not be created or evaluated this run: TSR draws. */
	bool HasFailed();
}
