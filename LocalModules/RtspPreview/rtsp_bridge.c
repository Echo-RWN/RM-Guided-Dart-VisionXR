#include <pthread.h>
#include <string.h>

#include "rp_config.h"
#include "rp_rtsp.h"
#include "rtsp_bridge.h"

static RPConfig g_rtsp_cfg;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

int rtsp_bridge_init(uint16_t port, uint32_t fps)
{
	memset(&g_rtsp_cfg, 0, sizeof(g_rtsp_cfg));
	g_rtsp_cfg.rtsp_port = port;
	strncpy(g_rtsp_cfg.rtsp_path, "/live", sizeof(g_rtsp_cfg.rtsp_path) - 1);
	g_rtsp_cfg.fps = fps;
	pthread_mutex_lock(&g_lock);
	int ret = rp_rtsp_init(&g_rtsp_cfg);
	pthread_mutex_unlock(&g_lock);
	return ret;
}

void rtsp_bridge_push(const uint8_t *data, uint32_t len, uint8_t nal_type,
                      uint8_t frame_end, uint64_t pts_ms,
                      const uint8_t *meta_json, uint32_t meta_len)
{
	RPH264Nal nal;
	memset(&nal, 0, sizeof(nal));
	nal.nal_type = nal_type;
	nal.frame_end = frame_end;
	nal.pts_ms = pts_ms;
	nal.data = data;
	nal.len = len;
	nal.meta_json = meta_json;
	nal.meta_len = meta_len;
	pthread_mutex_lock(&g_lock);
	rp_rtsp_push_h264(&nal);
	pthread_mutex_unlock(&g_lock);
}

void rtsp_bridge_poll(void)
{
	pthread_mutex_lock(&g_lock);
	rp_rtsp_poll();
	pthread_mutex_unlock(&g_lock);
}

void rtsp_bridge_deinit(void)
{
	pthread_mutex_lock(&g_lock);
	rp_rtsp_deinit();
	pthread_mutex_unlock(&g_lock);
}
