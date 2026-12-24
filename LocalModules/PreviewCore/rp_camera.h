#ifndef RP_CAMERA_H
#define RP_CAMERA_H

#include "rp_config.h"

int rp_camera_init(const RPConfig *cfg);
int rp_camera_apply_runtime_isp(const RPConfig *cfg);
void rp_camera_deinit(void);

#endif
