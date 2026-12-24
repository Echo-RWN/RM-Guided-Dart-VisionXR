#include "preview_bridge.h"

static preview_publish_fn g_publish = 0;
static void *g_ctx = 0;

void preview_bridge_set_publisher(preview_publish_fn fn, void *ctx)
{
	g_publish = fn;
	g_ctx = ctx;
}

void preview_bridge_poll(void)
{
	/* XRobot RTSP module owns its own polling thread. */
}

void preview_bridge_publish_h264(const uint8_t *data, uint32_t len,
                                 uint8_t nal_type, uint8_t frame_end,
                                 uint64_t pts_ms)
{
	if (g_publish)
		g_publish(data, len, nal_type, frame_end, pts_ms, g_ctx);
}
