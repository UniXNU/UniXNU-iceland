// SPDX-License-Identifier: BSD-2-Clause-Patent
// Bridges IcelandCameraHw.c (SM8850P SC820CS 1632x1224 MIPI RAW10 BGGR) into ShengVirtualUvc.cpp
// (pure-kernel USB 2.0 UVC 1.1 1280x960 (4:3) YUY2 camera matched by macOS UVCAssistant).
#include <IOKit/IOLib.h>
#include <kern/thread.h>
#include <pexpert/pexpert.h>
#include <stdint.h>
#include <string.h>
#include "QcomCameraDarwin.h"

extern "C" {
int iceland_camera_start(void);
void iceland_camera_stop(void);
int iceland_camera_wait(uint32_t last_seq, uint32_t timeout_ms, uint64_t out[8]);
void iceland_camera_info(uint64_t out[8]);
const uint8_t *iceland_camera_buf_ptr(uint32_t idx);
void sheng_uvc_start(void);
}

namespace {

constexpr uint32_t kBlack8 = 16u; // CAM_BLACK (64) >> 2
uint32_t gAwbR = 320u;            // 8.8 fixed-point
uint32_t gAwbB = 360u;

// Precomputed sRGB gamma LUT (linear 0..255 -> sRGB 0..255).
static constexpr uint8_t kSrgbLut[256] = {
      0,  13,  22,  28,  34,  38,  42,  46,  50,  53,  56,  59,  61,  64,  66,  69,
     71,  73,  75,  77,  79,  81,  83,  85,  86,  88,  90,  92,  93,  95,  96,  98,
     99, 101, 102, 104, 105, 106, 108, 109, 110, 112, 113, 114, 115, 117, 118, 119,
    120, 121, 122, 124, 125, 126, 127, 128, 129, 130, 131, 132, 133, 134, 135, 136,
    137, 138, 139, 140, 141, 142, 143, 144, 145, 146, 147, 148, 148, 149, 150, 151,
    152, 153, 154, 155, 155, 156, 157, 158, 159, 159, 160, 161, 162, 163, 163, 164,
    165, 166, 167, 167, 168, 169, 170, 170, 171, 172, 173, 173, 174, 175, 175, 176,
    177, 178, 178, 179, 180, 180, 181, 182, 182, 183, 184, 185, 185, 186, 187, 187,
    188, 189, 189, 190, 190, 191, 192, 192, 193, 194, 194, 195, 196, 196, 197, 197,
    198, 199, 199, 200, 200, 201, 202, 202, 203, 203, 204, 205, 205, 206, 206, 207,
    208, 208, 209, 209, 210, 210, 211, 212, 212, 213, 213, 214, 214, 215, 215, 216,
    216, 217, 218, 218, 219, 219, 220, 220, 221, 221, 222, 222, 223, 223, 224, 224,
    225, 226, 226, 227, 227, 228, 228, 229, 229, 230, 230, 231, 231, 232, 232, 233,
    233, 234, 234, 235, 235, 236, 236, 237, 237, 238, 238, 238, 239, 239, 240, 240,
    241, 241, 242, 242, 243, 243, 244, 244, 245, 245, 246, 246, 246, 247, 247, 248,
    248, 249, 249, 250, 250, 251, 251, 251, 252, 252, 253, 253, 254, 254, 255, 255
};

static inline uint8_t clamp8(int v)
{
    return v < 0 ? 0 : (v > 255 ? 255 : static_cast<uint8_t>(v));
}

// Read 8-bit MSB of one pixel from MIPI RAW10 (4 pixels in 5 bytes: 4 MSBs + 1 LSB pack byte).
static inline uint32_t raw10Msb(const uint8_t *row, uint32_t x)
{
    return row[(x >> 2) * 5u + (x & 3u)];
}

// Full-resolution 3x3 bilinear BGGR Bayer demosaic at sensor coordinate (sx, sy),
// where 1 <= sx <= camW - 2 and 1 <= sy <= camH - 2.
static inline void sampleBggrFull(const uint8_t *rowPrev, const uint8_t *rowCur, const uint8_t *rowNext,
                                  uint32_t sx, uint32_t sy, uint32_t rg, uint32_t bg, const uint8_t *lut,
                                  uint8_t &rOut, uint8_t &gOut, uint8_t &bOut,
                                  bool accumAwb, uint64_t &rSum, uint64_t &gSum, uint64_t &bSum)
{
    uint32_t r, g, b;
    const uint32_t phase = ((sy & 1u) << 1) | (sx & 1u);
    if (phase == 0u) {
        // B pixel
        b = raw10Msb(rowCur, sx);
        g = (raw10Msb(rowCur, sx - 1u) + raw10Msb(rowCur, sx + 1u) +
             raw10Msb(rowPrev, sx)     + raw10Msb(rowNext, sx)) >> 2;
        r = (raw10Msb(rowPrev, sx - 1u) + raw10Msb(rowPrev, sx + 1u) +
             raw10Msb(rowNext, sx - 1u) + raw10Msb(rowNext, sx + 1u)) >> 2;
    } else if (phase == 1u) {
        // Gb pixel (B left/right, R up/down)
        g = raw10Msb(rowCur, sx);
        b = (raw10Msb(rowCur, sx - 1u) + raw10Msb(rowCur, sx + 1u)) >> 1;
        r = (raw10Msb(rowPrev, sx)     + raw10Msb(rowNext, sx)) >> 1;
    } else if (phase == 2u) {
        // Gr pixel (R left/right, B up/down)
        g = raw10Msb(rowCur, sx);
        r = (raw10Msb(rowCur, sx - 1u) + raw10Msb(rowCur, sx + 1u)) >> 1;
        b = (raw10Msb(rowPrev, sx)     + raw10Msb(rowNext, sx)) >> 1;
    } else {
        // R pixel
        r = raw10Msb(rowCur, sx);
        g = (raw10Msb(rowCur, sx - 1u) + raw10Msb(rowCur, sx + 1u) +
             raw10Msb(rowPrev, sx)     + raw10Msb(rowNext, sx)) >> 2;
        b = (raw10Msb(rowPrev, sx - 1u) + raw10Msb(rowPrev, sx + 1u) +
             raw10Msb(rowNext, sx - 1u) + raw10Msb(rowNext, sx + 1u)) >> 2;
    }

    b = b > kBlack8 ? b - kBlack8 : 0u;
    g = g > kBlack8 ? g - kBlack8 : 0u;
    r = r > kBlack8 ? r - kBlack8 : 0u;
    if (accumAwb) {
        rSum += r;
        gSum += g;
        bSum += b;
    }
    uint32_t rs = (r * rg) >> 8;
    uint32_t bs = (b * bg) >> 8;
    if (rs > 255u) rs = 255u;
    if (g > 255u) g = 255u;
    if (bs > 255u) bs = 255u;
    rOut = lut[rs];
    gOut = lut[g];
    bOut = lut[bs];
}

static void uvcStartWorker(void *, wait_result_t)
{
    // Wait for USB host family and IcelandCamera service to settle before attaching virtual UVC.
    IOSleep(4500);
    sheng_uvc_start();
    thread_terminate(current_thread());
}

} // namespace

