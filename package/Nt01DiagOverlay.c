/* SPDX-License-Identifier: BSD-2-Clause-Patent */
/* Off-by-default 3-line live diagnostic HUD rendered directly onto the NT01 GOP framebuffer. */
#include "Nt01DiagOverlay.h"

#include <stddef.h>

volatile uint32_t nt01_diag_overlay_enabled = 0u;

static const uint8_t kFont5x7[64][5] = {
    {0x00u, 0x00u, 0x00u, 0x00u, 0x00u}, /* ' ' */
    {0x00u, 0x00u, 0x5Fu, 0x00u, 0x00u}, /* '!' */
    {0x00u, 0x07u, 0x00u, 0x07u, 0x00u}, /* '"' */
    {0x14u, 0x7Fu, 0x14u, 0x7Fu, 0x14u}, /* '#' */
    {0x24u, 0x2Au, 0x7Fu, 0x2Au, 0x12u}, /* '$' */
    {0x23u, 0x13u, 0x08u, 0x64u, 0x62u}, /* '%' */
    {0x36u, 0x49u, 0x55u, 0x22u, 0x50u}, /* '&' */
    {0x00u, 0x05u, 0x03u, 0x00u, 0x00u}, /* '\'' */
    {0x00u, 0x1Cu, 0x22u, 0x41u, 0x00u}, /* '(' */
    {0x00u, 0x41u, 0x22u, 0x1Cu, 0x00u}, /* ')' */
    {0x14u, 0x08u, 0x3Eu, 0x08u, 0x14u}, /* '*' */
    {0x08u, 0x08u, 0x3Eu, 0x08u, 0x08u}, /* '+' */
    {0x00u, 0x50u, 0x30u, 0x00u, 0x00u}, /* ',' */
    {0x08u, 0x08u, 0x08u, 0x08u, 0x08u}, /* '-' */
    {0x00u, 0x60u, 0x60u, 0x00u, 0x00u}, /* '.' */
    {0x20u, 0x10u, 0x08u, 0x04u, 0x02u}, /* '/' */
    {0x3Eu, 0x51u, 0x49u, 0x45u, 0x3Eu}, /* '0' */
    {0x00u, 0x42u, 0x7Fu, 0x40u, 0x00u}, /* '1' */
    {0x42u, 0x61u, 0x51u, 0x49u, 0x46u}, /* '2' */
    {0x21u, 0x41u, 0x45u, 0x4Bu, 0x31u}, /* '3' */
    {0x18u, 0x14u, 0x12u, 0x7Fu, 0x10u}, /* '4' */
    {0x27u, 0x45u, 0x45u, 0x45u, 0x39u}, /* '5' */
    {0x3Cu, 0x4Au, 0x49u, 0x49u, 0x30u}, /* '6' */
    {0x01u, 0x71u, 0x09u, 0x05u, 0x03u}, /* '7' */
    {0x36u, 0x49u, 0x49u, 0x49u, 0x36u}, /* '8' */
    {0x06u, 0x49u, 0x49u, 0x29u, 0x1Eu}, /* '9' */
    {0x00u, 0x36u, 0x36u, 0x00u, 0x00u}, /* ':' */
    {0x00u, 0x56u, 0x36u, 0x00u, 0x00u}, /* ';' */
    {0x08u, 0x14u, 0x22u, 0x41u, 0x00u}, /* '<' */
    {0x14u, 0x14u, 0x14u, 0x14u, 0x14u}, /* '=' */
    {0x00u, 0x41u, 0x22u, 0x14u, 0x08u}, /* '>' */
    {0x02u, 0x01u, 0x51u, 0x09u, 0x06u}, /* '?' */
    {0x32u, 0x49u, 0x79u, 0x41u, 0x3Eu}, /* '@' */
    {0x7Eu, 0x11u, 0x11u, 0x11u, 0x7Eu}, /* 'A' */
    {0x7Fu, 0x49u, 0x49u, 0x49u, 0x36u}, /* 'B' */
    {0x3Eu, 0x41u, 0x41u, 0x41u, 0x22u}, /* 'C' */
    {0x7Fu, 0x41u, 0x41u, 0x22u, 0x1Cu}, /* 'D' */
    {0x7Fu, 0x49u, 0x49u, 0x49u, 0x41u}, /* 'E' */
    {0x7Fu, 0x09u, 0x09u, 0x09u, 0x01u}, /* 'F' */
    {0x3Eu, 0x41u, 0x49u, 0x49u, 0x7Au}, /* 'G' */
    {0x7Fu, 0x08u, 0x08u, 0x08u, 0x7Fu}, /* 'H' */
    {0x00u, 0x41u, 0x7Fu, 0x41u, 0x00u}, /* 'I' */
    {0x20u, 0x40u, 0x41u, 0x3Fu, 0x01u}, /* 'J' */
    {0x7Fu, 0x08u, 0x14u, 0x22u, 0x41u}, /* 'K' */
    {0x7Fu, 0x40u, 0x40u, 0x40u, 0x40u}, /* 'L' */
    {0x7Fu, 0x02u, 0x0Cu, 0x02u, 0x7Fu}, /* 'M' */
    {0x7Fu, 0x04u, 0x08u, 0x10u, 0x7Fu}, /* 'N' */
    {0x3Eu, 0x41u, 0x41u, 0x41u, 0x3Eu}, /* 'O' */
    {0x7Fu, 0x09u, 0x09u, 0x09u, 0x06u}, /* 'P' */
    {0x3Eu, 0x41u, 0x51u, 0x21u, 0x5Eu}, /* 'Q' */
    {0x7Fu, 0x09u, 0x19u, 0x29u, 0x46u}, /* 'R' */
    {0x46u, 0x49u, 0x49u, 0x49u, 0x31u}, /* 'S' */
    {0x01u, 0x01u, 0x7Fu, 0x01u, 0x01u}, /* 'T' */
    {0x3Fu, 0x40u, 0x40u, 0x40u, 0x3Fu}, /* 'U' */
    {0x1Fu, 0x20u, 0x40u, 0x20u, 0x1Fu}, /* 'V' */
    {0x3Fu, 0x40u, 0x38u, 0x40u, 0x3Fu}, /* 'W' */
    {0x63u, 0x14u, 0x08u, 0x14u, 0x63u}, /* 'X' */
    {0x07u, 0x08u, 0x70u, 0x08u, 0x07u}, /* 'Y' */
    {0x61u, 0x51u, 0x49u, 0x45u, 0x43u}, /* 'Z' */
    {0x00u, 0x7Fu, 0x41u, 0x41u, 0x00u}, /* '[' */
    {0x02u, 0x04u, 0x08u, 0x10u, 0x20u}, /* '\\' */
    {0x00u, 0x41u, 0x41u, 0x7Fu, 0x00u}, /* ']' */
    {0x04u, 0x02u, 0x01u, 0x02u, 0x04u}, /* '^' */
    {0x40u, 0x40u, 0x40u, 0x40u, 0x40u}, /* '_' */
};

