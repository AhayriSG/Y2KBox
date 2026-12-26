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

/*
 * Direct GART-mapped MOB Screen Target change detection helpers.
 *
 * Legacy DirectDraw applications may lock a primary surface once to obtain its
 * linear BAR1/GART pointer and then write subsequent frames directly into the
 * bound MOB without issuing per-frame UPDATE_GB_IMAGE or UPDATE_GB_SCREENTARGET
 * commands.  Comparing each scanline against a byte-exact shadow of the last
 * observed MOB contents lets display refresh pull only the pixels the guest
 * actually modified in the MOB while leaving host-only updates (SURFACE_COPY,
 * STRETCHBLT, 3D renders) untouched.
 */
#define VMSVGA_MOB_SYNC_MAX_RECTS 16u
#define VMSVGA_MOB_SYNC_MERGE_ROW_GAP 15u

typedef struct vmsvga_mob_sync_rect_s {
    uint32_t x;
    uint32_t y;
    uint32_t w;
    uint32_t h;
} VMSVGAMobSyncRect;

static inline bool vmsvga_mob_sync_eligible(
    bool screen_defined, bool gart_enabled, uint32_t gart_map_count,
    bool guest_backed, bool d3d9_resident, bool d3d11_resident,
    uint32_t multisample_count, uint32_t width, uint32_t height,
    uint32_t bytes_per_pixel)
{
    return screen_defined && gart_enabled && gart_map_count != 0 &&
           guest_backed && !d3d9_resident && !d3d11_resident &&
           multisample_count <= 1u && width != 0 && height != 0 &&
           bytes_per_pixel >= 1u && bytes_per_pixel <= 4u;
}