extern "C" {

int qcom_camera_probe(void)
{
    return 0;
}

void qcom_camera_get_info(struct QcomCameraInfo *info)
{
    if (!info) return;
    info->rear_probed = 0u;
    info->front_probed = 1u;
}

int qcom_camera_start(uint32_t /*cam_idx*/)
{
    return iceland_camera_start() == 0 ? 0 : -1;
}

void qcom_camera_stop(uint32_t /*cam_idx*/)
{
    iceland_camera_stop();
}

int qcom_camera_grab_yuy2(uint32_t /*cam_idx*/, uint8_t *dst, uint32_t dst_w, uint32_t dst_h,
                          uint32_t *last_seq, uint32_t timeout_ms)
{
    if (!dst || !dst_w || !dst_h || (dst_w & 1u)) return -1;
    uint64_t out[8] = {};
    const uint32_t prev = last_seq ? *last_seq : 0u;
    const int rc = iceland_camera_wait(prev, timeout_ms, out);
    if (rc != 0) return -1;
    if (last_seq) *last_seq = static_cast<uint32_t>(out[0]);

    const uint32_t bufIdx = static_cast<uint32_t>(out[1]);
    const uint32_t camW = static_cast<uint32_t>(out[2]);
    const uint32_t camH = static_cast<uint32_t>(out[3]);
    const uint32_t stride = static_cast<uint32_t>(out[4]);
    const uint8_t *frame = iceland_camera_buf_ptr(bufIdx);
    const uint8_t *lut = kSrgbLut;
    if (!frame || camW < 4u || camH < 4u || stride < (camW * 5u) / 4u) return -1;

    // Full-resolution sensor grid: 1632x1224 (4:3). Aspect-match center-crop (zero crop at 1280x960)
    // and downsample with 3x3 bilinear Bayer demosaic.
    const uint32_t cropH = (camW * dst_h) / dst_w <= camH ? (camW * dst_h) / dst_w : camH;
    const uint32_t yOff = (camH - cropH) >> 1;
    const uint32_t maxSx = camW - 2u;
    const uint32_t maxSy = camH - 2u;

    const uint32_t rg = gAwbR;
    const uint32_t bg = gAwbB;
    uint64_t rSum = 0, gSum = 0, bSum = 0;

    for (uint32_t dy = 0; dy < dst_h; ++dy) {
        uint32_t sy = yOff + (dy * cropH) / dst_h;
        if (sy < 1u) sy = 1u;
        else if (sy > maxSy) sy = maxSy;
        const uint8_t *rowPrev = frame + static_cast<uint64_t>(sy - 1u) * stride;
        const uint8_t *rowCur  = rowPrev + stride;
        const uint8_t *rowNext = rowCur + stride;
        uint8_t *rowOut = dst + static_cast<uint64_t>(dy) * dst_w * 2u;
        const bool awbRow = (dy & 3u) == 0u;
        for (uint32_t dx = 0; dx < dst_w; dx += 2u) {
            uint32_t sx0 = (dx * camW) / dst_w;
            uint32_t sx1 = ((dx + 1u) * camW) / dst_w;
            if (sx0 < 1u) sx0 = 1u; else if (sx0 > maxSx) sx0 = maxSx;
            if (sx1 < 1u) sx1 = 1u; else if (sx1 > maxSx) sx1 = maxSx;
            uint8_t r0, g0, b0, r1, g1, b1;
            const bool awbPx = awbRow && ((dx & 3u) == 0u);
            sampleBggrFull(rowPrev, rowCur, rowNext, sx0, sy, rg, bg, lut, r0, g0, b0, awbPx, rSum, gSum, bSum);
            sampleBggrFull(rowPrev, rowCur, rowNext, sx1, sy, rg, bg, lut, r1, g1, b1, false, rSum, gSum, bSum);

            // BT.601 studio-range RGB -> YUY2
            const int y0 = ((66 * r0 + 129 * g0 + 25 * b0 + 128) >> 8) + 16;
            const int y1 = ((66 * r1 + 129 * g1 + 25 * b1 + 128) >> 8) + 16;
            const int rm = (static_cast<int>(r0) + r1) >> 1;
            const int gm = (static_cast<int>(g0) + g1) >> 1;
            const int bm = (static_cast<int>(b0) + b1) >> 1;
            const int u  = ((-38 * rm - 74 * gm + 112 * bm + 128) >> 8) + 128;
            const int v  = ((112 * rm - 94 * gm - 18 * bm + 128) >> 8) + 128;

            rowOut[dx * 2u + 0u] = clamp8(y0);
            rowOut[dx * 2u + 1u] = clamp8(u);
            rowOut[dx * 2u + 2u] = clamp8(y1);
            rowOut[dx * 2u + 3u] = clamp8(v);
        }
    }

    if (rSum && gSum && bSum) {
        uint64_t tr = (gSum * 256ull) / rSum;
        uint64_t tb = (gSum * 256ull) / bSum;
        if (tr < 256ull) tr = 256ull; else if (tr > 1024ull) tr = 1024ull;
        if (tb < 256ull) tb = 256ull; else if (tb > 1024ull) tb = 1024ull;
        gAwbR = (gAwbR * 3u + static_cast<uint32_t>(tr)) >> 2;
        gAwbB = (gAwbB * 3u + static_cast<uint32_t>(tb)) >> 2;
    }
    return 0;
}

void iceland_camera_uvc_probe(void)
{
    unsigned cam = 1;
    PE_parse_boot_argn("cam", &cam, sizeof(cam));
    if (!cam) return;
    thread_t thread = nullptr;
    if (kernel_thread_start(uvcStartWorker, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
}

} // extern "C"
