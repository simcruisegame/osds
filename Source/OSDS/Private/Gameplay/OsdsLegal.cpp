// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsLegal.h"

#include "World/OsdsStatePhotos.h"

namespace OsdsLegal
{
	TArray<SOsdsListMenu::FItem> Items()
	{
		TArray<SOsdsListMenu::FItem> Out;
		auto Add = [&Out](OsdsTheme::EIcon Icon, const TCHAR* Title, const TCHAR* Note, const FString& Detail)
		{
			SOsdsListMenu::FItem Item;
			Item.Icon = Icon;
			Item.Title = Title;
			Item.Note = Note;
			Item.Detail = Detail;
			Out.Add(Item);
		};
		using OsdsTheme::EIcon;
		Add(EIcon::Flag, TEXT("Not affiliated"), TEXT("A fan-made simulator"), NotAffiliated);
		Add(EIcon::Traffic, TEXT("Safety"), TEXT("This is a game"), Safety);
		Add(EIcon::Eye, TEXT("Privacy"), TEXT("What leaves your PC"),
			FString(Privacy) + TEXT("\n\nAt each start the game also asks GitHub for the newest version. You can turn that off in Settings. When you choose Update now, it downloads the new version from GitHub."));
		Add(EIcon::Star, TEXT("Licences"), TEXT("What is free to use, and how"),
			TEXT("The OSDS code is free to use under the MIT licence. Unreal Engine belongs to Epic Games and is not MIT. Art and data keep their own licences.\n\n")
			TEXT("The game comes as it is, with no warranty from OSDS, Epic Games or the makers of the data.\n\n")
			TEXT("The full lists are in the game's folder: CREDITS.txt, DATA-SOURCES.md and licenses."));
		Add(EIcon::Car, TEXT("Road car models"), TEXT("The artists, CC BY 4.0"),
			TEXT("Changed by OSDS. Licence: creativecommons.org/licenses/by/4.0\n\n")
			TEXT("Miata and Porsche 911: Nieve5677\n")
			TEXT("1965 Mustang: Kristian LaGrange\n")
			TEXT("Camaro IROC-Z: Tony\n")
			TEXT("Accord: roflowhale\n")
			TEXT("CR-V: Palma123 JAAT\n")
			TEXT("Tahoe: maznalamri80\n")
			TEXT("Odyssey: MattDoesBlender\n")
			TEXT("Model 3: wintrez\n")
			TEXT("Mini: the CARLA Team\n")
			TEXT("Parked cars: Comrade1280"));
		Add(EIcon::Flag, TEXT("Race car models"), TEXT("The artists, CC BY 4.0"),
			TEXT("Changed by OSDS. Licence: creativecommons.org/licenses/by/4.0\n\n")
			TEXT("Stock cars: SpeedX06, lights by Tristan\n")
			TEXT("Open-wheel and formula cars: CarlosCG31\n")
			TEXT("Prototype: mudkipz321\n")
			TEXT("GT1: Exotic"));
		Add(EIcon::Map, TEXT("Map, hills and photos"), TEXT("\u00A9 OpenStreetMap contributors"),
			TEXT("Map data \u00A9 OpenStreetMap contributors, under the ODbL: openstreetmap.org/copyright. Tiles by OpenFreeMap \u00A9 OpenMapTiles. Search by Photon (komoot). Buildings and parking lots also from the Overture Maps Foundation, with Microsoft, Esri Community Maps contributors (CC BY 4.0), Google and USGS.\n\n")
			TEXT("Elevation and aerial photos: USGS, USDA and Mapzen. Tree heights: WRI and Meta, source imagery \u00A9 2016 Vantor, CC BY 4.0, changed. Climate map: Beck et al. 2023, CC BY 4.0, changed. Place photos: Wikimedia Commons, each by its author."));
		// The states, counties and cities whose photographs are drawn on the ground: out of data/imagery/sources.json, so
		// a new source is credited by its own row.
		const TArray<FString> Photos = OsdsStatePhotos::Credits(OsdsStatePhotos::All());
		for (int32 i = 0; i < Photos.Num(); ++i)
			Add(EIcon::Map, *FString::Printf(TEXT("Ground photos %d of %d"), i + 1, Photos.Num()), TEXT("States, counties and cities"), Photos[i]);
		Add(EIcon::Lights, TEXT("Weather"), TEXT("Open-Meteo and NOAA"),
			TEXT("Weather data by Open-Meteo.com, CC BY 4.0. Airport weather and tides by NOAA."));
		Add(EIcon::Star, TEXT("People by the road"), TEXT("Microsoft Rocketbox, MIT"),
			TEXT("Background people: Microsoft Rocketbox avatars and movements, Copyright \u00A9 2020 Microsoft, MIT. Changed: posed, fewer triangles, textures packed, prints and logos removed."));
		Add(EIcon::Route, TEXT("Street and roadside art"), TEXT("CARLA, Poly Haven and more"),
			TEXT("Trees, plants, rails, fences, road work, street objects and wall textures: the CARLA Team, Computer Vision Center, Barcelona (carla.org), CC BY 4.0 (creativecommons.org/licenses/by/4.0), changed by OSDS.\n\n")
			TEXT("Textures, sky and yard objects: Poly Haven and ambientCG, CC0. Street oak: Innerscene, CC0. Building fronts: Scouser, CC0. Leaves: paramecij, CC0.\n\n")
			TEXT("Nature sounds: US National Park Service recordings (US public domain), changed by OSDS; green tree frogs: NPS / Theresa Thom. The National Park Service does not endorse OSDS."));
		Add(EIcon::Wrench, TEXT("Engine, tools and fonts"), TEXT("Unreal Engine, AMD FSR, Overpass"),
			TEXT("Made with Unreal\u00AE Engine. Unreal\u00AE is a trademark or registered trademark of Epic Games, Inc.\n\n")
			TEXT("AMD FSR: Advanced Micro Devices, Inc., MIT. Real-ESRGAN: Xintao Wang and others, BSD 3-Clause. Aerial eye: part from Satlas by the Allen Institute for AI, ODC-BY 1.0.\n\n")
			TEXT("Fonts: Overpass by Delve Withrington and the Overpass Project Authors, SIL OFL 1.1; Roboto by Christian Robertson, Apache 2.0."));
		return Out;
	}

	TSharedRef<SOsdsListMenu> Build(bool bPad, TFunction<void()> OnBack)
	{
		return SNew(SOsdsListMenu)
			.Title(TEXT("Credits and legal"))
			.Help(TEXT("Who made the parts of this game, and what you should know."))
			.Items(Items())
			.bPad(bPad)
			.OnBack_Lambda([OnBack = MoveTemp(OnBack)]() { OnBack(); });
	}
}
