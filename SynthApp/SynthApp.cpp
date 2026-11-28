#include <stdio.h>
#include <math.h>
#include <stdint.h>
#include <stdarg.h>

#include "SynthApp.h"
#include "WaveOut.h"

extern "C" uint64_t time_us(void);
extern "C" int uart_putchar(int c);
static int MyPrintf(const char* fmt, ...)
{
	char buffer[256];
	va_list args;
	va_start(args, fmt);
	const int len = vsnprintf(buffer, sizeof(buffer), fmt, args);
	va_end(args);
	if (len < 0) return len;
	const int capacity = static_cast<int>(sizeof(buffer)) - 1;
	const int count = len < capacity ? len : capacity;
	for (int i = 0; i < count; ++i)
		uart_putchar(static_cast<unsigned char>(buffer[i]));
	return len;
}

constexpr static int NumSamples = 512;
constexpr static float SampleRate = 44100.;
float recl[NumSamples];
float recr[NumSamples];
float wavl[NumSamples];
float wavr[NumSamples];

WaveOut wo;

float t = 0.;


uint64_t timeProc = 0, timeCycle = 0;

int SynthApp(void)
{
	wo.Init(SampleRate, NumSamples, 2);
	for (int cycle = 0; wo.IsOpen(); ++cycle) {
		uint64_t time1 = time_us();
		for (int i = 0; i < NumSamples; ++i)
		{
			float v = sin(t * 2. * 3.141592653589);
			t += 440. / SampleRate;
			t -= (int)t;

			wavl[i] = recl[i] + v * 0.2;
			wavr[i] = recr[i];
		}
		uint64_t time2 = time_us();
		wo.ProcessBlock(recl, recr, wavl, wavr, NumSamples);
		uint64_t time3 = time_us();

		timeProc += time2 - time1;
		timeCycle += time3 - time1;
		if (cycle % 20 == 0)
		{
			double usage = (double)timeProc / timeCycle;
			MyPrintf("CPU usage:%f%%\n", usage * 100.);
		}
	}
	wo.Close();
	return -1;
}
