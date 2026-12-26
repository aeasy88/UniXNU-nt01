/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* macOS 27.3 native HID descriptors and report packers for NT01 (1800x2880). */
#include "Nt01Hid.h"

#include <string.h>

/* 10-finger Touch Screen (0x0D/0x04), Report ID 3, 62 bytes:
 * Touch Valid (0x47) MUST be 1 on both active (0x03) and tip-up (0x02) reports,
 * otherwise WindowServer / IOHIDEventDriver classifies the finger as palm. */
#define NT01_FINGER_DESC                                                        \
    0x09u, 0x22u, 0xA1u, 0x02u,                                                 \
      0x09u, 0x42u, 0x15u, 0x00u, 0x25u, 0x01u, 0x75u, 0x01u, 0x95u, 0x01u, 0x81u, 0x02u, \
      0x09u, 0x47u, 0x81u, 0x02u,                                               \
      0x75u, 0x06u, 0x95u, 0x01u, 0x81u, 0x03u,                                 \
      0x09u, 0x51u, 0x75u, 0x08u, 0x95u, 0x01u, 0x15u, 0x00u, 0x26u, 0xFFu, 0x00u, 0x81u, 0x02u, \
      0x05u, 0x01u, 0x09u, 0x30u, 0x15u, 0x00u, 0x26u, 0xFFu, 0x7Fu, 0x75u, 0x10u, 0x95u, 0x01u, 0x81u, 0x02u, \
      0x09u, 0x31u, 0x81u, 0x02u,                                               \
      0x05u, 0x0Du,                                                             \
    0xC0u

const uint8_t nt01_hid_touch_descriptor[] = {
    0x05u, 0x0Du, 0x09u, 0x04u, 0xA1u, 0x01u,
    0x85u, NT01_HID_TOUCH_REPORT_ID,
    NT01_FINGER_DESC, NT01_FINGER_DESC, NT01_FINGER_DESC, NT01_FINGER_DESC, NT01_FINGER_DESC,
    NT01_FINGER_DESC, NT01_FINGER_DESC, NT01_FINGER_DESC, NT01_FINGER_DESC, NT01_FINGER_DESC,
    0x09u, 0x54u, 0x75u, 0x08u, 0x95u, 0x01u, 0x15u, 0x00u, 0x26u, 0xFFu, 0x00u, 0x81u, 0x02u,
    0xC0u,
};

/* Active Stylus Digitizer (0x0D/0x02 -> 0x20), Report ID 4, 10 bytes:
 * Logical 0..18000 x 0..28800, Physical 146.5mm x 234.4mm (10.9" portrait 312 DPI). */
const uint8_t nt01_hid_pen_descriptor[] = {
    0x05u, 0x0Du, 0x09u, 0x02u, 0xA1u, 0x01u,
    0x85u, NT01_HID_PEN_REPORT_ID,
    0x09u, 0x20u, 0xA1u, 0x00u,
    0x09u, 0x42u, 0x09u, 0x44u, 0x09u, 0x5Au, 0x09u, 0x3Cu, 0x09u, 0x32u,
    0x15u, 0x00u, 0x25u, 0x01u, 0x75u, 0x01u, 0x95u, 0x05u, 0x81u, 0x02u,
    0x75u, 0x03u, 0x95u, 0x01u, 0x81u, 0x03u,
    0x05u, 0x01u, 0x55u, 0x0Eu, 0x65u, 0x11u,
    0x09u, 0x30u, 0x15u, 0x00u, 0x26u, 0x50u, 0x46u, /* 18000 */
    0x35u, 0x00u, 0x46u, 0xB9u, 0x05u,               /* 1465 (146.5 mm) */
    0x75u, 0x10u, 0x95u, 0x01u, 0x81u, 0x02u,
    0x09u, 0x31u, 0x26u, 0x80u, 0x70u,               /* 28800 */
    0x46u, 0x28u, 0x09u,                             /* 2344 (234.4 mm) */
    0x81u, 0x02u,
    0x05u, 0x0Du, 0x55u, 0x00u, 0x65u, 0x00u,
    0x09u, 0x30u, 0x26u, 0xFFu, 0x0Fu, 0x45u, 0x00u,
    0x75u, 0x10u, 0x95u, 0x01u, 0x81u, 0x02u,
    0x09u, 0x3Du, 0x09u, 0x3Eu,
    0x15u, 0xC4u, 0x25u, 0x3Cu, 0x35u, 0xC4u, 0x45u, 0x3Cu, 0x65u, 0x14u,
    0x75u, 0x08u, 0x95u, 0x02u, 0x81u, 0x02u,
    0xC0u, 0xC0u,
};

