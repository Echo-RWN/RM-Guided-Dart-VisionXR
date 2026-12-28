#include <fcntl.h>
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

#include "cvi_venc.h"
#include "cvi_vpss.h"
#include "sample_comm.h"

#include "preview_bridge.h"
#include "rp_camera.h"
#include "rp_green.h"
#include "rp_shared_page.h"
#include "rp_venc.h"

/* Publish the latest green-target result to the C906L via the fixed shared page.
 * Maps /dev/mem once (uncached) and writes only the Linux-owned half (@0x80). */
static volatile uint8_t *g_vision_cmd_map = NULL;

static void rp_vision_cmd_init(void)
{
  if (g_vision_cmd_map != NULL) return;
  int fd = open("/dev/mem", O_RDWR | O_SYNC);
  if (fd < 0) return;
  void *p = mmap(NULL, 4096, PROT_READ | PROT_WRITE, MAP_SHARED, fd,
                 RP_SHARED_PAGE_PHYS & ~0xFFFUL);
  close(fd);
  if (p == MAP_FAILED) return;
  g_vision_cmd_map = (volatile uint8_t *)p + (RP_SHARED_PAGE_PHYS & 0xFFFUL);
}

static void rp_publish_vision_target(const RPGreenResult *g)
{
  if (g_vision_cmd_map == NULL) rp_vision_cmd_init();
  if (g_vision_cmd_map == NULL) return;
  volatile uint8_t *b = g_vision_cmd_map;
  uint32_t seq = *(volatile uint32_t *)(b + RP_CMD_OFF_SEQ) + 1u;
  if (seq == 0u) seq = 1u;
  /* Write payload first, then magic, then seq last (consumer keys on seq). */
  *(volatile uint32_t *)(b + RP_CMD_OFF_FOUND) = g->found ? 1u : 0u;
  *(volatile float *)(b + RP_CMD_OFF_DX) = g->dx;
  *(volatile float *)(b + RP_CMD_OFF_DY) = g->dy;
  *(volatile float *)(b + RP_CMD_OFF_CX) = g->cx;
  *(volatile float *)(b + RP_CMD_OFF_CY) = g->cy;
  *(volatile uint32_t *)(b + RP_CMD_OFF_AREA) = g->area;
  *(volatile uint32_t *)(b + RP_CMD_OFF_FRAME) = g->frame_index;
  *(volatile uint64_t *)(b + RP_CMD_OFF_TS_MS) = (uint64_t)time(NULL) * 1000ULL;
  *(volatile uint32_t *)(b + RP_CMD_OFF_MAGIC) = RP_VISION_CMD_MAGIC;
  __sync_synchronize();
  *(volatile uint32_t *)(b + RP_CMD_OFF_SEQ) = seq;
}

/* Build one per-frame JSON metadata blob in dxmeteor's format (0x0401) and
 * hand it to the RTSP publisher as side-band data for this access unit. */
static void rp_publish_metadata(const RPGreenResult *g)
{
  char json[512];
  int n;
  float ax = 0.f, ay = 0.f, az = 0.f, gx = 0.f, gy = 0.f, gz = 0.f;
  volatile uint8_t *b = g_vision_cmd_map;

  if (b && *(volatile uint32_t *)(b + RP_TELEM_OFF_MAGIC) == RP_TELEM_MAGIC) {
    ax = *(volatile float *)(b + RP_TELEM_OFF_ACCL + 0);
    ay = *(volatile float *)(b + RP_TELEM_OFF_ACCL + 4);
    az = *(volatile float *)(b + RP_TELEM_OFF_ACCL + 8);
    gx = *(volatile float *)(b + RP_TELEM_OFF_GYRO + 0);
    gy = *(volatile float *)(b + RP_TELEM_OFF_GYRO + 4);
    gz = *(volatile float *)(b + RP_TELEM_OFF_GYRO + 8);
  }

  n = snprintf(json, sizeof(json),
               "{\"f\":%d,\"box\":{\"x\":%u,\"y\":%u,\"w\":%u,\"h\":%u},"
               "\"imu\":{\"ax\":%.4f,\"ay\":%.4f,\"az\":%.4f,"
               "\"gx\":%.4f,\"gy\":%.4f,\"gz\":%.4f}}",
               g->found ? 1 : 0,
               g->bbox_x, g->bbox_y, g->bbox_w, g->bbox_h,
               ax, ay, az, gx, gy, gz);
  if (n > 0 && n < (int)sizeof(json)) {
    preview_bridge_set_metadata((const uint8_t *)json, (uint32_t)n);
  }
}

