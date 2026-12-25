// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
// Original SwapSetLayer sets the update bit and clears the disable bit for
// a nonnull surface; a null surface sets both. SwapSetBackgroundColor sets
// bit 31 in both masks and writes opaque RGB. These are masks, not counts.
// This backend only copies one complete premultiplied BGRA layer over black.
// Other layers, unknown bits and nonblack backgrounds require composition.
static inline int native_legacy_single_layer_state(uint32_t updated,
    uint32_t disabled, uint32_t background) {
    const uint32_t known = 0x8000000fU;
    if (((updated | disabled) & ~known) || (disabled & ~updated) ||
        (updated & ~disabled) != 1U) return 0;
    if (updated & 0x80000000U)
        return (disabled & 0x80000000U) && background == 0xff000000U;
    return background == 0;
}

// A swap that disables every updated layer over the black background asks the
// display to show nothing. It carries no surface; presenting it is a solid fill,
// not composition. Bit 31 is the background pseudo-layer, as above.
static inline int native_legacy_blank_state(uint32_t updated,
    uint32_t disabled, uint32_t background) {
    const uint32_t known = 0x8000000fU;
    if (((updated | disabled) & ~known) || !updated || updated != disabled) return 0;
    if (updated & 0x80000000U) return background == 0xff000000U;
    return background == 0;
}

// IOSurface rows and allocation have independent alignment. Copy visible
// pixels only, after bounding every row in the real memory descriptor.
// bpp is 4 for 32-bit BGRA/'&BGA' and 8 for 64-bit half-float 'RGhA'.
static inline int native_legacy_surface_bounds_bpp(uint32_t width, uint32_t height,
    uint32_t bpp, uint64_t stride, uint64_t allocation, uint64_t descriptorBytes) {
    if (!width || !height || width>16384 || height>16384 || (bpp!=4 && bpp!=8) ||
        stride<(uint64_t)width*bpp || stride>UINT64_MAX/height) return 0;
    return allocation>=stride*height && descriptorBytes>=allocation;
}
static inline int native_legacy_surface_bounds(uint32_t width,uint32_t height,
    uint64_t stride,uint64_t allocation,uint64_t descriptorBytes) {
    return native_legacy_surface_bounds_bpp(width,height,4,stride,allocation,descriptorBytes);
}
// Validate a non-empty {x, y, w, h} rectangle inside (boundW, boundH) without
// 32-bit addition overflow (e.g., negative signed coordinates wrapped to u32).
static inline int native_legacy_rect_in_bounds(const uint32_t rect[4],
    uint64_t boundW, uint64_t boundH) {
    if (!rect || !rect[2] || !rect[3] || boundW>16384 || boundH>16384 ||
        rect[0]>16384 || rect[1]>16384 || rect[2]>16384 || rect[3]>16384) return 0;
    return (uint64_t)rect[0]+rect[2]<=boundW && (uint64_t)rect[1]+rect[3]<=boundH;
}
static inline int native_legacy_is_full_rect(const uint32_t rect[4],
    uint32_t width, uint32_t height) {
    return rect && rect[0]==0 && rect[1]==0 && rect[2]==width && rect[3]==height;
}

