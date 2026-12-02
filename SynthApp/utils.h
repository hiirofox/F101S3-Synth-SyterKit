#pragma once

#include <stdint.h>
#include <stdarg.h>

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

extern "C" int tstc(void);
extern "C" int uart_getchar(void);
extern "C" char get_uart_input(void);
inline int MyGets(char* str, int len)
{
	if (!str || len <= 0)
		return -1;

	static bool skipLf = false;
	int used = 0;
	bool overflow = false;
	for (;;) {
		const unsigned char c = static_cast<unsigned char>(get_uart_input());
		if (c == 0)continue; // The UART read timed out; keep waiting for this line.
		if (skipLf) {
			skipLf = false;
			if (c == '\n')continue;
		}
		if (c == '\r' || c == '\n') {
			skipLf = c == '\r';
			str[overflow ? 0 : used] = '\0';
			uart_putchar('\n');
			return overflow ? -1 : used;
		}
		if (overflow)continue;
		if (c == '\b' || c == 0x7f) {
			if (used > 0) {
				--used;
				uart_putchar('\b');
				uart_putchar(' ');
				uart_putchar('\b');
			}
		}
		else if (c >= ' ' && c <= '~') {
			if (used == len - 1) {
				overflow = true;
				uart_putchar('\a');
			}
			else {
				str[used++] = static_cast<char>(c);
				uart_putchar(c);
			}
		}
	}
}
inline bool IsTtyCancel()
{
	return tstc() && uart_getchar() == 0x03; // Ctrl+C
}

extern "C" void udelay(uint32_t us);
extern "C" void flush_dcache_all(void);
[[noreturn]] void RebootToFel()
{
	/* The mmap test can leave MPRV set. ROM needs physical data accesses. */
	asm volatile("csrc mstatus, %0\n\t"
		"csrw mie, zero"
		:: "r"((1u << 17) | 8u) : "memory");
	auto useOscillator = [](uintptr_t address, uint32_t muxMask,
		uint32_t dividerBits) {
			auto* reg = reinterpret_cast<volatile uint32_t*>(address);
			*reg = *reg & ~muxMask;
			asm volatile("fence iorw, iorw" ::: "memory");
			udelay(10);
			*reg = (*reg & ~0x31fu) | dividerBits;
			asm volatile("fence iorw, iorw" ::: "memory");
		};
	useOscillator(0x02001510u, 0x03000000u, 0);      // PSI/AHB
	useOscillator(0x02001520u, 0x03000000u, 0);      // APB0
	useOscillator(0x02001d00u, 0x07000000u, 0x100u); // C907/AXI
	flush_dcache_all();
	udelay(10000);
	asm volatile(
		"csrci 0x7c1, 3\n\t" // MHCR.IE/DE: disable I-cache and D-cache.
		"fence iorw, iorw\n\t"
		"fence.i\n\t"
		"li a0, 0x20\n\t"
		"jr a0"
		::: "a0", "memory");
	__builtin_unreachable();
}