#define RP_VPSS_GRP 0
#define RP_VPSS_CHN 0
#define RP_VENC_CHN 0
#define RP_MAX_PACKS 64
#define RP_FEED_SLOTS 8

typedef struct {
  VIDEO_FRAME_INFO_S frames[RP_FEED_SLOTS];
  unsigned char valid[RP_FEED_SLOTS];
  unsigned int head;
  unsigned int tail;
  unsigned int count;
  pthread_mutex_t mutex;
  pthread_cond_t cond;
  volatile int stop;
  volatile uint32_t captured;
  volatile uint32_t posted;
  volatile uint32_t queue_full;
  volatile uint32_t sent;
  volatile uint32_t rejected;
} RPVencFeedQueue;

static RPVencFeedQueue g_feed_queue;

static SIZE_S g_size_in;
static SIZE_S g_size_out;
static VENC_PACK_S *g_packs;
static int g_venc_inited = 0;

static void rp_venc_cleanup_stale(void)
{
	CVI_S32 ret;
	CVI_S32 fd = CVI_VENC_GetFd(RP_VENC_CHN);

	/* No channel means there is nothing to clean up.  Calling the teardown
	 * calls blindly leaves the SDK VENC state unusable for the new process. */
	if (fd < 0) {
		printf("[venc] no stale VENC channel\n");
		return;
	}

	CVI_VENC_CloseFd(RP_VENC_CHN);

	/* SDK order: unbind the source first, then stop/reset/destroy VENC. */
	ret = SAMPLE_COMM_VPSS_UnBind_VENC(RP_VPSS_GRP, RP_VPSS_CHN, RP_VENC_CHN);
	if (ret != CVI_SUCCESS)
		printf("[venc] stale VPSS-VENC unbind: %#x\n", ret);

	ret = CVI_VENC_StopRecvFrame(RP_VENC_CHN);
	if (ret != CVI_SUCCESS)
		printf("[venc] stale VENC stop recv: %#x\n", ret);

	ret = CVI_VENC_ResetChn(RP_VENC_CHN);
	if (ret != CVI_SUCCESS)
		printf("[venc] stale VENC reset: %#x\n", ret);

	ret = CVI_VENC_DestroyChn(RP_VENC_CHN);
	if (ret != CVI_SUCCESS)
		printf("[venc] stale VENC destroy: %#x\n", ret);

	/* Then detach VI and tear down VPSS: disable -> stop group -> destroy. */
	ret = SAMPLE_COMM_VI_UnBind_VPSS(0, 0, RP_VPSS_GRP);
	if (ret != CVI_SUCCESS)
		printf("[venc] stale VI-VPSS unbind: %#x\n", ret);

	ret = CVI_VPSS_DisableChn(RP_VPSS_GRP, RP_VPSS_CHN);
	if (ret != CVI_SUCCESS)
		printf("[venc] stale VPSS disable chn: %#x\n", ret);

	ret = CVI_VPSS_StopGrp(RP_VPSS_GRP);
	if (ret != CVI_SUCCESS)
		printf("[venc] stale VPSS stop: %#x\n", ret);

	ret = CVI_VPSS_DestroyGrp(RP_VPSS_GRP);
	if (ret != CVI_SUCCESS)
		printf("[venc] stale VPSS destroy: %#x\n", ret);
}

static int rp_venc_start_vpss(const RPConfig *cfg)
{
	CVI_S32 ret;

	rp_venc_cleanup_stale();

	g_size_in.u32Width = cfg->width;
	g_size_in.u32Height = cfg->height;
	g_size_out.u32Width = cfg->width;
	g_size_out.u32Height = cfg->height;

	ret = SAMPLE_PLAT_VPSS_INIT_FPS(RP_VPSS_GRP, g_size_in, g_size_out,
	                                (CVI_S32)cfg->src_fps,
	                                (CVI_S32)cfg->src_fps);
	if (ret != CVI_SUCCESS) {
		printf("[venc] SAMPLE_PLAT_VPSS_INIT failed: %#x\n", ret);
		return -1;
	}

	ret = SAMPLE_COMM_VI_Bind_VPSS(0, 0, RP_VPSS_GRP);
	if (ret != CVI_SUCCESS) {
		printf("[venc] SAMPLE_COMM_VI_Bind_VPSS failed: %#x\n", ret);
		return -1;
	}

	printf("[venc] VPSS %ux%u -> %ux%u OK\n",
	       g_size_in.u32Width, g_size_in.u32Height,
	       g_size_out.u32Width, g_size_out.u32Height);
	return 0;
}