void nt01_diag_overlay_toggle(void) {
    (void)__atomic_xor_fetch(&nt01_diag_overlay_enabled, 1u, __ATOMIC_ACQ_REL);
}

static inline void put_logical_px(volatile uint8_t *dst, uint64_t stride,
                                  uint32_t phys_w, uint32_t phys_h, unsigned rot,
                                  uint32_t lx, uint32_t ly, uint32_t color) {
    uint32_t px, py;
    if (rot == 1u) {
        px = (phys_w - 1u) - ly;
        py = lx;
    } else if (rot == 3u) {
        px = ly;
        py = (phys_h - 1u) - lx;
    } else {
        px = lx;
        py = ly;
    }
    if (px >= phys_w || py >= phys_h) return;
    *(volatile uint32_t *)(dst + stride * (uint64_t)py + (uint64_t)px * 4u) = color;
}

static void draw_char_2x(volatile uint8_t *dst, uint64_t stride,
                         uint32_t phys_w, uint32_t phys_h, unsigned rot,
                         uint32_t x, uint32_t y, char ch, uint32_t color) {
    unsigned code = (unsigned)(uint8_t)ch;
    if (code >= (unsigned)'a' && code <= (unsigned)'z') code -= 32u;
    if (code < 0x20u || code > 0x5Fu) code = (unsigned)'?';
    const uint8_t *glyph = kFont5x7[code - 0x20u];
    for (uint32_t col = 0u; col < 5u; ++col) {
        const uint8_t bits = glyph[col];
        for (uint32_t row = 0u; row < 7u; ++row) {
            if (((bits >> row) & 1u) == 0u) continue;
            const uint32_t lx = x + col * 2u;
            const uint32_t ly = y + row * 2u;
            put_logical_px(dst, stride, phys_w, phys_h, rot, lx, ly, color);
            put_logical_px(dst, stride, phys_w, phys_h, rot, lx + 1u, ly, color);
            put_logical_px(dst, stride, phys_w, phys_h, rot, lx, ly + 1u, color);
            put_logical_px(dst, stride, phys_w, phys_h, rot, lx + 1u, ly + 1u, color);
        }
    }
}

