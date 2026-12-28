/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* macOS 27.3 native HID descriptors and report packers for NT01 Touch, Stylus, Pointer, and Consumer Buttons. */
#ifndef NT01_HID_H
#define NT01_HID_H

#include <stddef.h>
#include <stdint.h>

#define NT01_HID_CONSUMER_REPORT_ID     2u
#define NT01_HID_CONSUMER_PAYLOAD_BYTES 1u
#define NT01_HID_CONSUMER_BYTES         2u

#define NT01_HID_TOUCH_REPORT_ID        3u
#define NT01_HID_TOUCH_MAX_CONTACTS     10u
#define NT01_HID_TOUCH_PAYLOAD_BYTES    61u
#define NT01_HID_TOUCH_BYTES            62u
#define NT01_HID_TOUCH_NORM_MAX         32767u

#define NT01_HID_PEN_REPORT_ID          4u
#define NT01_HID_PEN_PAYLOAD_BYTES      9u
#define NT01_HID_PEN_BYTES              10u

#define NT01_HID_POINTER_BYTES          5u
#define NT01_HID_POINTER_MAX            32767u

struct nt01_hid_contact {
    uint8_t id;
    uint8_t active;
    uint16_t x;  /* 0..32767 normalized */
    uint16_t y;  /* 0..32767 normalized */
};

extern const uint8_t nt01_hid_consumer_descriptor[];
extern const unsigned nt01_hid_consumer_descriptor_bytes;
extern const uint8_t nt01_hid_touch_descriptor[];
extern const unsigned nt01_hid_touch_descriptor_bytes;
extern const uint8_t nt01_hid_pen_descriptor[];
extern const unsigned nt01_hid_pen_descriptor_bytes;
extern const uint8_t nt01_hid_pen_landscape_descriptor[];
extern const unsigned nt01_hid_pen_landscape_descriptor_bytes;
extern const uint8_t nt01_hid_pointer_descriptor[];
extern const unsigned nt01_hid_pointer_descriptor_bytes;

unsigned nt01_hid_consumer_report(uint32_t mask, uint8_t *report, size_t bytes);
unsigned nt01_hid_touch_report(const struct nt01_hid_contact *contacts, unsigned count,
                               uint8_t *report, size_t bytes);
unsigned nt01_hid_pen_report(int in_range, int tip, int barrel1, int barrel2,
                             uint16_t x, uint16_t y, uint16_t pressure,
                             int8_t tilt_x, int8_t tilt_y,
                             uint8_t *report, size_t bytes);
unsigned nt01_hid_pointer_report(int down, uint16_t x, uint16_t y,
                                 uint8_t *report, size_t bytes);
unsigned nt01_hid_report_bits(const uint8_t *descriptor, size_t bytes, unsigned report_id);

void nt01_rotate_point(unsigned rot, unsigned raw_x, unsigned raw_y,
                       unsigned phys_w, unsigned phys_h,
                       unsigned *out_x, unsigned *out_y,
                       unsigned *out_w, unsigned *out_h);
void nt01_rotate_tilt(unsigned rot, int8_t raw_tx, int8_t raw_ty,
                      int8_t *out_tx, int8_t *out_ty);

#endif /* NT01_HID_H */
