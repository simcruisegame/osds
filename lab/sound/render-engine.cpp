// Renders the pulse engine voice without the editor: a sweep like OSDS.Audio.CarSweeps.
// Build (x64 Native Tools prompt): cl /O2 /EHsc /std:c++17 /I ..\..\Source\OSDS\Public render-engine.cpp
// Run: render-engine <spec.txt> <out-prefix>   (spec: "key value..." lines, see lab/sound/voice2spec.py)
#include "../../Source/OSDS/Private/Audio/OsdsPulseEngineSynth.cpp"
#include "../../Source/OSDS/Private/Audio/OsdsCarAcoustics.cpp"

#include <cstdio>
#include <fstream>
#include <map>
#include <sstream>

static bool ReadSpec(const char* Path, FOsdsPulseEngineSpec& S, double& Limiter, double& Pops, double& Inlet)
{
	std::ifstream F(Path);
	if (!F) return false;
	std::string Line;
	std::vector<int> Banks;
	int Events = 4;
	while (std::getline(F, Line))
	{
		std::istringstream L(Line);
		std::string K;
		if (!(L >> K)) continue;
		double V = 0;
		if (K == "bank_of_event") { int B; while (L >> B) Banks.push_back(B); continue; }
		L >> V;
		if (K == "events") Events = (int)V;
		else if (K == "limiter_rpm") Limiter = V;
		else if (K == "pops") Pops = V;
		else if (K == "cabin_inlet") Inlet = V;
		else if (K == "separate_banks") S.bSeparateBanks = V != 0;
		else if (K == "near_gain") S.NearGain = V;
		else if (K == "far_gain") S.FarGain = V;
		else if (K == "far_delay_ms") S.FarDelayMs = V;
		else if (K == "header_m") S.HeaderM = V;
		else if (K == "header_spread") S.HeaderSpread = V;
		else if (K == "pipe_m") S.PipeM = V;
		else if (K == "tail_m") S.TailM = V;
		else if (K == "muffler_hz") S.MufflerHz = V;
		else if (K == "muffler_q") S.MufflerQ = V;
		else if (K == "straight") S.Straight = V;
		else if (K == "chamber_m") S.ChamberM = V;
		else if (K == "body_hz") S.BodyHz = V;
		else if (K == "body_q") S.BodyQ = V;
		else if (K == "body_gain") S.BodyGain = V;
		else if (K == "rasp_hz") S.RaspHz = V;
		else if (K == "rasp_gain") S.RaspGain = V;
		else if (K == "turbine") S.Turbine = V;
		else if (K == "plenum_hz") S.PlenumHz = V;
		else if (K == "runner_m") S.RunnerM = V;
		else if (K == "intake_gain") S.IntakeGain = V;
		else if (K == "di_tick") S.DiTick = V;
		else if (K == "valvetrain") S.Valvetrain = V;
		else if (K == "block_hz") S.BlockHz = V;
		else if (K == "block_gain") S.BlockGain = V;
		else if (K == "cov") S.Cov = V;
		else if (K == "lope") S.Lope = V;
		else if (K == "cylinder_spread") S.CylinderSpread = V;
		else if (K == "gain") S.Gain = V;
		else if (K == "cabin_exhaust") S.CabinExhaust = V;
		else if (K == "cabin_mech") S.CabinMech = V;
		else if (K == "cabin_near_share") S.CabinNearShare = V;
		else if (K == "tip_jet") S.TipJet = V;
	}
	FOsdsPulseEngineSpec E = FOsdsPulseEngineSpec::EvenFiring(Events, Banks);
	S.FireDeg = E.FireDeg;
	S.Bank = E.Bank;
	return true;
}

