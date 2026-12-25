/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* TI LP8556 12-bit LED backlight register definitions and pure helpers for NT01.
 * Measured on live NT01 I2C3 (0x009a0000): ti,lp8556 @ 0x2c, bl-max-level = 0xfff (4095).
 */
#ifndef NT01_LP8556_H
#define NT01_LP8556_H

#include <stdint.h>
#include "Nt01Hardware.h"

#define NT01_LP8556_REG_BRT_LOW      0x00u  /* bits 7:0 of 12-bit brightness */
#define NT01_LP8556_REG_BRT_HIGH     0x01u  /* bits 3:0 hold brightness bits 11:8 */
#define NT01_LP8556_REG_DEV_CTRL     0x01u  /* LP8556 alternate ctrl register on some revisions */
#define NT01_LP8556_REG_BRIGHTNESS   0x00u  /* 8-bit compatibility register */
#define NT01_LP8556_REG_CFG          0x10u  /* 12-bit mode: LP8556 BRT_LOW=0x10/0x11 on rev B */
#define NT01_LP8556_REG_EPROM_CFG0   0xa0u
#define NT01_LP8556_MAX_12BIT        NT01_BACKLIGHT_MAX_LEVEL
#define NT01_LP8556_HIGH_MASK        0x0fu

static inline uint16_t nt01_lp8556_clamp(uint32_t level) {
    return level > NT01_LP8556_MAX_12BIT ? (uint16_t)NT01_LP8556_MAX_12BIT : (uint16_t)level;
}

static inline void nt01_lp8556_encode(uint32_t level, uint8_t *lsb, uint8_t *msb) {
    const uint16_t clamped = nt01_lp8556_clamp(level);
    if (lsb) *lsb = (uint8_t)(clamped & 0xffu);
    if (msb) *msb = (uint8_t)((clamped >> 8u) & NT01_LP8556_HIGH_MASK);
}

static inline uint16_t nt01_lp8556_decode(uint8_t lsb, uint8_t msb) {
    return (uint16_t)(((uint16_t)(msb & NT01_LP8556_HIGH_MASK) << 8u) | lsb);
}

/* Convert signed 16.16 nits (0..500 nits) to 12-bit LP8556 code (0..4095). */
static inline uint16_t nt01_lp8556_from_nits(int32_t fixed_nits, uint32_t max_nits) {
    if (fixed_nits <= 0 || max_nits == 0u) return 0u;
    const uint64_t scale = (uint64_t)max_nits << 16u;
    if ((uint64_t)(uint32_t)fixed_nits >= scale) return (uint16_t)NT01_LP8556_MAX_12BIT;
    const uint64_t code = ((uint64_t)(uint32_t)fixed_nits * NT01_LP8556_MAX_12BIT + scale / 2u) / scale;
    return code == 0u ? 1u : nt01_lp8556_clamp((uint32_t)code);
}

#endif  /* NT01_LP8556_H */
