#pragma once

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef void (*preview_publish_fn)(const uint8_t *data, uint32_t len,
                                   uint8_t nal_type, uint8_t frame_end,
                                   uint64_t pts_ms,
                                   const uint8_t *meta_json, uint32_t meta_len,
                                   void *ctx);

void preview_bridge_set_publisher(preview_publish_fn fn, void *ctx);
void preview_bridge_set_metadata(const uint8_t *json, uint32_t len);
void preview_bridge_poll(void);
void preview_bridge_publish_h264(const uint8_t *data, uint32_t len,
                                 uint8_t nal_type, uint8_t frame_end,
                                 uint64_t pts_ms);

#ifdef __cplusplus
}
#endif
