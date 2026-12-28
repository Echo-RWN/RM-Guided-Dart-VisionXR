#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

int rtsp_bridge_init(uint16_t port, uint32_t fps);
void rtsp_bridge_push(const uint8_t *data, uint32_t len, uint8_t nal_type,
                      uint8_t frame_end, uint64_t pts_ms,
                      const uint8_t *meta_json, uint32_t meta_len);
void rtsp_bridge_poll(void);
void rtsp_bridge_deinit(void);

#ifdef __cplusplus
}
#endif
