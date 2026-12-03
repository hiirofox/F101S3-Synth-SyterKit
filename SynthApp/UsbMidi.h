#pragma once

#include <stdint.h>

// Keep the SDK's freestanding scalar typedefs separate from newlib's.
namespace UsbMidiSdk {
#include <types.h>
}
using UsbMidiSdk::virtual_addr_t;

extern "C" {
#include <drivers/intc/plic.h>
#include <drivers/usb/usb.h>
#include <drivers/usb/usb_controller.h>
#include <drivers/usb/usb_device.h>
#include <csr.h>
}

class MidiMsg
{
public:
	virtual int RecvMidi() { return 0; }

	virtual int IsSustainPedalOn() { return 0; }
	virtual int IsSustainPedalOff() { return 0; }
	virtual int IsNoteOn() { return 0; }//channel,note,velocity
	virtual int IsNoteOff() { return 0; }//channel,note
	virtual int GetNote() { return 0; }
	virtual float GetVelocity() { return 0; }
	virtual int GetChannel() { return 0; }
	virtual int IsPitchWheel() { return 0; }//channel,value
	virtual float GetPitchWheel() { return 0; }
	virtual int IsModWheel() { return 0; }//channel,value
	virtual float GetModWheel() { return 0; }
	virtual int IsCC() { return 0; }//channel,number,value
	virtual int GetCCNumber() { return 0; }
	virtual int GetCCValue() { return 0; }

	virtual void SendNoteOn(int, float, int) {}
	virtual void SendNoteOff(int, int) {}
	virtual void SendSustainPedal(int, int) {}
	virtual void SendPitchWheel(float, int) {}
	virtual void SendModWheel(float, int) {}
};

// USB MIDI 1.0 device, one bidirectional virtual cable. Channels are 0 through 15.
// Call from the application loop. Each successful RecvMidi() advances to one event.
class UsbMidi : public MidiMsg
{
public:
	void Init()
	{
		if (open_)
			return;

		autoStart_ = false;
		if (sunxi_plic_startup() != 0)
			return;

		IrqGuard guard;
		sunxi_usb_attach_function(&function_);
		if (sunxi_usb_init() != 0)
			return;
		// Controller 0 is usb0 on Yuzuki Neko. The SDK shares its handle.
		handle_ = usb_controller_open_otg(0);
		open_ = true;
	}

	void Close()
	{
		IrqGuard guard;
		autoStart_ = false;
		if (open_)
			sunxi_usb_deinit();
		handle_ = 0;
		open_ = false;
		ResetState();
		current_ = {};
	}

	int RecvMidi() override
	{
		if (autoStart_)
			Init();
		if (!open_)
			return 0;

		IrqGuard guard;
		sunxi_usb_extern_loop();
		ServiceTx();
		current_ = {};
		while (rxIndex_ < rxCount_) {
			const Event event = rx_[rxIndex_++];
			if (Supported(event)) {
				current_ = event;
				return 1;
			}
		}
		return 0;
	}

	int IsSustainPedalOn() override { return IsControl(64) && current_.value >= 64; }
	int IsSustainPedalOff() override { return IsControl(64) && current_.value < 64; }
	int IsNoteOn() override { return Type() == 0x90 && current_.value != 0; }
	int IsNoteOff() override { return Type() == 0x80 || (Type() == 0x90 && current_.value == 0); }
	int GetNote() override { return current_.key; }
	float GetVelocity() override { return current_.value / 127.0f; }
	int GetChannel() override { return current_.status & 0x0f; }
	int IsPitchWheel() override { return Type() == 0xe0; }
	float GetPitchWheel() override
	{
		const int centered = ((current_.value << 7) | current_.key) - 8192;
		return centered / (centered < 0 ? 8192.0f : 8191.0f);
	}
	int IsModWheel() override { return IsControl(1); }
	float GetModWheel() override { return current_.value / 127.0f; }
	int IsCC() override { return Type() == 0xb0; }
	int GetCCNumber() override { return IsCC() ? current_.key : 0; }
	int GetCCValue() override { return IsCC() ? current_.value : 0; }

	void SendNoteOn(int note, float velocity, int channel) override
	{
		Send(0x90, note, Scale(velocity, 127), channel);
	}
	void SendNoteOff(int note, int channel) override
	{
		Send(0x80, note, 0, channel);
	}
	void SendSustainPedal(int state, int channel) override
	{
		Send(0xb0, 64, state ? 127 : 0, channel);
	}
	void SendPitchWheel(float value, int channel) override
	{
		const int position = value < 0 ? 8192 - Scale(-value, 8192) : 8192 + Scale(value, 8191);
		Send(0xe0, position & 127, position >> 7, channel);
	}
	void SendModWheel(float value, int channel) override
	{
		Send(0xb0, 1, Scale(value, 127), channel);
	}

private:
	struct IrqGuard {
		unsigned long status;
		IrqGuard() { status = csr_read_clear(mstatus, MSTATUS_MIE); }
		~IrqGuard()
		{
			if (status & MSTATUS_MIE)
				csr_set(mstatus, MSTATUS_MIE);
		}
	};

