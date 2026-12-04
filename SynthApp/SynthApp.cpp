#include <stdio.h>
#include <math.h>
#include <stdint.h>
#include <stdarg.h>
#include <string.h>

#include "SynthApp.h"
#include "WaveOut.h"
#include "utils.h"
#include "BaremmapTest.h"
#include "UsbMidi.h"
extern "C" int coremark_main(void);

constexpr static int NumSamples = 512;
constexpr static float SampleRate = 44100.;
float recl[NumSamples];
float recr[NumSamples];
float wavl[NumSamples];
float wavr[NumSamples];
WaveOut wo;
float t = 0.;
uint64_t timeProc = 0, timeCycle = 0;
int RunSynth(void)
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
			if (IsTtyCancel())break;
		}
	}
	wo.Close();
	return -1;
}
UsbMidi umidi;
void RunUsbMidiTest()
{
	umidi.Init();
	for (;;)
	{
		if (IsTtyCancel())break;
		udelay(10000);

		while (umidi.RecvMidi())
		{
			if (umidi.IsNoteOn())
			{
				int note = umidi.GetNote();
				float vel = umidi.GetVelocity();
				int ch = umidi.GetChannel();
				MyPrintf("NoteOn: ch=%d note=%d vel=%f\n", ch, note, vel);
			}
			else if (umidi.IsNoteOff())
			{
				int note = umidi.GetNote();
				int ch = umidi.GetChannel();
				MyPrintf("NoteOff: ch=%d note=%d\n", ch, note);
			}
			else if (umidi.IsSustainPedalOn())
			{
				int ch = umidi.GetChannel();
				MyPrintf("SustainPedalOn: ch=%d\n", ch);
			}
			else if (umidi.IsSustainPedalOff())
			{
				int ch = umidi.GetChannel();
				MyPrintf("SustainPedalOff: ch=%d\n", ch);
			}
			else if (umidi.IsPitchWheel())
			{
				float value = umidi.GetPitchWheel();
				int ch = umidi.GetChannel();
				MyPrintf("PitchWheel: ch=%d value=%f\n", ch, value);
			}
			else if (umidi.IsModWheel())
			{
				float value = umidi.GetModWheel();
				int ch = umidi.GetChannel();
				MyPrintf("ModWheel: ch=%d value=%f\n", ch, value);
			}
			else if (umidi.IsCC())
			{
				int number = umidi.GetCCNumber();
				int value = umidi.GetCCValue();
				int ch = umidi.GetChannel();
				MyPrintf("CC: ch=%d number=%d value=%d\n", ch, number, value);
			}
		}
	}
	umidi.Close();
}

char cmd[256];
int SynthApp(void)//tty
{
	for (;;)
	{
		MyPrintf("> ");
		int len = MyGets(cmd, 256);
		if (strcmp(cmd, "runsyn") == 0)
		{
			RunSynth();
		}
		else if (strcmp(cmd, "runmidi") == 0)
		{
			RunUsbMidiTest();
		}
		else if (strcmp(cmd, "rb2fel") == 0)
		{
			RebootToFel();
		}
		else if (strcmp(cmd, "testmmap") == 0 || strncmp(cmd, "testmmap ", 9) == 0)
		{
			BareMmapTest(cmd + 8);
		}
		else if (strcmp(cmd, "mmapperf") == 0 || strncmp(cmd, "mmapperf ", 9) == 0)
		{
			BareMmapPerf(cmd + 8);
		}
		else if (strcmp(cmd, "testsd") == 0)
		{
			SdcardTest();
		}
		else if (strcmp(cmd, "coremark") == 0)
		{
			coremark_main();
		}
		else if (len > 0)
		{
			MyPrintf("Unknown command: %s\n", cmd);
		}

	}
}
