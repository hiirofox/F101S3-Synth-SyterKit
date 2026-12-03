#pragma once

#include <stdint.h>

class MidiMsg
{
public:
	//rx:
	virtual int HasMidiRecv() {};

	virtual int IsSustainPedalOn() {};
	virtual int IsSustainPedalOff() {};

	virtual int IsNoteOn() {};
	virtual int IsNoteOff() {};

	virtual int GetNote() {};
	virtual float GetVelocity() {};//0~1
	virtual int GetChannel() {};

	virtual int IsPitchWheel() {};
	virtual float GetPitchWheel() {};//-1~1

	virtual int IsModWheel() {};
	virtual float GetModWheel() {};

	//tx:
	virtual void SendNoteOn(int note, float velocity, int channel) {};
	virtual void SendNoteOff(int note, int channel) {};
	virtual void SendSustainPedal(int state, int channel) {};
	virtual void SendPitchWheel(float value, int channel) {};
	virtual void SendModWheel(float value, int channel) {};
};

class UsbMidi :public MidiMsg
{
public:
	void Init();
	void Close();
};