/* Optional absolute desktop pointer fallback (0x01/0x02, 5 bytes, no Report ID). */
const uint8_t nt01_hid_pointer_descriptor[] = {
    0x05u, 0x01u, 0x09u, 0x02u, 0xA1u, 0x01u,
    0x09u, 0x01u, 0xA1u, 0x00u,
    0x05u, 0x09u, 0x09u, 0x01u,
    0x15u, 0x00u, 0x25u, 0x01u, 0x75u, 0x01u, 0x95u, 0x01u, 0x81u, 0x02u,
    0x75u, 0x07u, 0x95u, 0x01u, 0x81u, 0x03u,
    0x05u, 0x01u, 0x09u, 0x30u, 0x09u, 0x31u,
    0x26u, 0xFFu, 0x7Fu, 0x75u, 0x10u, 0x95u, 0x02u, 0x81u, 0x02u,
    0xC0u, 0xC0u,
};

const unsigned nt01_hid_touch_descriptor_bytes = (unsigned)sizeof(nt01_hid_touch_descriptor);
const unsigned nt01_hid_pen_descriptor_bytes = (unsigned)sizeof(nt01_hid_pen_descriptor);
const unsigned nt01_hid_pointer_descriptor_bytes = (unsigned)sizeof(nt01_hid_pointer_descriptor);

struct bit_writer {
    uint8_t *report;
    size_t bytes;
    unsigned bit;
    int overflow;
};

static void put_bits(struct bit_writer *w, uint32_t value, unsigned bits) {
    for (unsigned i = 0u; i < bits; ++i) {
        const unsigned idx = w->bit >> 3;
        const unsigned off = w->bit & 7u;
        if (idx >= w->bytes) { w->overflow = 1; return; }
        if ((value >> i) & 1u) w->report[idx] |= (uint8_t)(1u << off);
        w->bit++;
    }
}

unsigned nt01_hid_touch_report(const struct nt01_hid_contact *contacts, unsigned count,
                               uint8_t *report, size_t bytes) {
    if (!report || bytes < NT01_HID_TOUCH_BYTES || count > NT01_HID_TOUCH_MAX_CONTACTS) return 0u;
    if (count != 0u && !contacts) return 0u;
    memset(report, 0, bytes);
    report[0] = NT01_HID_TOUCH_REPORT_ID;
    struct bit_writer w = {report + 1u, bytes - 1u, 0u, 0};
    for (unsigned i = 0u; i < NT01_HID_TOUCH_MAX_CONTACTS; ++i) {
        const struct nt01_hid_contact *c = (i < count) ? &contacts[i] : NULL;
        if (!c || (c->id == 0u && !c->active)) {
            put_bits(&w, 0u, 48u);
            continue;
        }
        const uint16_t x = c->x > NT01_HID_TOUCH_NORM_MAX ? NT01_HID_TOUCH_NORM_MAX : c->x;
        const uint16_t y = c->y > NT01_HID_TOUCH_NORM_MAX ? NT01_HID_TOUCH_NORM_MAX : c->y;
        const uint32_t flags = c->active ? 0x03u : 0x02u; /* TipSwitch | TouchValid */
        put_bits(&w, flags, 2u);
        put_bits(&w, 0u, 6u);
        put_bits(&w, c->id, 8u);
        put_bits(&w, x, 16u);
        put_bits(&w, y, 16u);
    }
    put_bits(&w, count, 8u);
    if (w.overflow || w.bit != NT01_HID_TOUCH_PAYLOAD_BYTES * 8u) return 0u;
    return NT01_HID_TOUCH_BYTES;
}

