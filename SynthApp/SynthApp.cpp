#include "SynthApp.h"

#include <float.h>
#include <stdint.h>
#include <stdio.h>
#if __STDC_HOSTED__
#include <time.h>
#else
// Declared by SyterKit arch/riscv/include/timer.h.
extern "C" uint64_t time_us(void);
#endif

#include "NLModeling.h"
#include "NDspTheTubeParamsModeling.h"

namespace {

	constexpr int kMaxBlock = 1024;
	constexpr int kWarmupSamples = 4096;
	constexpr int kMeasuredSamples = 32768;
	constexpr int kBlockSizes[] = { 64, 256, 1024 };
	constexpr int kMaxBlocks = kMeasuredSamples / kBlockSizes[0];
	static_assert(NLModeling3Fast::NumParams == NDspTheTubeParamsModeling::NumParams,
		"Parameter table and model disagree");

	alignas(16) float input[kMaxBlock];
	alignas(16) float output[kMaxBlock];
	uint64_t blockTimes[kMaxBlocks];

	using Timestamp = uint64_t;
#if __STDC_HOSTED__
	constexpr const char* kUnit = "ns";
#else
	constexpr const char* kUnit = "us";
#endif

	bool readTime(Timestamp& value)
	{
#if __STDC_HOSTED__
		timespec now;
		if (clock_gettime(CLOCK_MONOTONIC, &now) != 0)
			return false;
		value = static_cast<uint64_t>(now.tv_sec) * 1000000000ULL + now.tv_nsec;
#else
		value = time_us();
#endif
		return true;
	}

	void fillInput(int firstSample, int length, uint32_t& rng)
	{
		for (int i = 0; i < length; ++i) {
			rng ^= rng << 13;
			rng ^= rng >> 17;
			rng ^= rng << 5;

			// An exactly reproducible triangle wave with low-level noise.
			const int phase = (firstSample + i) & 127;
			const int triangle = (phase < 64 ? phase : 128 - phase) - 32;
			const int noise = static_cast<int>(rng >> 24) - 128;
			input[i] = triangle * (1.0f / 64.0f) + noise * (1.0f / 4096.0f);
		}
	}

	void sortTimes(int count)
	{
		for (int i = 1; i < count; ++i) {
			const uint64_t value = blockTimes[i];
			int j = i;
			while (j > 0 && blockTimes[j - 1] > value) {
				blockTimes[j] = blockTimes[j - 1];
				--j;
			}
			blockTimes[j] = value;
		}
	}

#if !__STDC_HOSTED__
	// SyterKit's formatter supports integer conversions only.
	void print_decimal(const char* label, double value)
	{
		constexpr uint64_t scale = 1000000;
		if (!(value > -1.0e12 && value < 1.0e12)) {
			printf("%s0x%016llx", label,
				__builtin_bit_cast(unsigned long long, value));
			return;
		}

		const bool negative = value < 0.0;
		const auto scaled = static_cast<unsigned long long>(
			(negative ? -value : value) * scale + 0.5);
		printf("%s%s%llu.%06llu", label, negative ? "-" : "",
			scaled / scale, scaled % scale);
	}
#endif

	float params[NLModeling3Fast::NumParams];
	NLModeling3Fast::NLModelParams modelParams;
	NLModeling3Fast::NLModelProcess model;
	bool runCase(int blockSize, float drive, float tune)
	{
		NDspTheTubeParamsModeling::UpdateParams(params, drive, tune);
		model.Init();
		modelParams.VecToParams(params);

		uint32_t rng = 0x12345678u;
		for (int offset = 0; offset < kWarmupSamples; offset += blockSize) {
			fillInput(offset, blockSize, rng);
			model.ProcessBlock(modelParams, input, output, blockSize);
		}

		uint64_t total = 0;
		double sum = 0.0;
		double sumSquares = 0.0;
		double checksum = 0.0;
		const int count = kMeasuredSamples / blockSize;

		for (int block = 0; block < count; ++block) {
			const int offset = block * blockSize;
			fillInput(kWarmupSamples + offset, blockSize, rng);

			Timestamp start;
			Timestamp end;
			if (!readTime(start))
				return false;
			model.ProcessBlock(modelParams, input, output, blockSize);
			if (!readTime(end))
				return false;

			const Timestamp elapsed = end - start;
			blockTimes[block] = elapsed;
			total += elapsed;

			for (int i = 0; i < blockSize; ++i) {
				const double sample = output[i];
				if (!(sample >= -FLT_MAX && sample <= FLT_MAX)) {
					printf("Non-finite output: block_size=%d sample=%d\n", blockSize, offset + i);
					return false;
				}
				sum += sample;
				sumSquares += sample * sample;
				checksum += sample * (1 + (offset + i) % 251);
			}
		}

		sortTimes(count);
		const int p95 = (95 * count + 99) / 100 - 1;
		const double median = (static_cast<double>(blockTimes[(count - 1) / 2]) +
			static_cast<double>(blockTimes[count / 2])) * 0.5;
		const double perSample = static_cast<double>(total) / kMeasuredSamples;
#if __STDC_HOSTED__
		printf("drive=%.2f tune=%.2f block=%d samples=%d unit=%s\n",
			static_cast<double>(drive), static_cast<double>(tune),
			blockSize, kMeasuredSamples, kUnit);
		printf("  total=%llu per_sample=%.3f block_min=%llu median=%.1f p95=%llu max=%llu\n",
			static_cast<unsigned long long>(total), perSample,
			static_cast<unsigned long long>(blockTimes[0]), median,
			static_cast<unsigned long long>(blockTimes[p95]),
			static_cast<unsigned long long>(blockTimes[count - 1]));
		printf("  mean=%.9g mean_square=%.9g weighted_checksum=%.12g\n",
			sum / kMeasuredSamples, sumSquares / kMeasuredSamples, checksum);
#else
		print_decimal("drive=", drive);
		print_decimal(" tune=", tune);
		printf(" block=%d samples=%d unit=%s\n", blockSize, kMeasuredSamples, kUnit);
		printf("  total=%llu", static_cast<unsigned long long>(total));
		print_decimal(" per_sample=", perSample);
		printf(" block_min=%llu", static_cast<unsigned long long>(blockTimes[0]));
		print_decimal(" median=", median);
		printf(" p95=%llu max=%llu\n",
			static_cast<unsigned long long>(blockTimes[p95]),
			static_cast<unsigned long long>(blockTimes[count - 1]));
		print_decimal("  mean=", sum / kMeasuredSamples);
		print_decimal(" mean_square=", sumSquares / kMeasuredSamples);
		print_decimal(" weighted_checksum=", checksum);
		printf("\n");
#endif
		return true;
	}

} // namespace

int SynthApp(void)
{
	printf("NLModeling benchmark: warmup=%d measured=%d samples per case\n",
		kWarmupSamples, kMeasuredSamples);
	for (int blockSize : kBlockSizes) {
		if (!runCase(blockSize, 0.25f, 0.33f) ||
			!runCase(blockSize, 0.80f, 0.67f)) {
			printf("NLModeling benchmark failed\n");
			return 1;
		}
	}
	return 0;
}
