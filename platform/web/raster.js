/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * raster.js — the KIN sketch framebuffer. Pure and DOM-free: no imports, no
 * browser globals, so node can exercise it directly.
 *
 * This is the device's real render target: RGB565, 240x240, 2 bytes/px
 * (DISPLAY_WIDTH/HEIGHT/BYTES_PER_PIXEL in src/display_service.h). The host
 * renders player_* calls into this buffer, then expands it to RGBA for
 * display. Sketch authors see exactly the colours the panel can represent:
 * no dithering, no quantisation, no post-processing.
 *
 * Colour argument everywhere is 0xRRGGBBAA (src/display_service.h), converted
 * with the device's own truncation:
 *   r5 = R >> 3, g6 = G >> 2, b5 = B >> 3   (no rounding, alpha dropped)
 * Expansion back to 8-bit replicates the top bits, the standard inverse.
 *
 * There is no auto-clear: a sketch owns its frame via player_clear. A fresh
 * buffer is all zeros, i.e. unpainted black.
 */

export const DISPLAY_WIDTH = 240;
export const DISPLAY_HEIGHT = 240;

/** 0xRRGGBBAA -> RGB565, exactly as display_service.c rgba_to_rgb565. */
export function rgba8888ToRgb565(rgba) {
    const u = rgba >>> 0;
    const r = (u >>> 27) & 0x1f;
    const g = (u >>> 18) & 0x3f;
    const b = (u >>> 11) & 0x1f;
    return (r << 11) | (g << 5) | b;
}

/** RGB565 -> [r, g, b, a] bytes for ImageData upload. Alpha is always 255. */
export function rgb565ToRgba8888(px) {
    const r5 = (px >> 11) & 0x1f;
    const g6 = (px >> 5) & 0x3f;
    const b5 = px & 0x1f;
    return [(r5 << 3) | (r5 >> 2), (g6 << 2) | (g6 >> 4), (b5 << 3) | (b5 >> 2), 255];
}

/*
 * Channel-wise source-over blend in RGB565 space, matching blend_rgb565 in
 * src/kdp_images.c: dst = (src*a + dst*(255-a)) / 255 per channel, in the
 * 5/6/5 widths of the wire format. Callers skip a == 0 and short-circuit
 * a == 255; all inputs are non-negative so (x / 255) | 0 is the C truncation.
 */
function blendRgb565(src, dst, alpha) {
    const inv = 255 - alpha;
    const r = (((((src >> 11) & 0x1f) * alpha + ((dst >> 11) & 0x1f) * inv) / 255) | 0);
    const g = (((((src >> 5) & 0x3f) * alpha + ((dst >> 5) & 0x3f) * inv) / 255) | 0);
    const b = ((((src & 0x1f) * alpha + ((dst & 0x1f) * inv)) / 255) | 0);
    return (r << 11) | (g << 5) | b;
}

export class Framebuffer {
    constructor(width = DISPLAY_WIDTH, height = DISPLAY_HEIGHT) {
        this.width = width;
        this.height = height;
        this.pixels = new Uint16Array(width * height);
    }

    /** player_clear: fill the whole frame. */
    clear(rgba) {
        this.pixels.fill(rgba8888ToRgb565(rgba));
    }

    /** player_fill_rect: clipped solid rect, matching display_service_fill_rect. */
    fill_rect(x, y, w, h, rgba) {
        x |= 0;
        y |= 0;
        w |= 0;
        h |= 0;
        if (w <= 0 || h <= 0) {
            return;
        }
        const left = x < 0 ? 0 : x;
        const top = y < 0 ? 0 : y;
        const right = x + w > this.width ? this.width : x + w;
        const bottom = y + h > this.height ? this.height : y + h;
        if (left >= right || top >= bottom) {
            return;
        }
        const px = rgba8888ToRgb565(rgba);
        for (let row = top; row < bottom; row++) {
            const base = row * this.width;
            for (let col = left; col < right; col++) {
                this.pixels[base + col] = px;
            }
        }
    }

