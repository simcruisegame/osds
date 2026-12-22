// Copyright OSDS contributors. All Rights Reserved.

#include "Gameplay/OsdsDunk.h"

#include "Components/PostProcessComponent.h"
#include "Engine/World.h"
#include "GameFramework/PlayerController.h"
#include "Materials/Material.h"
#include "Materials/MaterialInstanceDynamic.h"
#include "Misc/App.h"
#include "Misc/AutomationTest.h"
#if WITH_EDITOR
#include "Materials/MaterialExpressionCustom.h"
#include "Materials/MaterialExpressionScalarParameter.h"
#include "Materials/MaterialExpressionSceneTexture.h"
#include "Materials/MaterialExpressionTime.h"
#endif

FOsdsDunk::EEvent FOsdsDunk::Step(double DepthM, double Dt)
{
	if (Phase == 0)
	{
		WetS = DepthM > DeepM ? WetS + Dt : (WetS >= CountsAfterS ? WetS : 0.0);
		if (WetS < CountsAfterS) return EEvent::None;
		Phase = 1;
		PhaseS = 0.0;
		return EEvent::Sank;
	}
	PhaseS += Dt;
	if (Phase == 1 && PhaseS >= UnderS)
	{
		Phase = 2;
		PhaseS = 0.0;
		return EEvent::PutBack;
	}
	if (Phase == 2 && PhaseS >= DryS)
	{
		Phase = 0;
		WetS = 0.0;
	}
	return EEvent::None;
}

void FOsdsDunk::CarPlaced()
{
	if (Phase == 0) WetS = 0.0;
	if (Phase != 1) return;
	Phase = 2;
	PhaseS = 0.0;
}

float FOsdsDunk::Under() const
{
	if (Phase == 1) return static_cast<float>(FMath::SmoothStep(0.0, 0.6, PhaseS));
	return Phase == 2 ? static_cast<float>(1.0 - FMath::SmoothStep(0.0, 0.5, PhaseS)) : 0.f;
}

float FOsdsDunk::Wet() const
{
	if (Phase == 1) return static_cast<float>(FMath::SmoothStep(0.0, 0.3, PhaseS));
	return Phase == 2 ? static_cast<float>(1.0 - FMath::SmoothStep(0.0, DryS, PhaseS)) : 0.f;
}

#if WITH_EDITOR
namespace
{
	// After the tone curve, under the gauges. 14 is PPI_PostProcessInput0, the picture so far.
	const TCHAR* DunkCode = TEXT(R"HLSL(
float2 vp = GetViewportUV(Parameters);
float aspect = View.ViewSizeAndInvSize.x * View.ViewSizeAndInvSize.w;
float2 off = float2(0.0, 0.0);
float glint = 0.0, shade = 0.0;
// Drops: three sizes; the large ones run down, each column at its own speed.
for (int L = 0; L < 3; ++L)
{
	float s = 7.0 + 8.0 * L;
	float2 p = vp * float2(aspect, 1.0) * s;
	float col = floor(p.x);
	float run = frac(sin(col * 12.9898 + L * 7.13) * 43758.5453);
	p.y -= T * (L == 0 ? 1.1 : 0.35) * run * run * s * 0.25;
	float2 id = floor(p);
	float4 h = frac(sin(float4(dot(id, float2(127.1, 311.7)), dot(id, float2(269.5, 183.3)), dot(id, float2(419.2, 371.9)), dot(id, float2(73.7, 157.3))) + L * 3.7) * 43758.5453);
	float2 d = frac(p) - 0.5 - (h.xy - 0.5) * 0.45;
	d.y *= 0.78;
	float r = lerp(0.10, 0.27, h.z) * saturate(Wet * 1.4);
	float e = length(d) / max(r, 0.001);
	float m = (h.w < 0.75 * Wet) ? 1.0 - smoothstep(0.75, 1.0, e) : 0.0;
	// A drop is a small lens: it shows the view upside down.
	off -= d * m * 1.7 / s * float2(1.0 / aspect, 1.0);
	glint += m * smoothstep(0.45, 0.1, length(d / max(r, 0.001) - float2(-0.35, -0.4)));
	shade += m * smoothstep(0.5, 1.0, e);
}
// A sheet of water over all of it while it is fresh, and the swell under water.
float2 q = vp * float2(aspect, 1.0);
float sheet = Wet * Wet;
off += sheet * 0.006 * float2(sin(q.y * 17.0 - T * 5.0 + 3.0 * sin(q.x * 6.0)), sin(q.x * 13.0 + 2.0 * sin(q.y * 7.0 - T * 4.0)));
off += Under * 0.014 * float2(sin(q.y * 8.0 + T * 2.3), cos(q.x * 7.0 + T * 1.9));
float2 at = clamp(vp + off, 0.002, 0.998);
float3 c = SceneTextureLookup(ViewportUVToSceneTextureUV(at, 14), 14, true).rgb;
if (Under > 0.01)
{
	float2 b = 0.006 * Under * float2(1.0 / aspect, 1.0);
	c += SceneTextureLookup(ViewportUVToSceneTextureUV(clamp(at + b, 0.002, 0.998), 14), 14, true).rgb;
	c += SceneTextureLookup(ViewportUVToSceneTextureUV(clamp(at - b, 0.002, 0.998), 14), 14, true).rgb;
	c += SceneTextureLookup(ViewportUVToSceneTextureUV(clamp(at + float2(b.x, -b.y), 0.002, 0.998), 14), 14, true).rgb;
	c *= 0.25;
	// Lake water takes the red first; light from above.
	float3 deep = c * float3(0.22, 0.62, 0.60) + float3(0.01, 0.07, 0.08) * (1.25 - vp.y);
	c = lerp(c, deep, Under);
}
c *= 1.0 - 0.35 * saturate(shade);
c += 0.35 * saturate(glint) * (0.25 + dot(c, float3(0.3, 0.6, 0.1)));
return c;
)HLSL");
}
#endif

