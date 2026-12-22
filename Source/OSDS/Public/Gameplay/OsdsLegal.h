// Copyright OSDS contributors. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "Gameplay/OsdsPauseMenu.h"

/**
 * The "Credits and legal" page of the start screen and the pause menu (issue #267). The three notices are
 * word for word the same in README.md, docs/index.html and packaging/windows/end-user-terms.txt; scripts/Test-Helpers.ps1
 * reads them from this file and fails when one of those differs. The full lists stay in CREDITS.md and licenses/.
 */
namespace OsdsLegal
{
	inline constexpr const TCHAR* NotAffiliated = TEXT("OSDS is an independent fan-made simulator. It is not affiliated with, sponsored by or endorsed by any car maker, race track, racing series, team or sponsor. Names belong to their owners and are used only to identify real things.");
	inline constexpr const TCHAR* Safety = TEXT("This is a game. Do not use it for navigation or to learn real driving. Map data can be wrong. Obey real traffic laws.");
	inline constexpr const TCHAR* Privacy = TEXT("Addresses you search are sent to Photon (komoot). The places you drive are sent to map, elevation, photo and weather services. Those services can see your IP address. OSDS collects no analytics.");

	/** The page's rows: a short title and note, and the full text the card at the right shows (FItem::Detail). */
	OSDS_API TArray<SOsdsListMenu::FItem> Items();
	/** The page. It only shows text: B (Esc) goes back. */
	OSDS_API TSharedRef<SOsdsListMenu> Build(bool bPad, TFunction<void()> OnBack);
}
