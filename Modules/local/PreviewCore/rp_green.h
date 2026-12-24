#ifndef RP_GREEN_H
#define RP_GREEN_H

#include "cvi_vpss.h"

typedef struct {
  int found;
  float cx;
  float cy;
  float dx;
  float dy;
  uint32_t area;
  uint32_t raw_components;
  uint32_t clusters;
  float score;
  uint32_t detect_us;
  uint32_t convert_us;
  uint32_t close_us;
  uint32_t label_us;
  uint32_t frame_index;
  uint32_t bbox_x;
  uint32_t bbox_y;
  uint32_t bbox_w;
  uint32_t bbox_h;
} RPGreenResult;

int rp_green_detect(const VIDEO_FRAME_INFO_S *frame, RPGreenResult *out,
                    int draw_overlay);
void rp_green_reset(void);

#endif
