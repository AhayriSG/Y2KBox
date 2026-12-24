/*
 * Shared VMware SVGA Screen Target presentation helpers (SVGA3D_P8 8-bit
 * palettized scanout conversion, palette refresh triggers, and unpresentable
 * quiesce recovery).
 *
 * Kept free of QEMU-internal dependencies so both hw/display/vmware_vga*.c and
 * the standalone T33b concurrency verification suite (xp/bench/) compile and
 * exercise the exact same production logic.
 *
 * SPDX-License-Identifier: GPL-2.0-or-later
 */

#ifndef HW_DISPLAY_VMSVGA_SCREEN_PRESENT_H
#define HW_DISPLAY_VMSVGA_SCREEN_PRESENT_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#define VMSVGA_PALETTE_ENTRIES 256u
#define VMSVGA_PALETTE_REG_COUNT (VMSVGA_PALETTE_ENTRIES * 3u)
#define VMSVGA_SVGA3D_P8_FORMAT 97u

static inline uint32_t vmsvga_screen_depth_bytes(uint32_t depth)
{
    switch (depth) {
    case 8:
        return 1u;
    case 15:
    case 16:
        return 2u;
    case 24:
        return 3u;
    case 32:
        return 4u;
    default:
        return 0u;
    }
}

static inline uint32_t vmsvga_pack_scanout_rgb(uint8_t red, uint8_t green,
                                               uint8_t blue, uint32_t depth)
{
    switch (depth) {
    case 15:
        return ((uint32_t)(red >> 3) << 10) |
               ((uint32_t)(green >> 3) << 5) |
               (uint32_t)(blue >> 3);
    case 16:
        return ((uint32_t)(red >> 3) << 11) |
               ((uint32_t)(green >> 2) << 5) |
               (uint32_t)(blue >> 3);
    case 24:
    case 32:
        return (uint32_t)blue | ((uint32_t)green << 8) | ((uint32_t)red << 16);
    default:
        return 0u;
    }
}

static inline void vmsvga_p8_sample_rgb(
    const uint32_t palette_regs[VMSVGA_PALETTE_REG_COUNT],
    uint8_t index, uint8_t *red, uint8_t *green, uint8_t *blue)
{
    size_t base = (size_t)index * 3u;

    *red = (uint8_t)(palette_regs[base] & 0xffu);
    *green = (uint8_t)(palette_regs[base + 1u] & 0xffu);
    *blue = (uint8_t)(palette_regs[base + 2u] & 0xffu);
}

static inline void vmsvga_p8_build_palette_lut(
    const uint32_t palette_regs[VMSVGA_PALETTE_REG_COUNT],
    uint32_t dst_depth, uint32_t lut[VMSVGA_PALETTE_ENTRIES])
{
    uint32_t i;

    for (i = 0; i < VMSVGA_PALETTE_ENTRIES; i++) {
        uint8_t red, green, blue;

        vmsvga_p8_sample_rgb(palette_regs, (uint8_t)i, &red, &green, &blue);
        lut[i] = vmsvga_pack_scanout_rgb(red, green, blue, dst_depth);
    }
}

static inline void vmsvga_store_pixel_le(uint8_t *dst, uint32_t bypp,
                                         uint32_t pixel)
{
    switch (bypp) {
    case 1:
        dst[0] = (uint8_t)pixel;
        break;
    case 2:
        dst[0] = (uint8_t)(pixel & 0xffu);
        dst[1] = (uint8_t)((pixel >> 8) & 0xffu);
        break;
    case 3:
        dst[0] = (uint8_t)(pixel & 0xffu);
        dst[1] = (uint8_t)((pixel >> 8) & 0xffu);
        dst[2] = (uint8_t)((pixel >> 16) & 0xffu);
        break;
    case 4:
        dst[0] = (uint8_t)(pixel & 0xffu);
        dst[1] = (uint8_t)((pixel >> 8) & 0xffu);
        dst[2] = (uint8_t)((pixel >> 16) & 0xffu);
        dst[3] = (uint8_t)((pixel >> 24) & 0xffu);
        break;
    default:
        break;
    }
}

/*
 * Convert an 8-bit palettized (SVGA3D_P8) rectangle into a scanout buffer of
 * depth 8, 15, 16, 24, or 32 using the SVGA register palette (768 RGB entries).
 */