// The GOP destination is device memory: use aligned scalar pixel stores,
// never a general memcpy that may issue unaligned or wider device accesses.
// The source is normal mapped IOSurface memory and may have padded rows.
static inline int native_legacy_copy_layout(volatile void *destination,
    uint64_t destinationBytes, uint64_t destinationStride, const void *source,
    uint64_t sourceBytes, uint64_t sourceStride, uint32_t width, uint32_t height) {
    uintptr_t dst=(uintptr_t)destination, src=(uintptr_t)source;
    if (!dst || !src || (dst&3) || (destinationStride&3) ||
        !native_legacy_surface_bounds(width,height,destinationStride,destinationBytes,destinationBytes) ||
        !native_legacy_surface_bounds(width,height,sourceStride,sourceBytes,sourceBytes) ||
        destinationBytes>UINTPTR_MAX || sourceBytes>UINTPTR_MAX ||
        dst>UINTPTR_MAX-destinationBytes || src>UINTPTR_MAX-sourceBytes) return 0;
    return 1;
}
static inline int native_legacy_fill_pixels(volatile void *destination,
    uint64_t destinationBytes, uint64_t destinationStride,
    uint32_t width, uint32_t height, uint32_t value) {
    uintptr_t dst=(uintptr_t)destination;
    if (!dst || (dst&3) || (destinationStride&3) ||
        !native_legacy_surface_bounds(width,height,destinationStride,destinationBytes,destinationBytes) ||
        destinationBytes>UINTPTR_MAX || dst>UINTPTR_MAX-destinationBytes) return 0;
    for (uint32_t row=0;row<height;++row) {
        volatile uint32_t *out=(volatile uint32_t *)(dst+row*destinationStride);
        for (uint32_t column=0;column<width;++column)out[column]=value;
    }
    return 1;
}
// Observation only: count pixels whose color channels are not all zero and their bounding box, so
// hardware photographs can tell an empty compositor frame from a display-path loss. out = count, minx,
// miny, maxx, maxy (min fields are UINT64_MAX and max fields 0 when every pixel is black).
static inline int native_legacy_frame_scan(const void *source, uint64_t sourceBytes,
    uint64_t sourceStride, uint32_t width, uint32_t height, uint64_t out[5]) {
    out[0]=0;out[1]=UINT64_MAX;out[2]=UINT64_MAX;out[3]=0;out[4]=0;
    uintptr_t src=(uintptr_t)source;
    if (!src || !native_legacy_surface_bounds(width,height,sourceStride,sourceBytes,sourceBytes) ||
        sourceBytes>UINTPTR_MAX || src>UINTPTR_MAX-sourceBytes) return 0;
    for (uint32_t row=0;row<height;++row) {
        const unsigned char *in=(const unsigned char *)(src+row*sourceStride);
        for (uint32_t column=0;column<width;++column) {
            const unsigned char *pixel=in+(uint64_t)column*4;
            if (pixel[0]|pixel[1]|pixel[2]) {
                ++out[0];
                if (column<out[1]) out[1]=column;
                if (row<out[2]) out[2]=row;
                if (column>out[3]) out[3]=column;
                if (row>out[4]) out[4]=row;
            }
        }
    }
    return 1;
}
// Observation only: first-fit table of the first four distinct pixel values (with alpha) and their
// counts; every further distinct value is counted in *other.
static inline int native_legacy_frame_colors(const void *source, uint64_t sourceBytes,
    uint64_t sourceStride, uint32_t width, uint32_t height,
    uint32_t colors[4], uint64_t counts[4], uint64_t *other) {
    for (unsigned i=0;i<4;++i){colors[i]=0;counts[i]=0;}
    *other=0;
    uintptr_t src=(uintptr_t)source;
    if (!src || !native_legacy_surface_bounds(width,height,sourceStride,sourceBytes,sourceBytes) ||
        sourceBytes>UINTPTR_MAX || src>UINTPTR_MAX-sourceBytes) return 0;
    unsigned used=0;
    for (uint32_t row=0;row<height;++row) {
        const unsigned char *in=(const unsigned char *)(src+row*sourceStride);
        for (uint32_t column=0;column<width;++column) {
            const unsigned char *pixel=in+(uint64_t)column*4;
            uint32_t value=(uint32_t)pixel[0] | ((uint32_t)pixel[1]<<8) | ((uint32_t)pixel[2]<<16) | ((uint32_t)pixel[3]<<24);
            unsigned i=0;
            while (i<used && colors[i]!=value) ++i;
            if (i<used) ++counts[i];
            else if (used<4) {colors[used]=value;counts[used]=1;++used;}
            else ++*other;
        }
    }
    return 1;
}
static inline int native_legacy_copy_pixels(volatile void *destination,
    uint64_t destinationBytes, uint64_t destinationStride, const void *source,
    uint64_t sourceBytes, uint64_t sourceStride, uint32_t width, uint32_t height) {
    if (!native_legacy_copy_layout(destination,destinationBytes,destinationStride,
        source,sourceBytes,sourceStride,width,height)) return 0;
    uintptr_t dst=(uintptr_t)destination, src=(uintptr_t)source;
    // Source and destination are both BGRA8888 little-endian words, so the pixels move unchanged. Use aligned 64-bit
    // device stores batched in 64-byte bursts (eight uint64_t stores, 16 pixels) so ARM64 write-combining buffers fill
    // full cachelines without interleaving other accesses; 8-byte and 4-byte tails finish the row.
    // The destination base and stride are 8-byte aligned in practice (checked here); otherwise 32-bit stores remain.
    int wide=!(dst&7) && !(destinationStride&7);
    for (uint32_t row=0;row<height;++row) {
        volatile uint32_t *out=(volatile uint32_t *)(dst+row*destinationStride);
        const unsigned char *in=(const unsigned char *)(src+row*sourceStride);
        uint32_t column=0;
        if (wide) {
            volatile uint64_t *out64=(volatile uint64_t *)out;
            for (;column+16<=width;column+=16) {
                const unsigned char *p=in+(uint64_t)column*4;
                uint64_t v0,v1,v2,v3,v4,v5,v6,v7;
                __builtin_memcpy(&v0,p,8);__builtin_memcpy(&v1,p+8,8);
                __builtin_memcpy(&v2,p+16,8);__builtin_memcpy(&v3,p+24,8);
                __builtin_memcpy(&v4,p+32,8);__builtin_memcpy(&v5,p+40,8);
                __builtin_memcpy(&v6,p+48,8);__builtin_memcpy(&v7,p+56,8);
                volatile uint64_t *q=out64+(column>>1);
                q[0]=v0;q[1]=v1;q[2]=v2;q[3]=v3;
                q[4]=v4;q[5]=v5;q[6]=v6;q[7]=v7;
            }
            for (;column+2<=width;column+=2) {
                uint64_t v;
                __builtin_memcpy(&v,in+(uint64_t)column*4,8);
                out64[column>>1]=v;
            }
        }
        for (;column<width;++column) {
            uint32_t value;
            __builtin_memcpy(&value,in+(uint64_t)column*4,4);
            out[column]=value;
        }
    }
    return 1;
}