static int rp_venc_start_h264(const RPConfig *cfg)
{
	chnInputCfg ic;
	commonInputCfg cic;
	VENC_GOP_ATTR_S gop;
	CVI_S32 ret;

	SAMPLE_COMM_VENC_InitCommonInputCfg(&cic);
	cic.ifInitVb = 0;
	cic.vbMode = VB_SOURCE_COMMON;
	ret = SAMPLE_COMM_VENC_SetModParam(&cic);
	if (ret != CVI_SUCCESS) {
		printf("[venc] SAMPLE_COMM_VENC_SetModParam failed: %#x\n", ret);
		return -1;
	}

	SAMPLE_COMM_VENC_InitChnInputCfg(&ic);
	strncpy(ic.codec, "264", sizeof(ic.codec) - 1);
	ic.width = cfg->width;
	ic.height = cfg->height;
	ic.framerate = cfg->fps;
	ic.srcFramerate = cfg->src_fps ? cfg->src_fps : 30;
	ic.gop = cfg->gop;
	ic.bitrate = cfg->bitrate;
	ic.rcMode = SAMPLE_RC_CBR;
	ic.statTime = 1;
	ic.num_frames = -1;
	ic.bitstreamBufSize = cfg->width * cfg->height * 2;
	/* Manual feed: the VPSS channel keeps the full sensor rate; VENC FRC drops
	 * to cfg->fps. Queue-full frames are discarded by rp_venc_run(). */
	ic.bind_mode = VENC_BIND_DISABLE;
	ic.sendframe_timeout = 0;
	ic.vpssGrp = RP_VPSS_GRP;
	ic.vpssChn = RP_VPSS_CHN;

	/* Valid QP/prop ranges required by SAMPLE_COMM_VENC_SetRcParam. */
	ic.maxIprop = 100;
	ic.minIprop = 1;
	ic.maxIqp = 51;
	ic.minIqp = 0;
	ic.maxQp = 51;
	ic.minQp = 0;
	ic.firstFrmstartQp = 30;

	memset(&gop, 0, sizeof(gop));
	gop.enGopMode = VENC_GOPMODE_NORMALP;
	gop.stNormalP.s32IPQpDelta = 0;

	ret = SAMPLE_COMM_VENC_GetGopAttr(VENC_GOPMODE_NORMALP, &gop);
	if (ret != CVI_SUCCESS) {
		printf("[venc] SAMPLE_COMM_VENC_GetGopAttr failed: %#x\n", ret);
		return -1;
	}

	ret = SAMPLE_COMM_VENC_Start(&ic, RP_VENC_CHN, PT_H264, PIC_CUSTOMIZE,
	                             SAMPLE_RC_CBR, CVI_H264_PROFILE_DEFAULT,
	                             CVI_TRUE, &gop);
	if (ret != CVI_SUCCESS) {
		printf("[venc] SAMPLE_COMM_VENC_Start failed: %#x\n", ret);
		return -1;
	}

	printf("[venc] H264 chn OK: %ux%u fps=%u bitrate=%ukbps gop=%u\n",
	       cfg->width, cfg->height, cfg->fps, cfg->bitrate, cfg->gop);
	return 0;
}

int rp_venc_init(const RPConfig *cfg)
{
	CVI_BOOL enable[VPSS_MAX_PHY_CHN_NUM] = {0};

	if (g_venc_inited)
		return 0;

	g_packs = malloc(sizeof(VENC_PACK_S) * RP_MAX_PACKS);
	if (!g_packs) {
		printf("[venc] malloc packs failed\n");
		return -1;
	}

	if (rp_venc_start_vpss(cfg) != 0)
		return -1;
	if (rp_venc_start_h264(cfg) != 0)
		return -1;

	(void)enable;
	g_venc_inited = 1;
	return 0;
}