UMaterialInterface* FOsdsDunk::GetMaterial()
{
	static TStrongObjectPtr<UMaterialInterface> Cached;
	if (Cached.IsValid()) return Cached.Get();
	UMaterialInterface* Material = nullptr;
	// Editor builds make it from the code; packaged builds load the copy the OsdsBuildWorldMaterials commandlet saved.
#if !WITH_EDITOR
	Material = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/World/Materials/M_OsdsDunk.M_OsdsDunk"), nullptr, LOAD_NoWarn | LOAD_Quiet);
#else
	if (FApp::CanEverRender() || IsRunningCommandlet())
	{
		UMaterial* Built = NewObject<UMaterial>(GetTransientPackage(), TEXT("M_OsdsDunk"), RF_Transient);
		Built->MaterialDomain = MD_PostProcess;
		auto Add = [&](auto* Expression) { Built->GetExpressionCollection().AddExpression(Expression); return Expression; };
		UMaterialExpressionCustom* Custom = Add(NewObject<UMaterialExpressionCustom>(Built));
		Custom->OutputType = CMOT_Float3;
		Custom->Description = TEXT("OSDS water on the screen");
		Custom->Code = DunkCode;
		Custom->Inputs.Reset();
		auto Input = [&](const TCHAR* Name, UMaterialExpression* Expression)
		{
			FCustomInput In;
			In.InputName = Name;
			In.Input.Connect(0, Expression);
			Custom->Inputs.Add(In);
		};
		// The node makes the picture so far readable in the code.
		UMaterialExpressionSceneTexture* Picture = Add(NewObject<UMaterialExpressionSceneTexture>(Built));
		Picture->SceneTextureId = PPI_PostProcessInput0;
		Input(TEXT("Picture"), Picture);
		for (const TCHAR* Name : { TEXT("Wet"), TEXT("Under") })
		{
			UMaterialExpressionScalarParameter* Parameter = Add(NewObject<UMaterialExpressionScalarParameter>(Built));
			Parameter->ParameterName = Name;
			Parameter->DefaultValue = 0.f;
			Input(Name, Parameter);
		}
		Input(TEXT("T"), Add(NewObject<UMaterialExpressionTime>(Built)));
		Built->GetEditorOnlyData()->EmissiveColor.Connect(0, Custom);
		Built->PreEditChange(nullptr);
		Built->PostEditChange();
		Material = Built;
	}
#endif
	if (Material) Cached.Reset(Material);
	return Material;
}

