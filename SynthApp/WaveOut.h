#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

extern "C" {
uint64_t time_us(void);
void flush_dcache_range(uint64_t start, uint64_t end);
void invalidate_dcache_range(uint64_t start, uint64_t end);
}

// F101S3 I2S0 master on PE0–PE4. The application owns DMA channels 0 and 1.
class WaveOut
{
public:
	WaveOut() = default;
	WaveOut(const WaveOut&) = delete;
	WaveOut& operator=(const WaveOut&) = delete;

	void Init(float sampleRate = 48000.0f, int blockSize = 512, int numBlocks = 2)
	{
		Close();
		if (owner_ || blockSize < 8 || blockSize > MaxBlockFrames ||
		    numBlocks < 2 || numBlocks > MaxBlocks) {
			printf("WaveOut: expected 8-1024 frames, 2-8 blocks, and idle I2S0\n");
			return;
		}

		const unsigned blockBytes = blockSize * sizeof(Frame);
		stride_ = (blockBytes + CacheLine - 1) / CacheLine;
		if (stride_ * numBlocks > RingLines) {
			printf("WaveOut: DMA ring exceeds 32 KiB per direction\n");
			return;
		}

		// The FARD application and its DMA storage use the physical PSRAM window.
		const uintptr_t address = reinterpret_cast<uintptr_t>(this);
		if (address < 0x40000000u || address > 0x41000000u - sizeof(*this)) {
			printf("WaveOut: DMA storage must be in PSRAM\n");
			return;
		}

		Reg(Ccu + 0x070c) |= 1u | (1u << 16); // DMA bus gate and reset release
		Reg(Ccu + 0x0804) |= 1u;              // DMA MBUS gate
		IoFence();
		if ((Reg(TxDma + DmaEnable) | Reg(RxDma + DmaEnable)) & 1u) {
			printf("WaveOut: DMA channels 0/1 are busy\n");
			return;
		}

		const ClockPlan* clock = &DefaultClock;
		if (sampleRate != DefaultClock.rate) {
			for (const ClockPlan& plan : OtherClocks) {
				if (sampleRate == plan.rate) {
					clock = &plan;
					break;
				}
			}
			if (clock == &DefaultClock)
				printf("WaveOut: unsupported sample rate, falling back to 48000 Hz\n");
		}

		if (clock->fractional && !EnableAudioClock(true)) {
			printf("WaveOut: 44.1 kHz PLL unavailable, falling back to 48000 Hz\n");
			clock = &DefaultClock;
		}
		if (!clock->fractional && !EnableAudioClock(false)) {
			printf("WaveOut: PLL_AUDIO1 unavailable\n");
			return;
		}

		sampleRate_ = clock->rate;
		reportedXrun_ = false;
		suppressedXruns_ = 0;
		blockFrames_ = blockSize;
		numBlocks_ = numBlocks;
		owner_ = this;
		Reg(Dma + 0x20) |= 3u; // Nonsecure DMA access for channels 0 and 1.
		Reg(Dma + 0x28) |= 7u; // Keep the controller and channel clocks available.
		Reg(Dma + 0x00) &= ~0xffu; // Poll the channels without routing interrupts.
		Reg(Dma + 0x10) = 0xffu;

		ConfigureI2s(*clock);
		ConfigureRing(tx_, true, blockBytes);
		ConfigureRing(rx_, false, blockBytes);
		StartChannel(RxDma, rx_);
		StartChannel(TxDma, tx_);
		IoFence();
		Reg(I2s + IntCtl) = DmaRequests;
		Reg(I2s + Control) = MasterI2s | (1u << 8) | 7u; // SDO0, TX, RX, global
		open_ = true;
	}