    /*
     * player_circle: FILLED circle via a per-scanline span, ported from the
     * software fallback in display_service_circle (scanline span per row from
     * the circle equation, no per-pixel sqrt, clipped to the panel). Integer
     * rasterisation only — never a canvas arc, which would anti-alias and look
     * different from the device.
     */
    circle(cx, cy, r, rgba) {
        cx |= 0;
        cy |= 0;
        r |= 0;
        if (r <= 0) {
            return;
        }
        /*
         * Bound the work before any squaring or looping: r2 = r*r loses
         * integer exactness past 2^53 and the row loop below is 2r+1 rows,
         * so one bad integer (e.g. r = 1000000) hangs the tab. Clamp first
         * (4096^2 is exactly representable, and any radius that large
         * covers the 240px panel identically for centres near the panel),
         * then pre-clip the row range to the panel so the loop runs at
         * most `height` iterations no matter the input.
         */
        const MAX_CIRCLE_R = 4096;
        if (r > MAX_CIRCLE_R) {
            r = MAX_CIRCLE_R;
        }
        const px = rgba8888ToRgb565(rgba);
        const r2 = r * r;
        const top = cy - r < 0 ? 0 : cy - r;
        const bottom = cy + r >= this.height ? this.height - 1 : cy + r;
        for (let row = top; row <= bottom; row++) {
            const dy = row - cy;
            /*
             * Exact integer half-span from the circle equation (same spans
             * the old per-row while loop produced): float sqrt seeds it,
             * then at most a step or two of correction settles float error.
             */
            let half = Math.floor(Math.sqrt(r2 - dy * dy));
            if (!(half >= 0)) {
                half = 0;
            }
            while ((half + 1) * (half + 1) + dy * dy <= r2) {
                half++;
            }
            while (half * half + dy * dy > r2) {
                half--;
            }
            let left = cx - half;
            let right = cx + half;
            if (left < 0) {
                left = 0;
            }
            if (right >= this.width) {
                right = this.width - 1;
            }
            const base = row * this.width;
            for (let col = left; col <= right; col++) {
                this.pixels[base + col] = px;
            }
        }
    }

    /** Read one RGB565 pixel (tests / debugging). */
    at(x, y) {
        return this.pixels[y * this.width + x];
    }

    /*
     * player_blit: nearest-neighbour scale of `img` into the destination
     * rect, ported from kdp_images_blit in src/kdp_images.c (same source
     * row/column equations, same destination clipping, same per-channel
     * blend). `img` is { width, height, pixels: Uint16Array, alpha:
     * Uint8Array|null } — the host builds it from a copied resource payload
     * (rgb565, or rgb565 followed by an 8-bit alpha plane), so by the time
     * pixels arrive here the payload-length validation is already done and
     * the indexing below is bounds-safe, exactly as on the device.
     *
     * Fully offscreen or empty rects draw nothing; alpha 0 draws nothing.
     * An rgb565a plane multiplies per pixel (effective = plane*alpha/255):
     * 0 skips, 255 replaces, anything else blends — same as the device.
     */
    blit_image(x, y, w, h, img, alpha) {
        x |= 0;
        y |= 0;
        w |= 0;
        h |= 0;
        alpha |= 0;
        if (w <= 0 || h <= 0) {
            return;
        }
        if (img === null || img === undefined || img.pixels === undefined) {
            return;
        }
        const srcW = img.width | 0;
        const srcH = img.height | 0;
        if (srcW <= 0 || srcH <= 0) {
            return;
        }
        if (alpha <= 0) {
            return;
        }
        if (alpha > 255) {
            alpha = 255;
        }
        const left = x < 0 ? 0 : x;
        const top = y < 0 ? 0 : y;
        const right = x + w > this.width ? this.width : x + w;
        const bottom = y + h > this.height ? this.height : y + h;
        if (left >= right || top >= bottom) {
            return;
        }
        const hasPlane = img.alpha !== null && img.alpha !== undefined;
        for (let row = top; row < bottom; row++) {
            /* Nearest-neighbour source row for this destination row. */
            const sy = (((row - y) * srcH) / h) | 0;
            if (sy < 0 || sy >= srcH) {
                continue;
            }
            const sRow = sy * srcW;
            const dRow = row * this.width;
            for (let col = left; col < right; col++) {
                const sx = (((col - x) * srcW) / w) | 0;
                if (sx < 0 || sx >= srcW) {
                    continue;
                }
                const index = sRow + sx;
                const srcPixel = img.pixels[index];
                const dstIndex = dRow + col;
                if (hasPlane) {
                    const effective = ((img.alpha[index] * alpha) / 255) | 0;
                    if (effective <= 0) {
                        continue;
                    }
                    if (effective >= 255) {
                        this.pixels[dstIndex] = srcPixel;
                        continue;
                    }
                    this.pixels[dstIndex] = blendRgb565(srcPixel, this.pixels[dstIndex], effective);
                    continue;
                }
                if (alpha >= 255) {
                    this.pixels[dstIndex] = srcPixel;
                    continue;
                }
                this.pixels[dstIndex] = blendRgb565(srcPixel, this.pixels[dstIndex], alpha);
            }
        }
    }

    /*
     * Expand the frame into RGBA bytes. dest must be a Uint8ClampedArray of
     * width*height*4; the caller reuses one allocation across frames.
     */
    blitToRgba8888(dest) {
        for (let i = 0; i < this.pixels.length; i++) {
            const px = this.pixels[i];
            const r5 = (px >> 11) & 0x1f;
            const g6 = (px >> 5) & 0x3f;
            const b5 = px & 0x1f;
            const o = i * 4;
            dest[o] = (r5 << 3) | (r5 >> 2);
            dest[o + 1] = (g6 << 2) | (g6 >> 4);
            dest[o + 2] = (b5 << 3) | (b5 >> 2);
            dest[o + 3] = 255;
        }
        return dest;
    }
}