// Differential copy for the slow scanout memory: only 64-byte blocks that differ from the previous frame (kept in an ordinary
// cached shadow buffer, rows packed at width*4) are stored to the device mapping. The shadow must start from a full copy
// (valid=0 copies everything without reading the cold shadow). Dirty blocks issue all eight 64-bit stores back-to-back
// before updating the shadow so write-combining buffers emit full 64-byte bursts. Returns the number of bytes stored,
// or UINT64_MAX when the geometry needs the plain copy.
static inline uint64_t native_legacy_copy_diff(volatile void *destination,
    uint64_t destinationBytes, uint64_t destinationStride, const void *source,
    uint64_t sourceBytes, uint64_t sourceStride, uint32_t width, uint32_t height,
    void *shadow, int valid) {
    if (!native_legacy_copy_layout(destination,destinationBytes,destinationStride,
        source,sourceBytes,sourceStride,width,height)) return UINT64_MAX;
    uintptr_t dst=(uintptr_t)destination, src=(uintptr_t)source;
    if (!shadow || ((uintptr_t)shadow&7) || (dst&7) || (destinationStride&7) || (width&1)) return UINT64_MAX;
    uint64_t stored=0;
    const uint32_t words=width/2;
    for (uint32_t row=0;row<height;++row) {
        volatile uint64_t *out=(volatile uint64_t *)(dst+row*destinationStride);
        const unsigned char *in=(const unsigned char *)(src+row*sourceStride);
        uint64_t *old=(uint64_t *)((unsigned char *)shadow+(uint64_t)row*width*4);
        uint32_t w=0;
        for (;w+8<=words;w+=8) {
            const unsigned char *p=in+(uint64_t)w*8;
            uint64_t v0,v1,v2,v3,v4,v5,v6,v7;
            __builtin_memcpy(&v0,p,8);__builtin_memcpy(&v1,p+8,8);
            __builtin_memcpy(&v2,p+16,8);__builtin_memcpy(&v3,p+24,8);
            __builtin_memcpy(&v4,p+32,8);__builtin_memcpy(&v5,p+40,8);
            __builtin_memcpy(&v6,p+48,8);__builtin_memcpy(&v7,p+56,8);
            if (valid && !((v0^old[w])|(v1^old[w+1])|(v2^old[w+2])|(v3^old[w+3])|
                           (v4^old[w+4])|(v5^old[w+5])|(v6^old[w+6])|(v7^old[w+7]))) continue;
            volatile uint64_t *q=out+w;
            q[0]=v0;q[1]=v1;q[2]=v2;q[3]=v3;
            q[4]=v4;q[5]=v5;q[6]=v6;q[7]=v7;
            old[w]=v0;old[w+1]=v1;old[w+2]=v2;old[w+3]=v3;
            old[w+4]=v4;old[w+5]=v5;old[w+6]=v6;old[w+7]=v7;
            stored+=64;
        }
        for (;w<words;++w) {
            uint64_t v;
            __builtin_memcpy(&v,in+(uint64_t)w*8,8);
            if (valid && v==old[w]) continue;
            out[w]=v;old[w]=v;stored+=8;
        }
    }
    return stored;
}