	// Buffers are planar floats in [-1, 1]. Null inputs are discarded and null
	// outputs play silence. The call returns once all frames have been copied.
	void ProcessBlock(float* inl, float* inr, const float* outl, const float* outr,
	                  int numSamples)
	{
		if (!open_ || numSamples <= 0)
			return;

		int written = 0;
		int read = 0;
		uint64_t lastProgress = time_us();
		while (written < numSamples || read < numSamples) {
			const uint32_t txReady = Pending(TxDma, tx_);
			const uint32_t rxReady = Pending(RxDma, rx_);
			if (txReady >= numBlocks_ || rxReady >= numBlocks_) {
				RecoverXrun();
				continue;
			}

			bool progressed = false;
			if (written < numSamples && txReady) {
				const int count = Chunk(tx_, numSamples - written);
				Frame* frames = Period(tx_, tx_.slot);
				if (!tx_.offset)
					memset(frames, 0, blockFrames_ * sizeof(Frame));
				for (int i = 0; i < count; ++i) {
					frames[tx_.offset + i] = {
						Encode(outl ? outl[written + i] : 0.0f),
						Encode(outr ? outr[written + i] : 0.0f),
					};
				}
				Clean(frames, blockFrames_ * sizeof(Frame));
				if (Pending(TxDma, tx_) >= numBlocks_) {
					RecoverXrun();
					continue;
				}
				written += count;
				Advance(tx_, count);
				progressed = true;
			}

			if (read < numSamples && rxReady) {
				const int count = Chunk(rx_, numSamples - read);
				const Frame* frames = Period(rx_, rx_.slot);
				Invalidate(frames, blockFrames_ * sizeof(Frame));
				for (int i = 0; i < count; ++i) {
					const Frame& frame = frames[rx_.offset + i];
					if (inl)
						inl[read + i] = Decode(frame.left);
					if (inr)
						inr[read + i] = Decode(frame.right);
				}
				if (Pending(RxDma, rx_) >= numBlocks_) {
					RecoverXrun();
					continue;
				}
				read += count;
				Advance(rx_, count);
				progressed = true;
			}

			if (progressed) {
				lastProgress = time_us();
			} else if (time_us() - lastProgress >= 100000) {
				Fail("DMA timeout");
				return;
			}
		}
	}

	void Close()
	{
		if (owner_ != this)
			return;

		open_ = false;
		Reg(I2s + IntCtl) = 0;
		Reg(I2s + Control) = 0;
		Reg(TxDma + DmaEnable) = 0;
		Reg(RxDma + DmaEnable) = 0;
		IoFence();
		Reg(Dma + 0x10) = 0xffu;
		Reg(I2s + ClockDiv) = 0;
		Reg(Ccu + 0x0a10) &= ~(1u << 31);
		Reg(Ccu + 0x0a20) &= ~(1u | (1u << 16));
		Reg(PortE) = (Reg(PortE) & ~PinMuxMask) | savedMux_;
		Reg(PortE + 0x14) = (Reg(PortE + 0x14) & ~PinMuxMask) | savedDrive_;
		Reg(PortE + 0x24) = (Reg(PortE + 0x24) & ~PinPullMask) | savedPull_;
		owner_ = nullptr;
	}

	bool IsOpen() const { return open_; }
	unsigned GetSampleRate() const { return open_ ? sampleRate_ : 0; }

private:
	static constexpr uintptr_t Ccu = 0x02001000;
	static constexpr uintptr_t PortE = 0x02000000 + 4 * 0x30;
	static constexpr uintptr_t I2s = 0x02032000;
	static constexpr uintptr_t Dma = 0x03002000;
	static constexpr uintptr_t TxDma = Dma + 0x100;
	static constexpr uintptr_t RxDma = Dma + 0x140;
	static constexpr unsigned CacheLine = 64;
	static constexpr int MaxBlockFrames = 1024;
	static constexpr unsigned MaxBlocks = 8;
	static constexpr unsigned RingLines = 512;
	static constexpr uint32_t PinMuxMask = 0x000fffff;
	static constexpr uint32_t PinPullMask = 0x3ff;

	enum I2sRegister {
		Control = 0x00, Format0 = 0x04, Format1 = 0x08, IntStatus = 0x0c,
		RxFifo = 0x10, FifoCtl = 0x14, IntCtl = 0x1c, TxFifo = 0x20,
		ClockDiv = 0x24, TxCount = 0x28, RxCount = 0x2c, ChannelCfg = 0x30,
		TxSelect = 0x34, TxMap = 0x48, RxSelect = 0x64, RxMap = 0x74,
	};
	enum DmaRegister {
		DmaEnable = 0x00, DmaPause = 0x04, DmaDescriptor = 0x08,
		DmaMode = 0x28, DmaPackages = 0x30,
	};

