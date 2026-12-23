// Copyright OSDS contributors. All Rights Reserved.

#include "World/OsdsYardObjects.h"

#include "Knowledge/OsdsPlaceGraph.h"

#include "Dom/JsonObject.h"
#include "Misc/AutomationTest.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "Serialization/JsonReader.h"
#include "Serialization/JsonSerializer.h"

namespace OsdsYardObjects
{
	double FObject::ChanceAt(const FOsdsFactSet& Place) const
	{
		double P = Chance;
		for (const TPair<FName, double>& F : Facts)
		{
			// A fact held at half confidence moves the chance half as far.
			P *= FMath::Lerp(1.0, F.Value, static_cast<double>(FMath::Clamp(Place.Get(F.Key), 0.f, 1.f)));
		}
		return FMath::Clamp(P, 0.0, 0.9);
	}

	bool Parse(const FString& Json, FTable& Out, FString& OutWhy)
	{
		Out = FTable();
		TSharedPtr<FJsonObject> Root;
		const TArray<TSharedPtr<FJsonValue>>* Rows = nullptr;
		if (!FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Json), Root) || !Root.IsValid() || !Root->TryGetArrayField(TEXT("objects"), Rows))
		{
			OutWhy = TEXT("not JSON with an \"objects\" list");
			return false;
		}
		Root->TryGetNumberField(TEXT("most_per_home"), Out.MostPerHome);
		static const TMap<FString, EWhere> Places = { { TEXT("porch"), EWhere::Porch }, { TEXT("wall"), EWhere::Wall }, { TEXT("side"), EWhere::Side },
			{ TEXT("yard"), EWhere::Yard }, { TEXT("drive"), EWhere::Drive } };
		for (const TSharedPtr<FJsonValue>& V : *Rows)
		{
			const TSharedPtr<FJsonObject>* O = nullptr;
			FObject Row;
			FString Where;
			if (!V.IsValid() || !V->TryGetObject(O) || !(*O)->TryGetStringField(TEXT("kind"), Row.Kind) || !(*O)->TryGetStringField(TEXT("where"), Where) || !Places.Contains(Where)
				|| !(*O)->TryGetNumberField(TEXT("chance"), Row.Chance))
			{
				OutWhy = FString::Printf(TEXT("row %d needs a kind, a known where and a chance"), Out.Objects.Num());
				return false;
			}
			Row.Where = Places[Where];
			(*O)->TryGetNumberField(TEXT("pair"), Row.Pair);
			const TSharedPtr<FJsonObject>* Facts = nullptr;
			if ((*O)->TryGetObjectField(TEXT("facts"), Facts))
			{
				for (const auto& F : (*Facts)->Values) Row.Facts.Emplace(FName(*FString(F.Key)), F.Value->AsNumber());
			}
			Out.Objects.Add(MoveTemp(Row));
		}
		return true;
	}

	const FTable& Table()
	{
		static const FTable Shipped = []()
		{
			FTable T;
			FString Text, Why;
			const FString Path = FPaths::Combine(FPaths::ConvertRelativePathToFull(FPaths::ProjectDir()), TEXT("data"), TEXT("knowledge"), TEXT("yard-objects.json"));
			if (!FFileHelper::LoadFileToString(Text, *Path) || !Parse(Text, T, Why))
			{
				UE_LOG(LogTemp, Warning, TEXT("Yard objects: %s: %s"), *Path, Why.IsEmpty() ? TEXT("not there") : *Why);
				T = FTable();
			}
			return T;
		}();
		return Shipped;
	}

	void Choose(const FTable& Table, const FOsdsFactSet& Place, uint32 HomeSeed, TArray<FPick>& Out, const TSet<FString>* Skip)
	{
		Out.Reset();
		bool bSeat = false, bDrive = false;
		auto Draw = [](uint32 H) { return static_cast<double>(MurmurFinalize32(H) & 0xFFFFFF) / 16777216.0; };
		// A different first row for each home, so a full home does not always drop the same last rows.
		const int32 N = Table.Objects.Num();
		const int32 First = N > 0 ? static_cast<int32>(MurmurFinalize32(HomeSeed) % N) : 0;
		for (int32 k = 0; k < N && Out.Num() < Table.MostPerHome; ++k)
		{
			const FObject& O = Table.Objects[(First + k) % N];
			if (Skip && Skip->Contains(O.Kind)) continue;
			const uint32 H = HashCombine(HomeSeed, GetTypeHash(O.Kind));
			if (Draw(H) >= O.ChanceAt(Place)) continue;
			if (O.Where == EWhere::Porch) { if (bSeat) continue; bSeat = true; }
			if (O.Where == EWhere::Drive) { if (bDrive) continue; bDrive = true; }
			FPick P;
			P.Object = &O;
			P.Hash = H;
			P.Count = Draw(H + 1u) < O.Pair ? 2 : 1;
			Out.Add(P);
		}
	}
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsYardObjectsTest, "OSDS.World.YardObjects.PlaceDecides",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsYardObjectsTest::RunTest(const FString& Parameters)
{
	using namespace OsdsYardObjects;
	FTable Bad;
	FString Why;
	TestFalse(TEXT("a row without a place is refused"), Parse(TEXT("{\"objects\":[{\"kind\":\"x\",\"chance\":1}]}"), Bad, Why));
	const FTable& T = Table();
	if (!TestTrue(TEXT("the shipped table loads"), T.Objects.Num() >= 10)) return false;
	FOsdsFactSet South, Desert;
	South.Add(TEXT("region:south"), 1.f, TEXT("test"));
	South.Add(TEXT("climate:humid_subtropical"), 1.f, TEXT("test"));
	Desert.Add(TEXT("region:southwest"), 1.f, TEXT("test"));
	Desert.Add(TEXT("climate:arid"), 1.f, TEXT("test"));
	auto Count = [&](const FOsdsFactSet& Place, const TCHAR* Kind, int32& OutAll)
	{
		int32 N = 0;
		OutAll = 0;
		for (uint32 Home = 0; Home < 4000; ++Home)
		{
			TArray<FPick> Picks, Again;
			Choose(T, Place, Home * 2654435761u, Picks);
			Choose(T, Place, Home * 2654435761u, Again);
			int32 Seats = 0;
			for (int32 i = 0; i < Picks.Num(); ++i)
			{
				N += Picks[i].Object->Kind == Kind ? 1 : 0;
				Seats += Picks[i].Object->Where == EWhere::Porch ? 1 : 0;
				if (Again.Num() != Picks.Num() || Again[i].Object != Picks[i].Object || Again[i].Hash != Picks[i].Hash) return -1;
			}
			if (Picks.Num() > T.MostPerHome || Seats > 1) return -1;
			OutAll += Picks.Num();
		}
		return N;
	};
	int32 SouthAll = 0, DesertAll = 0;
	const int32 SouthRockers = Count(South, TEXT("yard_rocking_chair"), SouthAll), DesertRockers = Count(Desert, TEXT("yard_rocking_chair"), DesertAll);
	TestTrue(TEXT("the same home gets the same things, within the limits"), SouthRockers >= 0 && DesertRockers >= 0);
	TestTrue(FString::Printf(TEXT("more rocking chairs in the South (%d) than in the desert (%d)"), SouthRockers, DesertRockers), SouthRockers > 3 * DesertRockers);
	TestTrue(FString::Printf(TEXT("homes are lived in, not cluttered: %.2f things a home"), SouthAll / 4000.0), SouthAll > 3000 && SouthAll < 8000);
	return true;
}
#endif