static inline bool vmsvga_p8_present_rect_to_buffer(
    const uint8_t *src_base, size_t src_size, uint32_t src_pitch,
    uint32_t src_x, uint32_t src_y,
    uint8_t *dst_base, size_t dst_size, uint32_t dst_pitch,
    uint32_t dst_x, uint32_t dst_y, uint32_t dst_depth,
    uint32_t width, uint32_t height,
    const uint32_t palette_regs[VMSVGA_PALETTE_REG_COUNT])
{
    uint32_t dst_bypp = vmsvga_screen_depth_bytes(dst_depth);
    uint64_t src_row_bytes;
    uint64_t dst_row_bytes;
    uint64_t src_offset;
    uint64_t dst_offset;
    uint64_t src_end;
    uint64_t dst_end;
    uint32_t row;

    if (src_base == NULL || dst_base == NULL || palette_regs == NULL ||
        dst_bypp == 0 || src_pitch == 0 || dst_pitch == 0) {
        return false;
    }

    if (width == 0 || height == 0) {
        return true;
    }

    src_row_bytes = (uint64_t)width;
    dst_row_bytes = (uint64_t)width * dst_bypp;
    if (src_row_bytes > src_pitch || dst_row_bytes > dst_pitch) {
        return false;
    }

    src_offset = (uint64_t)src_y * src_pitch + (uint64_t)src_x;
    dst_offset = (uint64_t)dst_y * dst_pitch + (uint64_t)dst_x * dst_bypp;
    src_end = src_offset + (uint64_t)(height - 1u) * src_pitch + src_row_bytes;
    dst_end = dst_offset + (uint64_t)(height - 1u) * dst_pitch + dst_row_bytes;
    if (src_end > src_size || dst_end > dst_size) {
        return false;
    }

    if (dst_depth == 8u) {
        for (row = 0; row < height; row++) {
            const uint8_t *src = src_base + src_offset +
                                 (uint64_t)row * src_pitch;
            uint8_t *dst = dst_base + dst_offset + (uint64_t)row * dst_pitch;
            memcpy(dst, src, (size_t)width);
        }
        return true;
    }

    {
        uint32_t lut[VMSVGA_PALETTE_ENTRIES];

        vmsvga_p8_build_palette_lut(palette_regs, dst_depth, lut);

        if (dst_depth == 32u) {
            for (row = 0; row < height; row++) {
                const uint8_t *src = src_base + src_offset +
                                     (uint64_t)row * src_pitch;
                uint8_t *dst = dst_base + dst_offset +
                               (uint64_t)row * dst_pitch;
                uint32_t col;

                for (col = 0; col < width; col++) {
                    vmsvga_store_pixel_le(dst + (size_t)col * 4u, 4u,
                                          lut[src[col]]);
                }
            }
        } else {
            for (row = 0; row < height; row++) {
                const uint8_t *src = src_base + src_offset +
                                     (uint64_t)row * src_pitch;
                uint8_t *dst = dst_base + dst_offset +
                               (uint64_t)row * dst_pitch;
                uint32_t col;

                for (col = 0; col < width; col++) {
                    vmsvga_store_pixel_le(dst + (size_t)col * dst_bypp,
                                          dst_bypp, lut[src[col]]);
                }
            }
        }
    }

    return true;
}

/*
 * Scaled 8-bit palettized (SVGA3D_P8) blit into a 32-bpp scanout mirror.
 */
static inline bool vmsvga_p8_present_scaled_rect(
    const uint8_t *src_base, size_t src_size, uint32_t src_pitch,
    int32_t src_left, int32_t src_top, int64_t src_width, int64_t src_height,
    uint8_t *dst_base, size_t dst_size, uint32_t dst_pitch,
    int32_t dst_origin_x, int32_t dst_origin_y,
    int64_t dst_width, int64_t dst_height,
    int64_t local_left, int64_t local_top,
    int64_t local_right, int64_t local_bottom,
    const uint32_t palette_regs[VMSVGA_PALETTE_REG_COUNT])
{
    uint32_t lut[VMSVGA_PALETTE_ENTRIES];
    int64_t y;

    if (src_base == NULL || dst_base == NULL || palette_regs == NULL ||
        src_width <= 0 || src_height <= 0 || dst_width <= 0 || dst_height <= 0 ||
        src_pitch == 0 || dst_pitch == 0) {
        return false;
    }

    if (local_right <= local_left || local_bottom <= local_top) {
        return true;
    }

    vmsvga_p8_build_palette_lut(palette_regs, 32u, lut);

    for (y = local_top; y < local_bottom; y++) {
        uint32_t src_y = (uint32_t)((int64_t)src_top +
                                    (y * src_height) / dst_height);
        int64_t dst_y = (int64_t)dst_origin_y + y;
        int64_t dst_x0 = (int64_t)dst_origin_x + local_left;
        uint64_t dst_off;
        uint64_t dst_row_end;
        uint8_t *dst;
        int64_t x;

        if (dst_y < 0 || dst_x0 < 0) {
            return false;
        }
        dst_off = (uint64_t)dst_y * dst_pitch + (uint64_t)dst_x0 * 4u;
        dst_row_end = dst_off + (uint64_t)(local_right - local_left) * 4u;
        if (dst_row_end > dst_size) {
            return false;
        }
        dst = dst_base + dst_off;

        for (x = local_left; x < local_right; x++) {
            uint32_t src_x = (uint32_t)((int64_t)src_left +
                                        (x * src_width) / dst_width);
            uint64_t src_off = (uint64_t)src_y * src_pitch + (uint64_t)src_x;

            if (src_off >= src_size) {
                return false;
            }
            vmsvga_store_pixel_le(dst, 4u, lut[src_base[src_off]]);
            dst += 4u;
        }
    }

    return true;
}

/*
 * Returns true when an SVGA_REG_PALETTE_* register update should queue a full
 * Screen Target re-presentation because the active Screen Target is an 8-bit
 * palettized (SVGA3D_P8) surface whose host mirror is 32-bpp RGB.
 */
static inline bool vmsvga_screen_target_palette_needs_refresh(
    bool screen_defined, uint32_t active_sid, uint32_t invalid_sid,
    bool surface_valid, bool content_valid, uint32_t surface_format,
    uint32_t width, uint32_t height)
{
    return screen_defined && active_sid != invalid_sid && surface_valid &&
           content_valid && surface_format == VMSVGA_SVGA3D_P8_FORMAT &&
           width != 0 && height != 0;
}

/*
 * Returns true when a failed Screen Target quiesce flush may safely drop the
 * queued dirty rects because the target surface is missing or has an
 * unpresentable format (preventing a permanent SCREEN_TARGET_PENDING wedge
 * during mode switches or DEFINE_GB_SURFACE).
 */
static inline bool vmsvga_screen_target_quiesce_can_drop_unpresentable(
    bool flush_ok, bool has_surface, bool format_presentable)
{
    return !flush_ok && (!has_surface || !format_presentable);
}

#endif /* HW_DISPLAY_VMSVGA_SCREEN_PRESENT_H */