	static constexpr uint32_t MasterI2s = (1u << 18) | (1u << 17) | (1u << 4);
	static constexpr uint32_t DmaRequests = (1u << 7) | (1u << 3);

	struct ClockPlan {
		unsigned rate;
		uint8_t bclk;
		uint8_t mclk;
		bool fractional;
	};

	// Divider encodings from the I2S0 CLKDIV register. BCLK is always 64 × Fs.
	// MCLK is 256 × Fs except at 32 kHz (384 ×) and 192 kHz (128 ×).
	static constexpr ClockPlan DefaultClock{48000, 5, 2, false};
	static constexpr ClockPlan OtherClocks[] = {
		{8000, 10, 6, false}, {12000, 9, 5, false}, {16000, 8, 4, false},
		{24000, 7, 3, false}, {32000, 6, 2, false}, {96000, 3, 1, false},
		{192000, 2, 1, false},
		{11025, 11, 7, true}, {22050, 9, 5, true}, {44100, 7, 3, true},
		{88200, 5, 2, true}, {176400, 3, 1, true},
	};

	struct Frame {
		int32_t left;
		int32_t right;
	};
	struct alignas(CacheLine) Descriptor {
		uint32_t config;
		uint32_t src;
		uint32_t dst;
		uint32_t bytes;
		uint32_t wait;
		uint32_t next;
	};
	struct Ring {
		Descriptor descriptors[MaxBlocks];
		alignas(CacheLine) Frame samples[RingLines * CacheLine / sizeof(Frame)];
		uint32_t handled;
		unsigned slot;
		int offset;
	};

	static volatile uint32_t& Reg(uintptr_t address)
	{
		return *reinterpret_cast<volatile uint32_t*>(address);
	}

	static void IoFence()
	{
		asm volatile("fence iorw, iorw" ::: "memory");
	}

	static uint32_t BusAddress(const void* ptr)
	{
		return reinterpret_cast<uintptr_t>(ptr);
	}

	static void Clean(const void* ptr, size_t bytes)
	{
		const uintptr_t start = reinterpret_cast<uintptr_t>(ptr);
		flush_dcache_range(start, start + bytes);
	}

	static void Invalidate(const void* ptr, size_t bytes)
	{
		const uintptr_t start = reinterpret_cast<uintptr_t>(ptr);
		invalidate_dcache_range(start, start + bytes);
	}

	static bool EnableAudioClock(bool fractional)
	{
		constexpr uintptr_t pll = Ccu + 0x0080;
		constexpr uint32_t enable = 1u << 31;
		constexpr uint32_t ldo = 1u << 30;
		constexpr uint32_t lockEnable = 1u << 29;
		constexpr uint32_t locked = 1u << 28;
		constexpr uint32_t gate = 1u << 27;
		constexpr uint32_t sdm = 1u << 24;
		constexpr uintptr_t pattern0 = Ccu + 0x0180;
		constexpr uint32_t audio441Pattern = 0xc000a234; // F101 SDK PLL_AUDIO1 SSC.
		constexpr uint32_t factorMask = (0xffu << 8) | (7u << 20) | sdm;
		// The DIV5 output has a programmable divider. Use /3 in SSC mode.
		const uint32_t factors = fractional ? ((89u << 8) | (2u << 20) | sdm)
		                                    : ((127u << 8) | (4u << 20));
		const uint32_t current = Reg(pll);

		if ((current & factorMask) != factors ||
		    (fractional && Reg(pattern0) != audio441Pattern) ||
		    (current & (enable | ldo | gate | locked)) != (enable | ldo | gate | locked)) {
			// Avoid retuning a PLL currently feeding the PSRAM or its bus.
			if (((Reg(Ccu + 0x0800) >> 24) & 7u) == 3u ||
			    ((Reg(Ccu + 0x0544) >> 24) & 7u) == 2u)
				return false;

			const uint32_t config =
				(current & ~(enable | locked | lockEnable | gate | factorMask)) |
				factors | ldo;
			Reg(pll) = config & ~sdm;
			if (fractional) {
				Reg(pattern0) = audio441Pattern;
				Reg(pattern0 + 4) = 0;
			}
			IoFence();
			const uint64_t settle = time_us();
			while (time_us() - settle < 20) {}
			Reg(pll) = config | enable | lockEnable;
			const uint64_t start = time_us();
			while (!(Reg(pll) & locked)) {
				if (time_us() - start >= 10000)
					return false;
			}
			Reg(pll) = config | enable | lockEnable | gate;
		}
		return true;
	}

