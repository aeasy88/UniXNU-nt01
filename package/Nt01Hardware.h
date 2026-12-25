// SPDX-License-Identifier: BSD-2-Clause-Patent
// Single source of truth for measured nubia Pad Pro (NT01 / PQ83P02 / qvanise,
// Qualcomm SM8650-AB "pineapplep", soc_id=577, revision=2.0) hardware facts.
// Every constant below was read directly (read-only) from live NT01 hardware
// (live NT01 unit) after penetrating PA2573 model spoofing.
#ifndef NT01_HARDWARE_H
#define NT01_HARDWARE_H

#include <stdint.h>

// SoC identity
#define NT01_SOC_ID                  577u
#define NT01_SOC_TYPE_AB             2u
#define NT01_TIMEBASE_HZ             24000000u

// Core MMIO bases (SM8650 pineapplep deltas vs SM8550 explicitly marked)
#define NT01_GCC_BASE                0x00100000ULL
#define NT01_GCC_SIZE                0x00080000ULL
#define NT01_TLMM_BASE               0x0f000000ULL  // SM8650 delta (SM8550 is 0x0f100000)
#define NT01_TLMM_SIZE               0x00400000ULL
#define NT01_APPS_SMMU_BASE          0x15000000ULL
#define NT01_APPS_SMMU_SIZE          0x00100000ULL
#define NT01_GICD_BASE               0x17100000ULL
#define NT01_GICR_BASE               0x17180000ULL
#define NT01_PDC_BASE                0x0b220000ULL
#define NT01_PDC_SIZE                0x00002000ULL

// DRAM & reservations (8 GiB SKU; verified against vendor_boot_a.img tree [4])
#define NT01_DRAM_LOW_BASE           0x80000000ULL
#define NT01_DRAM_LOW_SIZE           0x80000000ULL
#define NT01_SPLASH_BASE             0xe3940000ULL
#define NT01_SPLASH_SIZE             0x02b00000ULL
#define NT01_CMD_DB_BASE             0x81c60000ULL
#define NT01_CMD_DB_SIZE             0x00020000ULL

// CPU EPSS 4-domain topology (2+3+2+1 cores)
#define NT01_EPSS_DOMAIN_COUNT       4u
#define NT01_EPSS_L3_BASE            0x17d90000ULL
#define NT01_EPSS_DOMAIN0_BASE       0x17d91000ULL  // cpu0-1: Cortex-A520 (0xd80), max 2265600 kHz
#define NT01_EPSS_DOMAIN1_BASE       0x17d92000ULL  // cpu2-4: Cortex-A720 (0xd81), max 3148800 kHz
#define NT01_EPSS_DOMAIN2_BASE       0x17d93000ULL  // cpu5-6: Cortex-A720 (0xd81), max 2956800 kHz
#define NT01_EPSS_DOMAIN3_BASE       0x17d94000ULL  // cpu7:   Cortex-X4   (0xd82), max 3302400 kHz
#define NT01_EPSS_WINDOW_SIZE        0x00001000ULL
#define NT01_CPU0_MAX_KHZ            2265600u
#define NT01_CPU2_MAX_KHZ            3148800u
#define NT01_CPU5_MAX_KHZ            2956800u
#define NT01_CPU7_MAX_KHZ            3302400u

// Display (native portrait 1800x2880, 10.9-inch ~312 DPI, HX8394D 144Hz video mode)
#define NT01_PANEL_WIDTH             1800u
#define NT01_PANEL_HEIGHT            2880u
#define NT01_PANEL_DPI               312u
#define NT01_PANEL_REFRESH_HZ        144u
#define NT01_MDSS_MDP_BASE           0x0ae00000ULL
#define NT01_MDSS_MDP_SPI            83u            // 0x53
#define NT01_DSI0_BASE               0x0ae94000ULL
#define NT01_DSI0_PHY_BASE           0x0ae36000ULL

// Backlight & LCD bias on QUPv3 I2C3 (wrapper 0x009c0000)
#define NT01_QUP_I2C_WRAP_BASE       0x009c0000ULL
#define NT01_I2C3_BASE               0x009a0000ULL
#define NT01_I2C3_SPI                472u           // 0x1d8
#define NT01_LP8556_ADDR             0x2cu
#define NT01_AW37504_ADDR            0x3eu
#define NT01_BACKLIGHT_MAX_LEVEL     4095u          // 12-bit LP8556 (DT bl-max-level = 0xfff)
#define NT01_BACKLIGHT_SYSFS_MAX     2047u