static void draw_line_2x(volatile uint8_t *dst, uint64_t stride,
                         uint32_t phys_w, uint32_t phys_h, unsigned rot,
                         uint32_t x, uint32_t y, uint32_t max_x,
                         const char *text, uint32_t color) {
    if (!text) return;
    uint32_t cx = x;
    for (size_t i = 0u; text[i] != '\0'; ++i) {
        if (cx + 12u > max_x) break;
        draw_char_2x(dst, stride, phys_w, phys_h, rot, cx, y, text[i], color);
        cx += 12u;
    }
}

void nt01_diag_overlay_draw_lines(volatile void *fb, uint64_t fb_bytes, uint64_t fb_stride,
                                  uint32_t phys_w, uint32_t phys_h, unsigned rot,
                                  const char *l1, const char *l2, const char *l3) {
    if (!fb || phys_w == 0u || phys_h == 0u) return;
    if (fb_stride < (uint64_t)phys_w * 4u) return;
    if (fb_stride * (uint64_t)(phys_h - 1u) + (uint64_t)phys_w * 4u > fb_bytes) return;

    const int swapped = (rot == 1u || rot == 3u);
    const uint32_t log_w = swapped ? phys_h : phys_w;
    const uint32_t log_h = swapped ? phys_w : phys_h;
    if (log_w <= 64u || log_h <= 80u) return;

    const uint32_t x0 = 48u;
    const uint32_t y0 = 64u;
    uint32_t box_w = 1400u;
    if (box_w > log_w - 64u) box_w = log_w - 64u;
    uint32_t box_h = 88u;
    if (box_h > log_h - 80u) box_h = log_h - 80u;
    if (box_w < 24u || box_h < 72u) return;

    volatile uint8_t *dst = (volatile uint8_t *)fb;
    const uint32_t bg = 0xFF0A1018u;
    const uint32_t border = 0xFF00D8FFu;
    for (uint32_t dy = 0u; dy < box_h; ++dy) {
        const int is_border_y = (dy < 2u || dy + 2u >= box_h);
        for (uint32_t dx = 0u; dx < box_w; ++dx) {
            const int is_border = is_border_y || (dx < 2u || dx + 2u >= box_w);
            put_logical_px(dst, fb_stride, phys_w, phys_h, rot,
                           x0 + dx, y0 + dy, is_border ? border : bg);
        }
    }

    const uint32_t max_x = x0 + box_w - 8u;
    draw_line_2x(dst, fb_stride, phys_w, phys_h, rot, x0 + 10u, y0 + 12u, max_x, l1, 0xFFFFFFFFu);
    draw_line_2x(dst, fb_stride, phys_w, phys_h, rot, x0 + 10u, y0 + 34u, max_x, l2, 0xFFFFFFFFu);
    draw_line_2x(dst, fb_stride, phys_w, phys_h, rot, x0 + 10u, y0 + 56u, max_x, l3, 0xFFFFFF90u);
}

void nt01_diag_overlay_render(volatile void *fb, uint64_t fb_bytes, uint64_t fb_stride,
                              uint32_t phys_w, uint32_t phys_h, unsigned rot) {
    char l1[128];
    char l2[128];
    char l3[128];
    l1[0] = '\0';
    l2[0] = '\0';
    l3[0] = '\0';
    nt01_diag_fill_lines(l1, l2, l3);
    nt01_diag_overlay_draw_lines(fb, fb_bytes, fb_stride, phys_w, phys_h, rot, l1, l2, l3);
}
