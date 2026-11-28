/* SPDX-License-Identifier: GPL-2.0+ */

#include <drivers/serial/serial.h>
#include <log.h>

#include "SynthApp.h"

int main(void)
{
	if (sunxi_serial_init_stdout() != 0)
		return -1;

	pr_info("SynthApp: running from PSRAM\n");
	return SynthApp();
}
