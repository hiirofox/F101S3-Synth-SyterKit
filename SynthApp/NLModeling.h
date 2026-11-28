#pragma once

#include "SimdType.h"
#include <tuple>

namespace NLModeling3Fast
{
	constexpr static int NumLayers = 8;
	constexpr static int FiltOrder = 8;
	constexpr static int ParamsPerLayer = FiltOrder * 2 + 1 + 5 + 3;
	constexpr static int NumParams = NumLayers * ParamsPerLayer;
	constexpr static float kScale = 0.9995;

	struct NLModelParams
	{
		float k[NumLayers][FiltOrder];
		float gf[NumLayers][FiltOrder];
		float gfx[NumLayers];

		float a1[NumLayers];
		float a2[NumLayers];
		float a3[NumLayers];
		float b1[NumLayers];
		float b2[NumLayers];

		float gdry[NumLayers];
		float gnlin[NumLayers];
		float gnlout[NumLayers];

		template<typename Sample>
		static inline Sample Clip(Sample x, Sample lo, Sample hi)
		{
			return x < lo ? lo : (x > hi ? hi : x);
		}
		static void InitVecDirect(float* out)
		{
			int p = 0;
			for (int layer = 0; layer < NumLayers; ++layer)
			{
				for (int i = 0; i < FiltOrder; ++i)
					out[p++] = 0.0f;

				for (int i = 0; i < FiltOrder; ++i)
					out[p++] = 0.0f;

				out[p++] = 1.0f;
				out[p++] = 0.0f;
				out[p++] = 1.0f;
				out[p++] = 0.0f;
				out[p++] = 1.0f;
				out[p++] = 0.0f;
				out[p++] = 0.0f;
				out[p++] = 1.0f;
				out[p++] = 1.0f;
			}
		}

		void ParamsToVec(float* out) const
		{
			int p = 0;
			for (int layer = 0; layer < NumLayers; ++layer)
			{
				for (int i = 0; i < FiltOrder; ++i)
					out[p++] = k[layer][i];

				for (int i = 0; i < FiltOrder; ++i)
					out[p++] = gf[layer][i];

				out[p++] = gfx[layer];
				out[p++] = a1[layer];
				out[p++] = a2[layer];
				out[p++] = a3[layer];
				out[p++] = b1[layer];
				out[p++] = b2[layer];
				out[p++] = gdry[layer];
				out[p++] = gnlin[layer];
				out[p++] = gnlout[layer];
			}
		}

		void VecToParams(const float* in)
		{
			int p = 0;
			for (int layer = 0; layer < NumLayers; ++layer)
			{
				for (int i = 0; i < FiltOrder; ++i)
					k[layer][i] = Clip(in[p++], -kScale, kScale);

				for (int i = 0; i < FiltOrder; ++i)
					gf[layer][i] = in[p++];

				gfx[layer] = in[p++];
				a1[layer] = in[p++];
				a2[layer] = in[p++];
				a3[layer] = in[p++];
				b1[layer] = in[p++];
				b2[layer] = in[p++];
				gdry[layer] = in[p++];
				gnlin[layer] = in[p++];
				gnlout[layer] = in[p++];
			}
		}
	};


	class NLModelProcess
	{
	private:
		using Sample = SimdHelper::simd_t<float, NumLayers>;
		Sample a1, a2, a3, b1, b2;
		Sample k[FiltOrder], gf[FiltOrder], gfx, gdry, gnlin, gnlout;
		Sample z[FiltOrder];
		Sample x;
	public:
		NLModelProcess()
		{
			Init();
		}

		void Init()
		{
			for (auto& v : z)v.fill(0.0f);
			x.fill(0.0f);
		}
		template<int layer>
		inline std::tuple<Sample, Sample> ProcessLattice(
			Sample x, Sample* z, const Sample* k,
			const Sample* gf, Sample gfx)
		{
			if constexpr (layer >= FiltOrder)
				return std::tuple<Sample, Sample>(x, x * gfx);
			else
			{
				auto z0 = z[layer];
				auto a = z0 * k[layer] + x;
				auto [nextz, out] = ProcessLattice<layer + 1>(a, z, k, gf, gfx);
				z[layer] = nextz;
				auto y = a * -k[layer] + z0;
				return std::tuple<Sample, Sample>(y, out + y * gf[layer]);
			}
		}
		inline Sample Nonlinear(Sample x)
		{
			Sample x2 = x * x;
			Sample absx = abs(x);
			Sample num = x * (x * (x + a1) + a2 + a3 * absx);
			Sample den = b1 * x2 + b2 * x2 * absx + 1.0f;
			return num / den;
		}
		inline Sample ProcessCell(Sample x)
		{
			auto [nextz, latticeOut] = ProcessLattice<0>(x, z, k, gf, gfx);
			auto nlo = Nonlinear(latticeOut * gnlin);
			return x * gdry + nlo * gnlout;
		}
		void UpdateParams(NLModelParams& p)
		{
			for (int i = 0; i < NumLayers; ++i)
			{
				a1.dat[i] = p.a1[i];
				a2.dat[i] = p.a2[i];
				a3.dat[i] = p.a3[i];
				b1.dat[i] = p.b1[i];
				b2.dat[i] = p.b2[i];
				gfx.dat[i] = p.gfx[i];
				gdry.dat[i] = p.gdry[i];
				gnlin.dat[i] = p.gnlin[i];
				gnlout.dat[i] = p.gnlout[i];
			}
			for (int i = 0; i < NumLayers; ++i)
			{
				for (int j = 0; j < FiltOrder; ++j)
				{
					k[j].dat[i] = p.k[i][j];
					gf[j].dat[i] = p.gf[i][j];
				}
			}
		}
		void ProcessBlock(NLModelParams& p, const float* in, float* out, int NumSamples)
		{
			UpdateParams(p);
			for (int i = 0; i < NumSamples; ++i)
			{
				x.dat[0] = in[i];
				x = ProcessCell(x);
				out[i] = x.dat[NumLayers - 1];
				x.ShiftRight();
			}
		}

		constexpr static int GetTargetDelaySample()//ÑµÁ·×î¼Ñ¶ÔÆë
		{
			return 1 + NumLayers;
		}
	};
}

