#include <stdio.h>

#include "SynthApp.h"
#include "WaveOut.h"

namespace {
constexpr int SampleRate = 48000;
constexpr int Frames = 128;
constexpr int Blocks = 3;

// 440 Hz at 48 kHz is exactly 11 cycles in 1200 samples. Resetting the
// oscillator there keeps the phase continuous and bounds rounding drift.
constexpr int TonePeriod = 1200;
constexpr double SinStep = 0.057564026959567284;
constexpr double CosStep = 0.9983418166140283;
static WaveOut wave;
}

int SynthApp(void)
{
	float left[Frames];
	float right[2][Frames] = {};
	unsigned capture = 0;
	int phase = 0;
	double sine = 0.0;
	double cosine = 1.0;

	printf("SynthApp: I2S0 48 kHz, L=440 Hz, R=input R\n");
	wave.Init(SampleRate, Frames, Blocks);
	while (wave.IsOpen()) {
		for (int i = 0; i < Frames; ++i) {
			left[i] = static_cast<float>(0.20 * sine);
			const double nextSine = sine * CosStep + cosine * SinStep;
			cosine = cosine * CosStep - sine * SinStep;
			sine = nextSine;
			if (++phase == TonePeriod) {
				phase = 0;
				sine = 0.0;
				cosine = 1.0;
			}
		}
		wave.ProcessBlock(nullptr, right[capture], left, right[capture ^ 1u], Frames);
		capture ^= 1u;
	}

	wave.Close();
	return -1;
}