// Validate buffers and rectangles for scaled/cropped/letterboxed single-layer
// blits into 32-bit aligned device scanout memory.
static inline int native_legacy_scaled_layout(volatile void *destination,
    uint64_t destinationBytes, uint64_t destinationStride,
    uint32_t displayW, uint32_t displayH,
    const void *source, uint64_t sourceBytes, uint64_t sourceStride,
    uint32_t sourceBpp, const uint32_t srcRect[4], const uint32_t dstRect[4]) {
    uintptr_t dst=(uintptr_t)destination, src=(uintptr_t)source;
    if (!dst || !src || (dst&3) || (destinationStride&3) ||
        !native_legacy_surface_bounds(displayW,displayH,destinationStride,destinationBytes,destinationBytes) ||
        !native_legacy_rect_in_bounds(dstRect,displayW,displayH) ||
        !native_legacy_rect_in_bounds(srcRect,16384,16384) ||
        !native_legacy_surface_bounds_bpp(srcRect[0]+srcRect[2],srcRect[1]+srcRect[3],
            sourceBpp,sourceStride,sourceBytes,sourceBytes) ||
        destinationBytes>UINTPTR_MAX || sourceBytes>UINTPTR_MAX ||
        dst>UINTPTR_MAX-destinationBytes || src>UINTPTR_MAX-sourceBytes) return 0;
    return 1;
}

// Clear letterbox/pillarbox margins outside dstRect with strictly 32-bit aligned
// device stores, touching each margin pixel once and leaving dstRect untouched.
static inline void native_legacy_clear_margins(uintptr_t dst,
    uint64_t destinationStride, uint32_t displayW, uint32_t displayH,
    const uint32_t dstRect[4], uint32_t fill) {
    const uint32_t dstX=dstRect[0], dstY=dstRect[1];
    const uint32_t dstEndX=dstX+dstRect[2], dstEndY=dstY+dstRect[3];
    for (uint32_t row=0;row<dstY;++row) {
        volatile uint32_t *out=(volatile uint32_t *)(dst+(uint64_t)row*destinationStride);
        for (uint32_t col=0;col<displayW;++col) out[col]=fill;
    }
    if (dstX || dstEndX<displayW) {
        for (uint32_t row=dstY;row<dstEndY;++row) {
            volatile uint32_t *out=(volatile uint32_t *)(dst+(uint64_t)row*destinationStride);
            for (uint32_t col=0;col<dstX;++col) out[col]=fill;
            for (uint32_t col=dstEndX;col<displayW;++col) out[col]=fill;
        }
    }
    for (uint32_t row=dstEndY;row<displayH;++row) {
        volatile uint32_t *out=(volatile uint32_t *)(dst+(uint64_t)row*destinationStride);
        for (uint32_t col=0;col<displayW;++col) out[col]=fill;
    }
}