static void *rp_venc_capture_thread(void *arg)
{
	RPVencFeedQueue *q = (RPVencFeedQueue *)arg;
	static uint32_t green_log_seq = 0;
	static int capture_debug_printed = 0;

	if (!capture_debug_printed) {
		capture_debug_printed = 1;
		write(2, "[venc] capture thread entered\n", 30);
	}

	while (!q->stop) {
		VIDEO_FRAME_INFO_S frame;
		CVI_S32 ret;
		unsigned int next;
		int accepted = 0;

		memset(&frame, 0, sizeof(frame));
		ret = CVI_VPSS_GetChnFrame(RP_VPSS_GRP, RP_VPSS_CHN, &frame, 20);
		if (ret != CVI_SUCCESS)
			continue;
		q->captured++;

		{
			RPGreenResult green;
			int green_ret = rp_green_detect(&frame, &green, 1);
			if (green_ret == 0) {
				rp_publish_vision_target(&green);
				rp_publish_metadata(&green);
			}
			static int green_debug_printed = 0;
			if (!green_debug_printed) {
				green_debug_printed = 1;
				printf("[green] first detect ret=%d fmt=%d %ux%u "
				       "stride0=%u stride1=%u stride2=%u\n",
				       green_ret,
				       (int)frame.stVFrame.enPixelFormat,
				       frame.stVFrame.u32Width,
				       frame.stVFrame.u32Height,
				       frame.stVFrame.u32Stride[0],
				       frame.stVFrame.u32Stride[1],
				       frame.stVFrame.u32Stride[2]);
				fflush(stdout);
			}
			if (green_ret == 0 &&
			    (++green_log_seq % 30 == 0)) {
				if (green.found) {
					printf("[green] frame=%u found=1 cx=%.1f cy=%.1f "
					       "dx=%.1f dy=%.1f area=%u raw=%u cluster=%u "
					       "score=%.2f detect=%uus conv=%u close=%u label=%u\n",
					       green.frame_index, green.cx, green.cy,
					       green.dx, green.dy, green.area,
					       green.raw_components, green.clusters,
					       green.score, green.detect_us,
					       green.convert_us, green.close_us, green.label_us);
				} else {
					printf("[green] frame=%u found=0 raw=%u cluster=%u "
					       "detect=%uus conv=%u close=%u label=%u\n",
					       green.frame_index,
					       green.raw_components, green.clusters,
					       green.detect_us,
					       green.convert_us, green.close_us, green.label_us);
				}
				fflush(stdout);
			}
		}

		pthread_mutex_lock(&q->mutex);
		if (q->count < RP_FEED_SLOTS) {
			next = (q->head + 1) % RP_FEED_SLOTS;
			q->frames[next] = frame;
			q->valid[next] = 1;
			q->head = next;
			q->count++;
			q->posted++;
			accepted = 1;
			pthread_cond_signal(&q->cond);
		} else {
			q->queue_full++;
		}
		pthread_mutex_unlock(&q->mutex);

		if (!accepted)
			CVI_VPSS_ReleaseChnFrame(RP_VPSS_GRP, RP_VPSS_CHN, &frame);
	}
	return NULL;
}

static void *rp_venc_encode_thread(void *arg)
{
	RPVencFeedQueue *q = (RPVencFeedQueue *)arg;

	while (!q->stop) {
		VIDEO_FRAME_INFO_S frame;
		unsigned int next;
		CVI_S32 ret;

		memset(&frame, 0, sizeof(frame));
		pthread_mutex_lock(&q->mutex);
		while (q->count == 0 && !q->stop)
			pthread_cond_wait(&q->cond, &q->mutex);

		if (q->stop) {
			pthread_mutex_unlock(&q->mutex);
			break;
		}

		next = (q->tail + 1) % RP_FEED_SLOTS;
		frame = q->frames[next];
		q->valid[next] = 0;
		q->tail = next;
		q->count--;
		pthread_mutex_unlock(&q->mutex);

		ret = CVI_VENC_SendFrame(RP_VENC_CHN, &frame, 20);
		if (ret == CVI_SUCCESS)
			q->sent++;
		else
			q->rejected++;
		CVI_VPSS_ReleaseChnFrame(RP_VPSS_GRP, RP_VPSS_CHN, &frame);
	}
	return NULL;
}

