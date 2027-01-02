// SPDX-License-Identifier: BSD-2-Clause-Patent
// Minimal QcomCameraDarwin.h interface for ShengVirtualUvc.cpp bridged to IcelandCameraHw.c.
#pragma once
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

struct QcomCameraInfo {
    uint32_t rear_probed;
    uint32_t front_probed;
};

int qcom_camera_probe(void);
void qcom_camera_get_info(struct QcomCameraInfo *info);
int qcom_camera_start(uint32_t cam_idx);
void qcom_camera_stop(uint32_t cam_idx);
int qcom_camera_grab_yuy2(uint32_t cam_idx, uint8_t *dst, uint32_t dst_w, uint32_t dst_h,
                          uint32_t *last_seq, uint32_t timeout_ms);

#ifdef __cplusplus
}
#endif