	void ConfigureI2s(const ClockPlan& clock)
	{
		// 3072 / 5 / 25 = 24.576 MHz, or 2167.6032 / 3 / 16 = 45.1584 MHz.
		const uint32_t moduleDivider = clock.fractional ? 16u : 25u;
		Reg(Ccu + 0x0a10) = (1u << 31) | (1u << 24) | (moduleDivider - 1);
		Reg(Ccu + 0x0a20) |= 1u;
		Reg(Ccu + 0x0a20) &= ~(1u << 16);
		Reg(Ccu + 0x0a20) |= 1u << 16;
		IoFence();

		Reg(I2s + Control) = MasterI2s;
		Reg(I2s + IntCtl) = 0;
		Reg(I2s + Format0) = (1u << 19) | (31u << 8) | (7u << 4) | 7u; // Invert LRCK.
		Reg(I2s + Format1) = 0;
		Reg(I2s + ChannelCfg) = (1u << 4) | 1u;
		Reg(I2s + TxSelect) = (1u << 20) | (1u << 16) | 3u;
		Reg(I2s + TxMap) = 0x10;
		Reg(I2s + RxSelect) = (1u << 20) | (1u << 16);
		Reg(I2s + RxMap) = 0x0100; // SDI0, channels 0 and 1.
		Reg(I2s + ClockDiv) = (1u << 8) | (uint32_t(clock.bclk) << 4) | clock.mclk;
		constexpr uint32_t fifo = (0x40u << 12) | (3u << 4) | (1u << 2) | 1u;
		Reg(I2s + FifoCtl) = fifo | (1u << 25) | (1u << 24);
		Reg(I2s + TxCount) = 0;
		Reg(I2s + RxCount) = 0;
		Reg(I2s + IntStatus) = 0x77;

		savedMux_ = Reg(PortE) & PinMuxMask;
		savedDrive_ = Reg(PortE + 0x14) & PinMuxMask;
		savedPull_ = Reg(PortE + 0x24) & PinPullMask;
		Reg(PortE + 0x14) = (Reg(PortE + 0x14) & ~PinMuxMask) | 0x11111u;
		Reg(PortE + 0x24) &= ~PinPullMask;
		Reg(PortE) = (Reg(PortE) & ~PinMuxMask) | 0x55555u;
	}

	Frame* Period(Ring& ring, unsigned slot)
	{
		return ring.samples + slot * stride_ * (CacheLine / sizeof(Frame));
	}

	void ConfigureRing(Ring& ring, bool transmit, unsigned blockBytes)
	{
		constexpr uint32_t psramRequest = 1;
		constexpr uint32_t i2sRequest = 3;
		constexpr uint32_t ioMode = 1u << 8;
		constexpr uint32_t width32 = 2u << 9;
		constexpr uint32_t burst = 1u << 6;
		const uint32_t source = transmit ? psramRequest : (i2sRequest | ioMode);
		const uint32_t dest = transmit ? (i2sRequest | ioMode) : psramRequest;
		const uint32_t config =
			(source | width32 | burst) | ((dest | width32 | burst) << 16);
		const size_t ringBytes = stride_ * numBlocks_ * CacheLine;

		memset(ring.samples, 0, ringBytes);
		Clean(ring.samples, ringBytes);
		if (!transmit)
			Invalidate(ring.samples, ringBytes);

		for (unsigned i = 0; i < numBlocks_; ++i) {
			const uint32_t buffer = BusAddress(Period(ring, i));
			ring.descriptors[i] = {
				config,
				transmit ? buffer : uint32_t(I2s + RxFifo),
				transmit ? uint32_t(I2s + TxFifo) : buffer,
				blockBytes,
				64,
				BusAddress(&ring.descriptors[(i + 1) % numBlocks_]),
			};
		}
		Clean(ring.descriptors, numBlocks_ * sizeof(Descriptor));
		ring.slot = 0;
		ring.offset = 0;
	}