void FOsdsDunk::Show(APlayerController& Player)
{
	GetMaterial(); // ready before it is needed (kept after the first call)
	const float WetNow = Wet(), UnderNow = Under();
	UPostProcessComponent* Component = View.Get();
	if (WetNow <= 0.f && UnderNow <= 0.f)
	{
		if (Component && Component->bEnabled) Component->bEnabled = false;
		return;
	}
	if (!Component)
	{
		if (!FApp::CanEverRender()) return;
		UMaterialInterface* Material = GetMaterial();
		if (!Material) return;
		Screen.Reset(UMaterialInstanceDynamic::Create(Material, &Player));
		// An actor of its own: a controller is a hidden actor, and a hidden actor's effects are not drawn.
		AActor* Holder = Player.GetWorld()->SpawnActor<AActor>();
		if (!Holder) return;
		Component = NewObject<UPostProcessComponent>(Holder);
		Holder->SetRootComponent(Component);
		Component->bUnbound = true;
		Component->Priority = 100.f;
		Component->AddOrUpdateBlendable(Screen.Get(), 1.f);
		Component->RegisterComponent();
		View = Component;
	}
	Component->bEnabled = true;
	Screen->SetScalarParameterValue(TEXT("Wet"), WetNow);
	Screen->SetScalarParameterValue(TEXT("Under"), UnderNow);
}

#if WITH_DEV_AUTOMATION_TESTS
IMPLEMENT_SIMPLE_AUTOMATION_TEST(FOsdsDunkTest, "OSDS.Gameplay.Dunk",
	EAutomationTestFlags::EditorContext | EAutomationTestFlags::ClientContext | EAutomationTestFlags::EngineFilter)
bool FOsdsDunkTest::RunTest(const FString& Parameters)
{
	FOsdsDunk Dunk;
	int32 Sank = 0, PutBack = 0;
	auto Run = [&](double DepthM, double Seconds)
	{
		for (double T = 0.0; T < Seconds; T += 0.1)
		{
			const FOsdsDunk::EEvent E = Dunk.Step(DepthM, 0.1);
			Sank += E == FOsdsDunk::EEvent::Sank ? 1 : 0;
			PutBack += E == FOsdsDunk::EEvent::PutBack ? 1 : 0;
		}
	};
	Run(0.0, 5.0);
	Run(0.2, 5.0);
	TestEqual(TEXT("a puddle or a shallow ford is driven through"), Sank, 0);
	Run(0.6, 0.5);
	Run(0.0, 1.0);
	TestEqual(TEXT("a quick splash does not count"), Sank, 0);
	TestEqual(TEXT("the screen is dry"), Dunk.Wet(), 0.f);
	Run(0.6, 2.0);
	TestEqual(TEXT("in deep water it is said once"), Sank, 1);
	TestTrue(TEXT("under water, the screen wet"), Dunk.Under() > 0.9f && Dunk.Wet() > 0.9f);
	Run(0.6, 2.0);
	TestEqual(TEXT("then the car is put back, once"), PutBack, 1);
	Run(0.0, 0.2);
	TestTrue(TEXT("back on the road the screen is still wet"), Dunk.Wet() > 0.5f && Dunk.Under() < 0.1f);
	Run(0.0, 1.5);
	TestEqual(TEXT("and dries"), Dunk.Wet(), 0.f);
	TestEqual(TEXT("nothing more is said"), Sank + PutBack, 2);

	// Put on the road by something else while still under water: not put back a second time, and the screen dries.
	Sank = PutBack = 0;
	Run(0.6, 2.0);
	TestEqual(TEXT("under water again"), Sank, 1);
	Dunk.CarPlaced();
	Run(0.0, 0.2);
	TestTrue(TEXT("up at once, the screen wet"), Dunk.Under() < 0.8f && Dunk.Wet() > 0.5f);
	Dunk.CarPlaced();
	TestTrue(TEXT("a drying screen is left to dry"), Dunk.Wet() > 0.5f);
	Run(0.0, 5.0);
	TestEqual(TEXT("not put back again"), PutBack, 0);
	TestEqual(TEXT("dry"), Dunk.Wet(), 0.f);
	return true;
}
#endif
