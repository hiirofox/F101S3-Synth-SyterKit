#pragma once

#include <array>
#if __STDC_HOSTED__
#include <cmath>
#endif
#include <cstddef>
#include <type_traits>

#define SimdInsteadUnroll 0

namespace SimdHelper
{
	template <typename Sample, std::size_t Size>
	struct simd_t
	{
	private:
		static Sample Lane(const simd_t& value, std::size_t i)
		{
		    return value.dat[i];
		}

		template <typename T>
		static const T& Lane(const T& value, std::size_t)
		{
		    return value;
		}

		template <typename RhsType, typename OP>
		static simd_t BinaryOP(const simd_t& a, const RhsType& b, OP op)
		{
			simd_t res;
#if SimdInsteadUnroll
#pragma omp simd
#else 
#pragma unroll
#endif
			for (std::size_t i = 0; i < Size; ++i)
			{
				res.dat[i] = op(a.dat[i], Lane(b, i));
			}
			return res;
		}
		template <typename RhsType, typename OP>
		simd_t& BinaryOP_Assign(const RhsType& b, OP op)
		{
#if SimdInsteadUnroll
#pragma omp simd
#else 
#pragma unroll
#endif
			for (std::size_t i = 0; i < Size; ++i)
			{
				dat[i] = op(dat[i], Lane(b, i));
			}
			return *this;
		}
	public:
		std::array<Sample, Size> dat;
		simd_t() = default;
		constexpr simd_t(const std::array<Sample, Size>& init_data) : dat(init_data) {}
		template <typename... Ts, typename std::enable_if<sizeof...(Ts) == Size, int>::type = 0>
			constexpr simd_t(Ts... xs) : dat{{ static_cast<Sample>(xs)... }} {}
		explicit simd_t(Sample x) { dat.fill(x); }

		void fill(Sample x)
		{
			dat.fill(x);
		}

		Sample Sum() const
		{
			Sample y = 0;
#if SimdInsteadUnroll
#pragma omp simd
#else 
#pragma unroll
#endif
			for (std::size_t i = 0; i < Size; ++i) y += dat[i];
			return y;
		}

		template <typename OP>
		simd_t BatchFunc(OP op)
		{
			simd_t res;
#if SimdInsteadUnroll
#pragma omp simd
#else 
#pragma unroll
#endif
			for (std::size_t i = 0; i < Size; ++i) res.dat[i] = op(dat[i]);
			return res;
		}

		template <typename RhsType>
		simd_t operator+(const RhsType& rhs) const
		{
			return BinaryOP(*this, rhs, [](Sample a, const decltype(Lane(rhs, 0))& b) {return a + b; });
		}
		template <typename RhsType>
		simd_t& operator+=(const RhsType& rhs)
		{
			return BinaryOP_Assign(rhs, [](Sample a, const decltype(Lane(rhs, 0))& b) {return a + b; });
		}

		template <typename RhsType>
		simd_t operator-(const RhsType& rhs) const
		{
			return BinaryOP(*this, rhs, [](Sample a, const decltype(Lane(rhs, 0))& b) {return a - b; });
		}
		template <typename RhsType>
		simd_t& operator-=(const RhsType& rhs)
		{
			return BinaryOP_Assign(rhs, [](Sample a, const decltype(Lane(rhs, 0))& b) {return a - b; });
		}

		template <typename RhsType>
		simd_t operator*(const RhsType& rhs) const
		{
			return BinaryOP(*this, rhs, [](Sample a, const decltype(Lane(rhs, 0))& b) {return a * b; });
		}
		template <typename RhsType>
		simd_t& operator*=(const RhsType& rhs)
		{
			return BinaryOP_Assign(rhs, [](Sample a, const decltype(Lane(rhs, 0))& b) {return a * b; });
		}

		template <typename RhsType>
		simd_t operator/(const RhsType& rhs) const
		{
			return BinaryOP(*this, rhs, [](Sample a, const decltype(Lane(rhs, 0))& b) {return a / b; });
		}
		template <typename RhsType>
		simd_t& operator/=(const RhsType& rhs)
		{
			return BinaryOP_Assign(rhs, [](Sample a, const decltype(Lane(rhs, 0))& b) {return a / b; });
		}

		simd_t operator+() const
		{
			return *this;
		}
		simd_t operator-() const
		{
			simd_t res;
#if SimdInsteadUnroll
#pragma omp simd
#else 
#pragma unroll
#endif
			for (std::size_t i = 0; i < Size; ++i) res.dat[i] = -dat[i];
			return res;
		}

		simd_t& ShiftLeft()
		{
			for (std::size_t i = 0; i + 1 < Size; ++i) dat[i] = dat[i + 1];
			return *this;
		}
		simd_t& ShiftRight()
		{
			for (std::size_t i = Size - 1; i > 0; --i) dat[i] = dat[i - 1];
			return *this;
		}
		simd_t& RotateLeft()
		{
			auto t = dat[0];
			ShiftLeft();
			dat[Size - 1] = t;
			return *this;
		}
		simd_t& RotateRight()
		{
			auto t = dat[Size - 1];
			ShiftRight();
			dat[0] = t;
			return *this;
		}

	};
#if __STDC_HOSTED__
	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  sin(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::sin(x); }); }
	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  cos(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::cos(x); }); }
	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  tan(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::tan(x); }); }

	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  asin(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::asin(x); }); }
	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  acos(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::acos(x); }); }
	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  atan(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::atan(x); }); }

	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  sinh(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::sinh(x); }); }
	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  cosh(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::cosh(x); }); }
	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  tanh(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::tanh(x); }); }

	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  sqrt(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::sqrt(x); }); }

	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  ceil(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::ceil(x); }); }
	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size>  floor(simd_t<Sample, Size>  x) { return x.BatchFunc([](Sample x) {return std::floor(x); }); }
#endif

	template <typename Sample, std::size_t Size>
	simd_t<Sample, Size> abs(simd_t<Sample, Size> x)
	{
#if __STDC_HOSTED__
		return x.BatchFunc([](Sample lane) { return std::abs(lane); });
#else
		return x.BatchFunc([](Sample lane) { return __builtin_elementwise_abs(lane); });
#endif
	}
}