	struct Event {
		uint8_t cin, status, key, value;
	};

	// pid.codes 1209:0001 is a shared private-test ID. Assign a unique VID/PID for distribution.
	static constexpr uint8_t deviceDescriptor_[] = {
		18, USB_DT_DEVICE, 0x00, 0x02, 0, 0, 0, 64,
		0x09, 0x12, 0x01, 0x00, 0x00, 0x01, 0, 1, 0, 1,
	};
	static constexpr uint8_t qualifier_[] = {
		10, USB_DT_DEVICE_QUALIFIER, 0x00, 0x02, 0, 0, 0, 64, 1, 0,
	};
	static constexpr uint8_t language_[] = { 4, USB_DT_STRING, 0x09, 0x04 };
	static constexpr char16_t product_[] = u"YuzukiNeko MIDI";

	static constexpr unsigned outEndpointOffset_ = 9 + 9 + 9 + 9 + 7 + 6 + 6 + 9 + 9;
	static constexpr unsigned inEndpointOffset_ = outEndpointOffset_ + 9 + 5;
	static constexpr uint8_t configDescriptor_[] = {
		9, USB_DT_CONFIG, 101, 0, 2, 1, 0, 0x80, 50,
		9, USB_DT_INTERFACE, 0, 0, 0, USB_CLASS_AUDIO, 1, 0, 0,  // AudioControl
		9, 0x24, 1, 0x00, 0x01, 9, 0, 1, 1,                   // AudioControl header
		9, USB_DT_INTERFACE, 1, 0, 2, USB_CLASS_AUDIO, 3, 0, 0,  // MIDIStreaming
		7, 0x24, 1, 0x00, 0x01, 65, 0,                          // MIDIStreaming header
		6, 0x24, 2, 1, 1, 0,                                   // Embedded IN jack
		6, 0x24, 2, 2, 2, 0,                                   // External IN jack
		9, 0x24, 3, 1, 3, 1, 2, 1, 0,                          // Embedded OUT from jack 2
		9, 0x24, 3, 2, 4, 1, 1, 1, 0,                          // External OUT from jack 1
		9, USB_DT_ENDPOINT, 0, 2, 0, 0, 0, 0, 0,                // Bulk OUT
		5, 0x25, 1, 1, 1,                                       // OUT endpoint to jack 1
		9, USB_DT_ENDPOINT, 0, 2, 0, 0, 0, 0, 0,                // Bulk IN
		5, 0x25, 1, 1, 3,                                       // IN endpoint from jack 3
	};
	static_assert(sizeof(configDescriptor_) == configDescriptor_[2]);
	static_assert(configDescriptor_[outEndpointOffset_ + 1] == USB_DT_ENDPOINT);
	static_assert(configDescriptor_[inEndpointOffset_ + 1] == USB_DT_ENDPOINT);

	static constexpr unsigned TxCapacity = 32;
	static inline uintptr_t handle_ = 0;
	static inline bool autoStart_ = true;
	static inline bool open_ = false;
	static inline uint8_t configuration_ = 0;
	static inline bool inHalted_ = false, outHalted_ = false;
	alignas(4) static inline Event rx_[512 / sizeof(Event)] = {};
	static inline unsigned rxIndex_ = 0, rxCount_ = 0;
	alignas(4) static inline Event tx_[TxCapacity] = {};
	static inline unsigned txFirst_ = 0, txCount_ = 0;
	Event current_ = {};

	int Type() const { return current_.status & 0xf0; }
	bool IsControl(int control) const { return Type() == 0xb0 && current_.key == control; }

	static bool Supported(const Event& event)
	{
		const unsigned type = event.status >> 4;
		if (event.cin != type || (event.key | event.value) > 127)
			return false;
		return type == 8 || type == 9 || type == 11 || type == 14;
	}

	static int Scale(float value, int maxValue)
	{
		if (!(value > 0.0f))
			return 0;
		if (value >= 1.0f)
			return maxValue;
		return static_cast<int>(value * maxValue + 0.5f);
	}