static inline bool vmsvga_mob_sync_diff_row(
    const uint8_t *mob_row, uint8_t *shadow_row, uint8_t *dst_row,
    uint32_t width, uint32_t bytes_per_pixel,
    uint32_t *first_x_out, uint32_t *last_x_out)
{
    size_t row_bytes;
    bool copy_dst;
    uint32_t first_x;
    uint32_t last_x;
    uint32_t x;

    if (mob_row == NULL || shadow_row == NULL || width == 0 ||
        bytes_per_pixel < 1u || bytes_per_pixel > 4u ||
        first_x_out == NULL || last_x_out == NULL) {
        return false;
    }

    row_bytes = (size_t)width * (size_t)bytes_per_pixel;
    if (memcmp(mob_row, shadow_row, row_bytes) == 0) {
        return false;
    }

    copy_dst = dst_row != NULL && dst_row != mob_row;
    first_x = width;
    last_x = 0;

    if (bytes_per_pixel == 1u) {
        for (x = 0; x + 8u <= width; x += 8u) {
            uint64_t m64;
            uint64_t s64;

            memcpy(&m64, mob_row + x, sizeof(m64));
            memcpy(&s64, shadow_row + x, sizeof(s64));
            if (m64 == s64) {
                continue;
            }
            {
                uint8_t mb[8];
                uint8_t sb[8];
                uint32_t k;

                memcpy(mb, &m64, sizeof(mb));
                memcpy(sb, &s64, sizeof(sb));
                for (k = 0; k < 8u; k++) {
                    if (mb[k] != sb[k]) {
                        uint32_t px = x + k;

                        shadow_row[px] = mb[k];
                        if (copy_dst) {
                            dst_row[px] = mb[k];
                        }
                        if (px < first_x) {
                            first_x = px;
                        }
                        last_x = px;
                    }
                }
            }
        }
        for (; x < width; x++) {
            uint8_t v = mob_row[x];

            if (v != shadow_row[x]) {
                shadow_row[x] = v;
                if (copy_dst) {
                    dst_row[x] = v;
                }
                if (x < first_x) {
                    first_x = x;
                }
                last_x = x;
            }
        }
    } else if (bytes_per_pixel == 2u) {
        for (x = 0; x + 4u <= width; x += 4u) {
            size_t base_off = (size_t)x * 2u;
            uint64_t m64;
            uint64_t s64;

            memcpy(&m64, mob_row + base_off, sizeof(m64));
            memcpy(&s64, shadow_row + base_off, sizeof(s64));
            if (m64 == s64) {
                continue;
            }
            {
                uint16_t mp[4];
                uint16_t sp[4];
                uint32_t k;

                memcpy(mp, &m64, sizeof(mp));
                memcpy(sp, &s64, sizeof(sp));
                for (k = 0; k < 4u; k++) {
                    if (mp[k] != sp[k]) {
                        uint32_t px = x + k;
                        size_t off = (size_t)px * 2u;

                        memcpy(shadow_row + off, &mp[k], sizeof(mp[k]));
                        if (copy_dst) {
                            memcpy(dst_row + off, &mp[k], sizeof(mp[k]));
                        }
                        if (px < first_x) {
                            first_x = px;
                        }
                        last_x = px;
                    }
                }
            }
        }
        for (; x < width; x++) {
            size_t off = (size_t)x * 2u;
            uint16_t mp;
            uint16_t sp;

            memcpy(&mp, mob_row + off, sizeof(mp));
            memcpy(&sp, shadow_row + off, sizeof(sp));
            if (mp != sp) {
                memcpy(shadow_row + off, &mp, sizeof(mp));
                if (copy_dst) {
                    memcpy(dst_row + off, &mp, sizeof(mp));
                }
                if (x < first_x) {
                    first_x = x;
                }
                last_x = x;
            }
        }
    } else if (bytes_per_pixel == 4u) {
        for (x = 0; x + 2u <= width; x += 2u) {
            size_t base_off = (size_t)x * 4u;
            uint64_t m64;
            uint64_t s64;

            memcpy(&m64, mob_row + base_off, sizeof(m64));
            memcpy(&s64, shadow_row + base_off, sizeof(s64));
            if (m64 == s64) {
                continue;
            }
            {
                uint32_t mp[2];
                uint32_t sp[2];
                uint32_t k;

                memcpy(mp, &m64, sizeof(mp));
                memcpy(sp, &s64, sizeof(sp));
                for (k = 0; k < 2u; k++) {
                    if (mp[k] != sp[k]) {
                        uint32_t px = x + k;
                        size_t off = (size_t)px * 4u;

                        memcpy(shadow_row + off, &mp[k], sizeof(mp[k]));
                        if (copy_dst) {
                            memcpy(dst_row + off, &mp[k], sizeof(mp[k]));
                        }
                        if (px < first_x) {
                            first_x = px;
                        }
                        last_x = px;
                    }
                }
            }
        }
        for (; x < width; x++) {
            size_t off = (size_t)x * 4u;
            uint32_t mp;
            uint32_t sp;

            memcpy(&mp, mob_row + off, sizeof(mp));
            memcpy(&sp, shadow_row + off, sizeof(sp));
            if (mp != sp) {
                memcpy(shadow_row + off, &mp, sizeof(mp));
                if (copy_dst) {
                    memcpy(dst_row + off, &mp, sizeof(mp));
                }
                if (x < first_x) {
                    first_x = x;
                }
                last_x = x;
            }
        }
    } else {
        for (x = 0; x < width; x++) {
            size_t off = (size_t)x * 3u;
            uint8_t mp[3];

            mp[0] = mob_row[off];
            mp[1] = mob_row[off + 1u];
            mp[2] = mob_row[off + 2u];
            if (mp[0] != shadow_row[off] ||
                mp[1] != shadow_row[off + 1u] ||
                mp[2] != shadow_row[off + 2u]) {
                shadow_row[off] = mp[0];
                shadow_row[off + 1u] = mp[1];
                shadow_row[off + 2u] = mp[2];
                if (copy_dst) {
                    dst_row[off] = mp[0];
                    dst_row[off + 1u] = mp[1];
                    dst_row[off + 2u] = mp[2];
                }
                if (x < first_x) {
                    first_x = x;
                }
                last_x = x;
            }
        }
    }

    if (first_x >= width) {
        return false;
    }

    *first_x_out = first_x;
    *last_x_out = last_x;
    return true;
}

