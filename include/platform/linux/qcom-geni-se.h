/* SPDX-License-Identifier: GPL-2.0 */
#ifndef _PLATFORM_QCOM_GENI_SE_H
#define _PLATFORM_QCOM_GENI_SE_H
#include <linux/qcom-geni-se.h>
#define GENI_SE_SPI_SLAVE (GENI_SE_I3C + 1)
#define GENI_OUTPUT_CTRL 0x24
#define START_TRIGGER BIT(0)
#undef RX_GENI_GP_IRQ
#undef RX_GENI_CANCEL_IRQ
#endif