	void Send(uint8_t status, int key, int value, int channel)
	{
		if (static_cast<unsigned>(channel) > 15 || static_cast<unsigned>(key) > 127)
			return;
		if (autoStart_)
			Init();

		IrqGuard guard;
		if (!open_ || !configuration_)
			return;
		if (txCount_ == TxCapacity)
			ServiceTx();
		if (txCount_ == TxCapacity)
			return;
		tx_[(txFirst_ + txCount_) % TxCapacity] = {
			static_cast<uint8_t>(status >> 4), static_cast<uint8_t>(status | channel),
			static_cast<uint8_t>(key), static_cast<uint8_t>(value),
		};
		++txCount_;
		ServiceTx();
	}

	// Called with IRQs masked because the controller shares its endpoint index
	// register with the USB ISR. Queue a packet only when the FIFO can accept it.
	static void ServiceTx()
	{
		if (!configuration_ || !txCount_ || inHalted_)
			return;

		const unsigned endpoint = sunxi_usb_get_ep_in_type() & 0x0f;
		const unsigned previous = usb_controller_get_active_ep(handle_);
		usb_controller_select_active_ep(handle_, endpoint);
		if (usb_device_get_write_data_ready(handle_, USBC_EP_TYPE_TX) == 0) {
			alignas(4) Event packet[TxCapacity];
			const unsigned limit = sunxi_usb_get_ep_max() / sizeof(Event);
			const unsigned count = txCount_ < limit ? txCount_ : limit;
			for (unsigned i = 0; i < count; ++i)
				packet[i] = tx_[(txFirst_ + i) % TxCapacity];

			const unsigned length = count * sizeof(Event);
			const unsigned fifo = usb_controller_select_fifo(handle_, endpoint);
			if (usb_controller_write_packet(handle_, fifo, length, packet) == length &&
				usb_device_write_data_status(handle_, USBC_EP_TYPE_TX, 1) == 0) {
				txFirst_ = (txFirst_ + count) % TxCapacity;
				txCount_ -= count;
			}
		}
		usb_controller_select_active_ep(handle_, previous);
	}

	static void ResetState()
	{
		configuration_ = 0;
		inHalted_ = outHalted_ = false;
		rxIndex_ = rxCount_ = 0;
		txFirst_ = txCount_ = 0;
	}

	static int StartFunction()
	{
		ResetState();
		return 0;
	}

	static int Receive(void* context)
	{
		auto& buffer = *static_cast<sunxi_ubuf_t*>(context);
		if (!buffer.rx_ready_for_data || rxIndex_ != rxCount_)
			return 0;
		const unsigned length = buffer.rx_req_length;
		if (configuration_ && !outHalted_ && length <= sizeof(rx_) && length % sizeof(Event) == 0) {
			__builtin_memcpy(rx_, buffer.rx_req_buffer, length);
			rxIndex_ = 0;
			rxCount_ = length / sizeof(Event);
		}
		buffer.rx_ready_for_data = 0;
		return 0;
	}

	static int Reply(const usb_device_request& req, const void* data, unsigned size)
	{
		const unsigned length = req.length < size ? req.length : size;
		return sunxi_usb_send_setup(length, data) == 0 ? SUNXI_USB_REQ_SUCCESSED : SUNXI_USB_REQ_OP_ERR;
	}

	static void SetEndpoint(uint8_t* descriptor, unsigned address, unsigned packetSize)
	{
		descriptor[2] = address;
		descriptor[4] = packetSize & 0xff;
		descriptor[5] = packetSize >> 8;
	}

	static int ReadDescriptor(const usb_device_request& req)
	{
		const unsigned index = req.value & 0xff;
		const unsigned type = req.value >> 8;
		if (index && type != USB_DT_STRING)
			return SUNXI_USB_REQ_DEVICE_NOT_SUPPORTED;

		switch (type) {
		case USB_DT_DEVICE:
			return Reply(req, deviceDescriptor_, sizeof(deviceDescriptor_));
		case USB_DT_DEVICE_QUALIFIER:
			return Reply(req, qualifier_, sizeof(qualifier_));
		case USB_DT_CONFIG:
		case USB_DT_OTHER_SPEED_CONFIG: {
			uint8_t descriptor[sizeof(configDescriptor_)];
			__builtin_memcpy(descriptor, configDescriptor_, sizeof(descriptor));
			descriptor[1] = type;
			unsigned packetSize = sunxi_usb_get_ep_max();
			if (type == USB_DT_OTHER_SPEED_CONFIG)
				packetSize = packetSize == 512 ? 64 : 512;
			SetEndpoint(descriptor + outEndpointOffset_, sunxi_usb_get_ep_out_type(), packetSize);
			SetEndpoint(descriptor + inEndpointOffset_, sunxi_usb_get_ep_in_type(), packetSize);
			return Reply(req, descriptor, sizeof(descriptor));
		}
		case USB_DT_STRING:
			if (index == 0)
				return Reply(req, language_, sizeof(language_));
			if (index == 1 && req.index == 0x0409) {
				uint8_t string[sizeof(product_)] = { sizeof(product_), USB_DT_STRING };
				for (unsigned i = 0; i < sizeof(product_) / 2 - 1; ++i) {
					string[2 + i * 2] = product_[i] & 0xff;
					string[3 + i * 2] = product_[i] >> 8;
				}
				return Reply(req, string, sizeof(string));
			}
			break;
		}
		return SUNXI_USB_REQ_DEVICE_NOT_SUPPORTED;
	}