int rp_venc_run(RPConfig *cfg, const char *cfg_path,
                volatile sig_atomic_t *exit_flag,
                volatile sig_atomic_t *reload_flag)
{
	VENC_STREAM_S stream;
	pthread_t capture_tid;
	pthread_t encode_tid;
	int threads_started = 0;
	VIDEO_FRAME_INFO_S video_frame;

	CVI_S32 ret;
	uint32_t frames = 0;
	uint32_t nal_total = 0;
	uint32_t get_fail = 0;
	uint32_t loops = 0;

	if (!g_venc_inited)
		return -1;

	memset(&g_feed_queue, 0, sizeof(g_feed_queue));
	pthread_mutex_init(&g_feed_queue.mutex, NULL);
	pthread_cond_init(&g_feed_queue.cond, NULL);

	if (pthread_create(&capture_tid, NULL, rp_venc_capture_thread, &g_feed_queue) == 0) {
		if (pthread_create(&encode_tid, NULL, rp_venc_encode_thread, &g_feed_queue) == 0) {
			threads_started = 1;
		} else {
			g_feed_queue.stop = 1;
			pthread_cond_broadcast(&g_feed_queue.cond);
			pthread_join(capture_tid, NULL);
		}
	}

	if (!threads_started)
		printf("[venc] feed threads failed to start\n");

	memset(&stream, 0, sizeof(stream));
	stream.pstPack = g_packs;

	while (!*exit_flag) {
		VENC_CHN_STATUS_S stat;
		uint32_t cur_packs = 0;

		if (*reload_flag) {
			*reload_flag = 0;
			printf("[config] reload requested\n");
			if (rp_config_load(cfg_path, cfg) != 0) {
				printf("[config] reload failed, keeping previous config\n");
			} else {
				rp_config_dump(cfg);
				if (rp_camera_apply_runtime_isp(cfg) != 0)
					printf("[camera] runtime ISP reload failed\n");
			}
		}

		loops++;

		memset(&stat, 0, sizeof(stat));
		ret = CVI_VENC_QueryStatus(RP_VENC_CHN, &stat);
		if (ret == CVI_SUCCESS)
			cur_packs = stat.u32CurPacks;
		if (cur_packs == 0 || cur_packs > RP_MAX_PACKS) {
			preview_bridge_poll();
			get_fail++;
			if (loops <= 20 || loops % 50 == 0)
				printf("[venc] loop=%u no packs: query=%#x cur=%u\n",
				       loops, ret, cur_packs);
			continue;
		}

		stream.u32PackCount = cur_packs;
		ret = CVI_VENC_GetStream(RP_VENC_CHN, &stream, 20);
		if (ret == CVI_ERR_VENC_BUSY) {
			preview_bridge_poll();
			continue;
		}
		if (ret == CVI_SUCCESS) {
			frames++;
			for (CVI_U32 i = 0; i < stream.u32PackCount && i < RP_MAX_PACKS; i++) {
				VENC_PACK_S *p = &stream.pstPack[i];
				const uint8_t *data = p->pu8Addr + p->u32Offset;
				uint32_t len = p->u32Len - p->u32Offset;
				uint8_t nal_type = (uint8_t)(p->DataType.enH264EType & 0xff);
				/* u64PTS is in microseconds; /1000 gives milliseconds. */
				uint64_t pts_ms = (uint64_t)(p->u64PTS / 1000);
				/* This SDK does not set bFrameEnd; packs of one access unit
				 * share u64PTS, so a PTS change (or the last pack) marks the
				 * frame end. */
				int last = (i + 1 == stream.u32PackCount ||
				            i + 1 == RP_MAX_PACKS);
				uint8_t frame_end =
				    (last || stream.pstPack[i + 1].u64PTS != p->u64PTS) ? 1 : 0;

				if (!data || len == 0)
					continue;

				preview_bridge_publish_h264(data, len, nal_type,
				                            frame_end, pts_ms);
				nal_total++;
			}
			CVI_VENC_ReleaseStream(RP_VENC_CHN, &stream);
		} else {
			get_fail++;
		}

		preview_bridge_poll();

		if (loops <= 20 || loops % 50 == 0) {
			printf("[venc] loop=%u frames=%u nals=%u get_fail=%u ret=%#x packs=%u "
			       "cap=%u post=%u qfull=%u sent=%u rej=%u\n",
			       loops, frames, nal_total, get_fail, ret, stream.u32PackCount,
			       g_feed_queue.captured, g_feed_queue.posted,
			       g_feed_queue.queue_full, g_feed_queue.sent,
			       g_feed_queue.rejected);
		}
		(void)cur_packs;
	}

	g_feed_queue.stop = 1;
	pthread_cond_broadcast(&g_feed_queue.cond);
	if (threads_started) {
		pthread_join(capture_tid, NULL);
		pthread_join(encode_tid, NULL);
	}
	pthread_cond_destroy(&g_feed_queue.cond);
	pthread_mutex_destroy(&g_feed_queue.mutex);

	printf("[venc] run stopped: frames=%u nals=%u cap=%u post=%u sent=%u rej=%u\n",
	       frames, nal_total, g_feed_queue.captured, g_feed_queue.posted,
	       g_feed_queue.sent, g_feed_queue.rejected);
	return 0;
}

void rp_venc_deinit(void)
{
	if (!g_venc_inited)
		return;

	rp_venc_cleanup_stale();

	free(g_packs);
	g_packs = NULL;
	g_venc_inited = 0;
	printf("[venc] deinit OK\n");
}