static void WriteWav(const std::string& Path, const std::vector<float>& X, int Rate, int Channels = 1)
{
	FILE* F = fopen(Path.c_str(), "wb");
	auto U32 = [F](uint32_t V) { fwrite(&V, 4, 1, F); };
	auto U16 = [F](uint16_t V) { fwrite(&V, 2, 1, F); };
	fwrite("RIFF", 1, 4, F); U32(36 + (uint32_t)X.size() * 2); fwrite("WAVEfmt ", 1, 8, F);
	U32(16); U16(1); U16((uint16_t)Channels); U32(Rate); U32(Rate * 2 * Channels); U16((uint16_t)(2 * Channels)); U16(16); fwrite("data", 1, 4, F); U32((uint32_t)X.size() * 2);
	for (float S : X) { int16_t V = (int16_t)std::max(-32767.0f, std::min(32767.0f, S * 32000.0f)); fwrite(&V, 2, 1, F); }
	fclose(F);
}

int main(int Argc, char** Argv)
{
	if (Argc < 3) { printf("render-engine <spec.txt> <out-prefix> [idle|sweep]\n"); return 1; }
	FOsdsPulseEngineSpec S;
	double Limiter = 6950, Pops = 0, Inlet = 0.5;
	if (!ReadSpec(Argv[1], S, Limiter, Pops, Inlet)) { printf("cannot read %s\n", Argv[1]); return 1; }
	const std::string Problem = S.Check();
	if (!Problem.empty()) { printf("spec: %s\n", Problem.c_str()); return 1; }
	const int Rate = 44100;
	const bool Steady = Argc > 3 && std::string(Argv[3]) == "steady";
	const double IdleRpm = Argc > 4 ? atof(Argv[4]) : 850.0;
	for (int Cabin = 0; Cabin < 2; ++Cabin)
	{
		FOsdsPulseEngineSynth V;
		V.Configure(S, Rate);
		const double Seconds = Steady ? 10.0 : 14.0;
		std::vector<float> X((size_t)(Seconds * Rate));
		const int Block = 512;
		for (size_t At = 0; At < X.size(); At += Block)
		{
			const double T = (double)At / Rate;
			FOsdsPulseEngineSynth::FInputs In;
			In.bCabin = Cabin != 0;
			In.LimiterRpm = Limiter - 25;
			In.PopAmount = Pops;
			In.CabinInletGain = Inlet;
			auto On = [&](double R) { In.Rpm = R; In.Load = 0.95; In.ShaftLoad = 0.8; In.Pedal = 1.0; };
			auto Off = [&](double R) { In.Rpm = R; In.Load = 0.0; In.ShaftLoad = -0.4; In.Pedal = 0.0; };
			if (Steady)
			{
				// 1 s holds: idle, then on and off load at 1500, 3000, 4500, 6000 rpm.
				const int Hold = (int)T;
				const double Rpms[] = { 1500, 3000, 4500, 6000 };
				if (Hold == 0) { Off(IdleRpm); In.Load = 0.12; In.ShaftLoad = 0.0; }
				else if (Hold <= 8) { const double R = Rpms[(Hold - 1) / 2]; if ((Hold - 1) % 2 == 0) On(R); else Off(R); }
				else { Off(850); In.Load = 0.12; In.ShaftLoad = 0.0; }
			}
			else if (T < 1.5) { Off(800); In.Load = 0.12; In.ShaftLoad = 0.0; }
			else if (T < 8.0) On(1500 + 4500 * (T - 1.5) / 6.5);
			else if (T < 10.0) Off(6000 - 3500 * (T - 8.0) / 2.0);
			else if (T < 12.0) On(2500 + 1500 * (T - 10.0) / 2.0);
			else { On(Limiter + 50); }
			const int N = (int)std::min<size_t>(Block, X.size() - At);
			V.Render(&X[At], N, In);
		}
		WriteWav(std::string(Argv[2]) + (Cabin ? "-cabin.wav" : "-outside.wav"), X, Rate);
		// The same through the car's acoustics (FOsdsCarAcoustics): stereo, as the game plays it.
		FOsdsCarAcoustics Space;
		Space.Configure(Rate);
		std::vector<float> St(X.size() * 2);
		Space.Process(X.data(), St.data(), (int)X.size(), Cabin != 0);
		WriteWav(std::string(Argv[2]) + (Cabin ? "-cabin-st.wav" : "-outside-st.wav"), St, Rate, 2);
	}
	return 0;
}