	static int EndpointRequest(uint32_t command, const usb_device_request& req)
	{
		unsigned direction;
		if (req.index == sunxi_usb_get_ep_in_type())
			direction = USBC_EP_TYPE_TX;
		else if (req.index == sunxi_usb_get_ep_out_type())
			direction = USBC_EP_TYPE_RX;
		else
			return SUNXI_USB_REQ_DEVICE_NOT_SUPPORTED;

		auto& halted = direction == USBC_EP_TYPE_TX ? inHalted_ : outHalted_;
		if (command == USB_REQ_GET_STATUS) {
			const uint8_t response[] = { static_cast<uint8_t>(halted), 0 };
			return Reply(req, response, sizeof(response));
		}

		const unsigned previous = usb_controller_get_active_ep(handle_);
		usb_controller_select_active_ep(handle_, req.index & 0x0f);
		const bool setHalt = command == USB_REQ_SET_FEATURE;
		int status;
		if (setHalt) {
			status = usb_device_ep_send_stall(handle_, direction);
		}
		else {
			status = usb_device_ep_clear_stall(handle_, direction);
			if (status == 0)
				usb_device_flush_fifo(handle_, direction); // Reset to DATA0.
		}
		usb_controller_select_active_ep(handle_, previous);
		if (status != 0)
			return SUNXI_USB_REQ_OP_ERR;
		halted = setHalt;
		return Reply(req, nullptr, 0);
	}

	static int StandardRequest(uint32_t command, usb_device_request* request, uint8_t*)
	{
		const auto& req = *request;
		const unsigned recipient = req.request_type & USB_REQ_RECIPIENT_MASK;
		const uint8_t zero[] = { 0, 0 };
		switch (command) {
		case USB_REQ_GET_DESCRIPTOR:
			return ReadDescriptor(req);
		case USB_REQ_SET_ADDRESS:
			if (req.value <= 127 && req.index == 0 && req.length == 0)
				return sunxi_usb_set_address(req.value);
			break;
		case USB_REQ_GET_STATUS:
			if (recipient == USB_RECIP_ENDPOINT && req.index != 0 && req.index != USB_DIR_IN)
				return EndpointRequest(command, req);
			if (recipient == USB_RECIP_DEVICE || recipient == USB_RECIP_ENDPOINT ||
				(recipient == USB_RECIP_INTERFACE && req.index < 2))
				return Reply(req, zero, sizeof(zero));
			break;
		case USB_REQ_CLEAR_FEATURE:
		case USB_REQ_SET_FEATURE:
			if (configuration_ && recipient == USB_RECIP_ENDPOINT &&
				req.value == USB_ENDPOINT_HALT && req.length == 0)
				return EndpointRequest(command, req);
			break;
		case USB_REQ_GET_CONFIGURATION:
			return Reply(req, &configuration_, sizeof(configuration_));
		case USB_REQ_SET_CONFIGURATION:
			if (req.value <= 1 && req.index == 0 && req.length == 0) {
				ResetState();
				sunxi_usb_bulk_ep_reset();
				configuration_ = req.value;
				return Reply(req, nullptr, 0);
			}
			break;
		case USB_REQ_GET_INTERFACE:
			if (configuration_ && req.index < 2)
				return Reply(req, zero, 1);
			break;
		case USB_REQ_SET_INTERFACE:
			if (configuration_ && req.index < 2 && req.value == 0 && req.length == 0)
				return Reply(req, nullptr, 0);
			break;
		}
		return SUNXI_USB_REQ_DEVICE_NOT_SUPPORTED;
	}

	static int OtherRequest(uint32_t, usb_device_request*, uint8_t*, uint32_t)
	{
		return SUNXI_USB_REQ_DEVICE_NOT_SUPPORTED;
	}

	static void DmaComplete(void*) {}

	static inline constexpr sunxi_usb_function_ops_t operations_ = {
		StartFunction, StartFunction, ResetState, StandardRequest, OtherRequest, Receive, DmaComplete, DmaComplete,
	};
	static inline constexpr sunxi_usb_function_t function_ = { 0, "USB MIDI 1.0", &operations_ };
};
