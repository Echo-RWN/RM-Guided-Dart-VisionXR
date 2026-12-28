#ifndef RP_RTSP_H
#define RP_RTSP_H

#include <stdint.h>

#include "rp_config.h"

typedef struct {
	uint8_t nal_type;
	uint8_t frame_end;
	uint16_t reserved;
	uint64_t pts_ms;
	const uint8_t *data;
	uint32_t len;
	const uint8_t *meta_json;
	uint32_t meta_len;
} RPH264Nal;

int rp_rtsp_init(const RPConfig *cfg);
int rp_rtsp_push_h264(const RPH264Nal *nal);
void rp_rtsp_poll(void);
void rp_rtsp_deinit(void);

#endif