static inline void vmsvga_mob_sync_accumulate_span(
    VMSVGAMobSyncRect *rects, uint32_t *rect_count, uint32_t max_rects,
    uint32_t y, uint32_t first_x, uint32_t last_x)
{
    uint32_t count;
    uint32_t span_w;

    if (rects == NULL || rect_count == NULL || max_rects == 0 ||
        last_x < first_x) {
        return;
    }

    count = *rect_count;
    span_w = last_x - first_x + 1u;

    if (count == 0) {
        rects[0].x = first_x;
        rects[0].y = y;
        rects[0].w = span_w;
        rects[0].h = 1u;
        *rect_count = 1u;
        return;
    }

    {
        VMSVGAMobSyncRect *last = &rects[count - 1u];
        uint64_t last_bottom = (uint64_t)last->y + last->h;

        if ((uint64_t)y >= last->y &&
            (uint64_t)y <= last_bottom + VMSVGA_MOB_SYNC_MERGE_ROW_GAP) {
            uint32_t x0 = first_x < last->x ? first_x : last->x;
            uint64_t last_right = (uint64_t)last->x + last->w;
            uint64_t span_right = (uint64_t)last_x + 1u;
            uint64_t x1 = span_right > last_right ? span_right : last_right;
            uint64_t y1 = (uint64_t)y + 1u > last_bottom
                              ? (uint64_t)y + 1u
                              : last_bottom;

            last->x = x0;
            last->w = (uint32_t)(x1 - x0);
            last->h = (uint32_t)(y1 - last->y);
            return;
        }
    }

    if (count < max_rects) {
        rects[count].x = first_x;
        rects[count].y = y;
        rects[count].w = span_w;
        rects[count].h = 1u;
        *rect_count = count + 1u;
        return;
    }

    /* Collapse all accumulated bands plus the new span into one union rect. */
    {
        uint32_t x0 = first_x;
        uint32_t y0 = y;
        uint64_t x1 = (uint64_t)last_x + 1u;
        uint64_t y1 = (uint64_t)y + 1u;
        uint32_t i;

        for (i = 0; i < count; i++) {
            uint64_t rx1 = (uint64_t)rects[i].x + rects[i].w;
            uint64_t ry1 = (uint64_t)rects[i].y + rects[i].h;

            if (rects[i].x < x0) {
                x0 = rects[i].x;
            }
            if (rects[i].y < y0) {
                y0 = rects[i].y;
            }
            if (rx1 > x1) {
                x1 = rx1;
            }
            if (ry1 > y1) {
                y1 = ry1;
            }
        }

        rects[0].x = x0;
        rects[0].y = y0;
        rects[0].w = (uint32_t)(x1 - x0);
        rects[0].h = (uint32_t)(y1 - y0);
        *rect_count = 1u;
    }
}

static inline bool vmsvga_mob_sync_update_shadow_box(
    uint8_t *shadow_base, size_t shadow_size,
    uint32_t width, uint32_t height, uint32_t bytes_per_pixel,
    const uint8_t *src_base, size_t src_size, uint32_t src_pitch,
    uint32_t box_x, uint32_t box_y, uint32_t box_w, uint32_t box_h)
{
    uint32_t clamped_w;
    uint32_t clamped_h;
    uint64_t shadow_pitch;
    uint64_t copy_bytes;
    uint32_t row;

    if (shadow_base == NULL || src_base == NULL || width == 0 || height == 0 ||
        bytes_per_pixel < 1u || bytes_per_pixel > 4u || src_pitch == 0) {
        return false;
    }

    if (box_w == 0 || box_h == 0 || box_x >= width || box_y >= height) {
        return true;
    }

    clamped_w = box_w <= width - box_x ? box_w : width - box_x;
    clamped_h = box_h <= height - box_y ? box_h : height - box_y;
    shadow_pitch = (uint64_t)width * bytes_per_pixel;
    copy_bytes = (uint64_t)clamped_w * bytes_per_pixel;

    if (shadow_pitch * height > shadow_size ||
        (uint64_t)box_x * bytes_per_pixel + copy_bytes > src_pitch) {
        return false;
    }

    for (row = 0; row < clamped_h; row++) {
        uint64_t y = (uint64_t)box_y + row;
        uint64_t shadow_off = y * shadow_pitch + (uint64_t)box_x * bytes_per_pixel;
        uint64_t src_off = y * src_pitch + (uint64_t)box_x * bytes_per_pixel;

        if (shadow_off > shadow_size || copy_bytes > shadow_size - shadow_off ||
            src_off > src_size || copy_bytes > src_size - src_off) {
            return false;
        }
        memcpy(shadow_base + shadow_off, src_base + src_off, (size_t)copy_bytes);
    }

    return true;
}

#endif /* HW_DISPLAY_VMSVGA_SCREEN_PRESENT_H */