unsigned nt01_hid_pen_report(int in_range, int tip, int barrel1, int barrel2,
                             uint16_t x, uint16_t y, uint16_t pressure,
                             int8_t tilt_x, int8_t tilt_y,
                             uint8_t *report, size_t bytes) {
    if (!report || bytes < NT01_HID_PEN_BYTES) return 0u;
    if (x > 18000u) x = 18000u;
    if (y > 28800u) y = 28800u;
    if (pressure > 4095u) pressure = 4095u;
    if (tilt_x > 60) tilt_x = 60;
    if (tilt_x < -60) tilt_x = -60;
    if (tilt_y > 60) tilt_y = 60;
    if (tilt_y < -60) tilt_y = -60;
    uint8_t flags = 0u;
    if (tip) flags |= (1u << 0);
    if (barrel1) flags |= (1u << 1);
    if (barrel2) flags |= (1u << 2);
    if (in_range) flags |= (1u << 4);
    report[0] = NT01_HID_PEN_REPORT_ID;
    report[1] = flags;
    report[2] = (uint8_t)(x & 0xFFu);
    report[3] = (uint8_t)(x >> 8);
    report[4] = (uint8_t)(y & 0xFFu);
    report[5] = (uint8_t)(y >> 8);
    report[6] = (uint8_t)(pressure & 0xFFu);
    report[7] = (uint8_t)(pressure >> 8);
    report[8] = (uint8_t)tilt_x;
    report[9] = (uint8_t)tilt_y;
    return NT01_HID_PEN_BYTES;
}

unsigned nt01_hid_pointer_report(int down, uint16_t x, uint16_t y,
                                 uint8_t *report, size_t bytes) {
    if (!report || bytes < NT01_HID_POINTER_BYTES) return 0u;
    if (x > NT01_HID_POINTER_MAX) x = NT01_HID_POINTER_MAX;
    if (y > NT01_HID_POINTER_MAX) y = NT01_HID_POINTER_MAX;
    report[0] = down ? 1u : 0u;
    report[1] = (uint8_t)(x & 0xFFu);
    report[2] = (uint8_t)(x >> 8);
    report[3] = (uint8_t)(y & 0xFFu);
    report[4] = (uint8_t)(y >> 8);
    return NT01_HID_POINTER_BYTES;
}

unsigned nt01_hid_report_bits(const uint8_t *desc, size_t bytes, unsigned report_id) {
    if (!desc || bytes == 0u) return 0u;
    unsigned cur_id = 0u, rep_size = 0u, rep_count = 0u, bits = 0u;
    int has_size = 0, has_count = 0;
    size_t off = 0u;
    while (off < bytes) {
        const uint8_t p = desc[off];
        if (p == 0xFEu) {
            const unsigned len = (off + 1u < bytes) ? desc[off + 1u] : 0u;
            off += 3u + len;
            continue;
        }
        unsigned sz = p & 0x03u;
        if (sz == 3u) sz = 4u;
        if (off + 1u + sz > bytes) return 0u;
        unsigned val = 0u;
        for (unsigned i = 0u; i < sz; ++i) val |= (unsigned)desc[off + 1u + i] << (8u * i);
        switch (p & 0xFCu) {
        case 0x84u: cur_id = val; break;
        case 0x74u: rep_size = val; has_size = 1; break;
        case 0x94u: rep_count = val; has_count = 1; break;
        case 0x80u:
            if (cur_id == report_id) {
                if (!has_size || !has_count) return 0u;
                bits += rep_size * rep_count;
            }
            break;
        default: break;
        }
        off += 1u + sz;
    }
    return bits;
}