	static void StartChannel(uintptr_t channel, Ring& ring)
	{
		Reg(channel + DmaPause) = 0;
		Reg(channel + DmaMode) = 0;
		Reg(channel + DmaDescriptor) = BusAddress(ring.descriptors);
		Reg(channel + DmaEnable) = 1;
		IoFence();
		// DRQ is still disabled, so no period can finish before the baseline read.
		ring.handled = Reg(channel + DmaPackages);
	}

	static uint32_t Pending(uintptr_t channel, const Ring& ring)
	{
		return Reg(channel + DmaPackages) - ring.handled;
	}

	int Chunk(const Ring& ring, int remaining) const
	{
		const int available = blockFrames_ - ring.offset;
		return remaining < available ? remaining : available;
	}

	void Advance(Ring& ring, int frames)
	{
		ring.offset += frames;
		if (ring.offset == blockFrames_) {
			ring.offset = 0;
			ring.slot = (ring.slot + 1) % numBlocks_;
			++ring.handled;
		}
	}

	static int32_t Encode(float value)
	{
		if (value != value)
			return 0;
		if (value >= 1.0f)
			return INT32_MAX;
		if (value <= -1.0f)
			return INT32_MIN;
		return static_cast<int32_t>(value * 2147483648.0f);
	}

	static float Decode(int32_t value)
	{
		return static_cast<float>(value) * (1.0f / 2147483648.0f);
	}

	void KeepNewestPeriod(uintptr_t channel, Ring& ring)
	{
		const uint32_t pending = Pending(channel, ring);
		if (pending < numBlocks_)
			return;

		// A full lap means the oldest slot is already active or overwritten.
		// Leave the latest completed slot available and keep the DMA running.
		const uint32_t skip = pending - 1;
		ring.handled += skip;
		ring.slot = (ring.slot + skip % numBlocks_) % numBlocks_;
		ring.offset = 0;
	}

	void RecoverXrun()
	{
		const uint64_t now = time_us();
		if (!reportedXrun_ || now - lastXrunReport_ >= 1000000) {
			printf("WaveOut: xrun (TX pending=%u, RX pending=%u, suppressed=%u), continuing\n",
			       Pending(TxDma, tx_), Pending(RxDma, rx_), suppressedXruns_);
			lastXrunReport_ = time_us();
			reportedXrun_ = true;
			suppressedXruns_ = 0;
		} else {
			++suppressedXruns_;
		}

		// Read fresh counters after the UART write, which can span a DMA period.
		KeepNewestPeriod(TxDma, tx_);
		KeepNewestPeriod(RxDma, rx_);
	}

	void Fail(const char* reason)
	{
		const uint32_t tx = Pending(TxDma, tx_);
		const uint32_t rx = Pending(RxDma, rx_);
		const uint32_t txSamples = Reg(I2s + TxCount);
		const uint32_t rxSamples = Reg(I2s + RxCount);
		const uint32_t status = Reg(I2s + IntStatus);
		Close();
		printf("WaveOut: %s (DMA periods TX=%u RX=%u, I2S words TX=%u RX=%u, status=0x%x)\n",
		       reason, tx, rx, txSamples, rxSamples, status);
	}

	inline static WaveOut* owner_ = nullptr;
	Ring tx_;
	Ring rx_;
	bool open_ = false;
	bool reportedXrun_ = false;
	unsigned sampleRate_ = 0;
	unsigned suppressedXruns_ = 0;
	uint64_t lastXrunReport_ = 0;
	int blockFrames_ = 0;
	unsigned numBlocks_ = 0;
	unsigned stride_ = 0;
	uint32_t savedMux_ = 0;
	uint32_t savedDrive_ = 0;
	uint32_t savedPull_ = 0;
};