// Scaled/letterboxed single-layer blit (srcRect -> dstRect) using center-sampled
// 32.32 fixed-point DDA and strictly 32-bit aligned scalar device stores.
// isHalf=0 copies 32-bit BGRA/'&BGA'; isHalf=1 converts 64-bit 'RGhA' via halfLut.
static inline int native_legacy_blit_scaled(volatile void *destination,
    uint64_t destinationBytes, uint64_t destinationStride,
    uint32_t displayW, uint32_t displayH,
    const void *source, uint64_t sourceBytes, uint64_t sourceStride,
    const uint32_t srcRect[4], const uint32_t dstRect[4],
    int isHalf, const uint8_t *halfLut, uint32_t background) {
    if ((isHalf && !halfLut) || !native_legacy_scaled_layout(destination,destinationBytes,
            destinationStride,displayW,displayH,source,sourceBytes,sourceStride,
            isHalf?8U:4U,srcRect,dstRect)) return 0;
    const uintptr_t dst=(uintptr_t)destination, src=(uintptr_t)source;
    native_legacy_clear_margins(dst,destinationStride,displayW,displayH,dstRect,background);
    const uint32_t srcX=srcRect[0], srcY=srcRect[1], srcW=srcRect[2], srcH=srcRect[3];
    const uint32_t dstX=dstRect[0], dstY=dstRect[1], dstW=dstRect[2], dstH=dstRect[3];
    const uint64_t stepX=((uint64_t)srcW<<32)/dstW;
    const uint64_t stepY=((uint64_t)srcH<<32)/dstH;
    const uint64_t baseX=((uint64_t)srcX<<32)+(stepX>>1);
    uint64_t accY=((uint64_t)srcY<<32)+(stepY>>1);
    for (uint32_t dy=0;dy<dstH;++dy,accY+=stepY) {
        const uint32_t sy=(uint32_t)(accY>>32);
        const unsigned char *in=(const unsigned char *)(src+(uint64_t)sy*sourceStride);
        volatile uint32_t *out=(volatile uint32_t *)(dst+(uint64_t)(dstY+dy)*destinationStride)+dstX;
        uint64_t accX=baseX;
        if (!isHalf) {
            for (uint32_t dx=0;dx<dstW;++dx,accX+=stepX) {
                const uint32_t sx=(uint32_t)(accX>>32);
                uint32_t value;
                __builtin_memcpy(&value,in+(uint64_t)sx*4,4);
                out[dx]=value;
            }
        } else {
            for (uint32_t dx=0;dx<dstW;++dx,accX+=stepX) {
                const uint32_t sx=(uint32_t)(accX>>32);
                uint64_t p;
                __builtin_memcpy(&p,in+(uint64_t)sx*8,8);
                const uint32_t r=(uint32_t)(p&0xffffU), g=(uint32_t)((p>>16)&0xffffU), b=(uint32_t)((p>>32)&0xffffU);
                const uint32_t rv=(r&0x8000U)?0U:(uint32_t)halfLut[r];
                const uint32_t gv=(g&0x8000U)?0U:(uint32_t)halfLut[g];
                const uint32_t bv=(b&0x8000U)?0U:(uint32_t)halfLut[b];
                out[dx]=0xff000000U|(rv<<16)|(gv<<8)|bv;
            }
        }
    }
    return 1;
}

static inline int native_legacy_blit_scaled_bgra(volatile void *destination,
    uint64_t destinationBytes, uint64_t destinationStride,
    uint32_t displayW, uint32_t displayH,
    const void *source, uint64_t sourceBytes, uint64_t sourceStride,
    const uint32_t srcRect[4], const uint32_t dstRect[4], uint32_t background) {
    return native_legacy_blit_scaled(destination,destinationBytes,destinationStride,
        displayW,displayH,source,sourceBytes,sourceStride,srcRect,dstRect,0,(const uint8_t *)0,background);
}

static inline int native_legacy_blit_scaled_half(volatile void *destination,
    uint64_t destinationBytes, uint64_t destinationStride,
    uint32_t displayW, uint32_t displayH,
    const void *source, uint64_t sourceBytes, uint64_t sourceStride,
    const uint32_t srcRect[4], const uint32_t dstRect[4],
    const uint8_t *halfLut, uint32_t background) {
    return native_legacy_blit_scaled(destination,destinationBytes,destinationStride,
        displayW,displayH,source,sourceBytes,sourceStride,srcRect,dstRect,1,halfLut,background);
}
