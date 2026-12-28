#include "preview_bridge.h"

#include <string.h>

#define PREVIEW_META_MAX 512

static preview_publish_fn g_publish = 0;
static void *g_ctx = 0;
static uint8_t g_meta[PREVIEW_META_MAX];
static uint32_t g_meta_len = 0;

void preview_bridge_set_publisher(preview_publish_fn fn, void *ctx)
{
	g_publish = fn;
	g_ctx = ctx;
}

void preview_bridge_set_metadata(const uint8_t *json, uint32_t len)
{
	if (!json || len == 0 || len > PREVIEW_META_MAX) {
		g_meta_len = 0;
		return;
	}
	memcpy(g_meta, json, len);
	g_meta_len = len;
}

void preview_bridge_poll(void)
{
	/* XRobot RTSP module owns its own polling thread. */
}

void preview_bridge_publish_h264(const uint8_t *data, uint32_t len,
                                 uint8_t nal_type, uint8_t frame_end,
                                 uint64_t pts_ms)
{
	if (!g_publish)
		return;
	/* Attach the latest metadata only on the final NAL of an access unit;
	 * the metadata is captured once per frame and stays aligned with the AU. */
	const uint8_t *meta = (frame_end && g_meta_len > 0) ? g_meta : 0;
	uint32_t meta_len = (frame_end && g_meta_len > 0) ? g_meta_len : 0;
	g_publish(data, len, nal_type, frame_end, pts_ms, meta, meta_len, g_ctx);
}