// Touch & Pen (Novatek SPI0 under QUPv3_1 wrapper 0x00ac0000)
#define NT01_QUP1_WRAP_BASE          0x00ac0000ULL
#define NT01_TOUCH_SPI_BASE          0x00a90000ULL
#define NT01_TOUCH_SPI_SIZE          0x00004000ULL
#define NT01_TOUCH_SPI_NUM           357u           // 0x165
#define NT01_TOUCH_SMMU_SID          0xa3u
#define NT01_TOUCH_IRQ_GPIO          162u           // 0xa2 on TLMM 0x0f000000
#define NT01_TOUCH_SPI_MAX_HZ        9600000u       // 0x00927c00
#define NT01_TOUCH_X_NUM             38u
#define NT01_TOUCH_Y_NUM             60u

// SPMI PMIC Arbiter v7 & physical buttons
#define NT01_SPMI_CORE_BASE          0x0c400000ULL
#define NT01_SPMI_CNFG_BASE          0x0c42d000ULL
#define NT01_SPMI_OBSRVR_BASE        0x0c440000ULL
#define NT01_SPMI_INTR_BASE          0x0c4c0000ULL
#define NT01_SPMI_CHNLS_BASE         0x0c500000ULL
#define NT01_SPMI_PDC_PIN            1u
#define NT01_SPMI_PDC_SPI            481u
#define NT01_PMIC_PON_PPID           0x013u         // PMK8550 PON: bit 7 pwrkey, bit 6 resin
#define NT01_PMIC_VOLUP_PPID         0x18du         // PM8550 GPIO6, active low
#define NT01_GPIO_SLIDE              182u           // 0xb6, code 0x0f
#define NT01_GPIO_DOCK               0u             // code 0x05

// Audio: 4x AW882xx SmartPA on I2C0 (0x0098c000) + WCD939x on I2C5 (0x00a8c000)
#define NT01_I2C0_BASE               0x0098c000ULL
#define NT01_I2C0_SPI                467u           // 0x1d3
#define NT01_AW882XX_COUNT           4u
#define NT01_AW882XX_ADDR0           0x34u
#define NT01_AW882XX_ADDR1           0x35u
#define NT01_AW882XX_ADDR2           0x36u
#define NT01_AW882XX_ADDR3           0x37u
#define NT01_AW_RX_PORT_ID           0x1006u
#define NT01_AW_RX_TOPO_ID           0x1000ff01u
#define NT01_AW_TX_PORT_ID           0x1007u
#define NT01_AW_TX_TOPO_ID           0x1000ff00u
#define NT01_AW_RE_MIN               0x0fa0u
#define NT01_AW_RE_MAX               0x7530u
#define NT01_I2C5_BASE               0x00a8c000ULL
#define NT01_WCD939X_ADDR            0x0eu

// Wi-Fi 7 & Bluetooth (WCN7850 kiwi_v2, PCIe 17cb:1107)
#define NT01_PCIE0_PARF_BASE         0x01c00000ULL
#define NT01_PCIE0_SIZE              0x00004000ULL
#define NT01_WLAN_VENDOR_ID          0x17cbu
#define NT01_WLAN_DEVICE_ID          0x1107u
#define NT01_WLAN_RESET_GPIO         16u            // 0x10
#define NT01_BT_RESET_GPIO           17u            // 0x11
#define NT01_BT_SW_CTRL_GPIO         18u            // 0x12
#define NT01_BT_UART_BASE            0x00898000ULL
#define NT01_BT_QUP2_WRAP_BASE       0x008c0000ULL
#define NT01_BT_UART_SPI             461u           // 0x1cd
#define NT01_BT_WAKE_GPIO            27u            // 0x1b
#define NT01_BT_UART_BAUD            3200000u

// USB DWC3
#define NT01_DWC3_BASE               0x0a600000ULL
#define NT01_DWC3_SIZE               0x00010000ULL

// GPU (Adreno 750v2 / gen7-9-1; GMU base delta vs SM8550)
#define NT01_GPU_BASE                0x03d00000ULL
#define NT01_GPU_SIZE                0x00040000ULL
#define NT01_GMU_BASE                0x03d69000ULL  // SM8650 delta (SM8550 is 0x03d6a000)
#define NT01_GMU_SIZE                0x00035000ULL
#define NT01_GPU_SMMU_BASE           0x03da0000ULL
#define NT01_GPU_SMMU_SIZE           0x00040000ULL

// Battery
#define NT01_BATTERY_CAPACITY_MAH    10100u

#endif  // NT01_HARDWARE_H
