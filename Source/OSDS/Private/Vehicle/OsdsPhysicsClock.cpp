// Copyright OSDS contributors. All Rights Reserved.

#include "Vehicle/OsdsPhysicsClock.h"

#include "Engine/World.h"
#include "HAL/PlatformTime.h"
#include "PBDRigidsSolver.h"
#include "Physics/Experimental/PhysScene_Chaos.h"

TSharedPtr<FOsdsPhysicsClock> FOsdsPhysicsClock::Start(UWorld& World)
{
	FPhysScene* Scene = World.GetPhysicsScene();
	Chaos::FPhysicsSolver* Solver = Scene ? Scene->GetSolver() : nullptr;
	if (!Solver) return nullptr;
	const TSharedRef<FOsdsPhysicsClock> Clock = MakeShared<FOsdsPhysicsClock>();
	// The solver's events are not thread safe: add to them on its own thread, inside a step. They hold the clock
	// weakly, so a clock nobody keeps stops by itself.
	Solver->EnqueueCommandImmediate([Solver, Clock]()
	{
		Solver->AddPreAdvanceCallback(FSolverPreAdvance::FDelegate::CreateThreadSafeSP(Clock, &FOsdsPhysicsClock::OnStepStart));
		Solver->AddPostAdvanceCallback(FSolverPostAdvance::FDelegate::CreateThreadSafeSP(Clock, &FOsdsPhysicsClock::OnStepEnd));
	});
	return Clock;
}

void FOsdsPhysicsClock::OnStepStart(double StepS)
{
	StartedAtS = FPlatformTime::Seconds();
}

void FOsdsPhysicsClock::OnStepEnd(double StepS)
{
	// The step the clock was added in has no start.
	if (StartedAtS <= 0.0) return;
	Total.store(Total.load(std::memory_order_relaxed) + FPlatformTime::Seconds() - StartedAtS, std::memory_order_relaxed);
	StartedAtS = 0.0;
}
