// Copyright OSDS contributors. All Rights Reserved.

// The brain of the people and animals without Unreal: every scene, or "bend <kind> <phase> <stride> <moveyaw> <headyaw> <in> <out> <height>" to
// move the points of a mesh (doubles, x y z, Z up) for lab/beings/look.py.

#include "Tests/OsdsBeingScenes.h"

#include <cstdlib>
#include <cstring>

int main(int Num, char** Args)
{
	using namespace OsdsBeings;
	if (Num == 10 && !std::strcmp(Args[1], "bend"))
	{
		const std::string K = Args[2];
		const FShape S = Shape(K == "cow" ? EKind::Cow : K == "beagle" || K == "shepherd" ? EKind::Dog : EKind::Person, std::atof(Args[9]));
		FILE *In = nullptr, *Out = nullptr;
		if (fopen_s(&In, Args[7], "rb") || fopen_s(&Out, Args[8], "wb")) return 2;
		FPoint P;
		while (std::fread(&P, sizeof(P), 1, In) == 1)
		{
			P = Bend(P, S, std::atof(Args[3]), std::atof(Args[4]), std::atof(Args[5]), std::atof(Args[6]));
			std::fwrite(&P, sizeof(P), 1, Out);
		}
		std::fclose(In);
		std::fclose(Out);
		return 0;
	}
	int Bad = 0, All = 0;
	for (const OsdsBeingScenes::FScene& Scene : OsdsBeingScenes::Scenes())
	{
		std::printf("%s\n", Scene.Name);
		for (const OsdsBeingScenes::FCheck& C : Scene.Run())
		{
			std::printf("  %s  %s\n", C.bOk ? "ok  " : "FAIL", C.What.c_str());
			++All;
			Bad += !C.bOk;
		}
	}
	std::printf("%d checks, %d failed\n", All, Bad);
	return Bad ? 1 : 0;
}
