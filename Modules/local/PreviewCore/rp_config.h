#ifndef RP_CONFIG_H
#define RP_CONFIG_H

#include <stdint.h>

#define RP_DEFAULT_CONFIG_PATH "/mnt/data/rtsp_preview.ini"

typedef struct {
	char sensor_cfg[256];
	uint32_t width;
	uint32_t height;
	uint32_t src_fps;
	uint32_t fps;
	uint32_t bitrate;
	uint32_t gop;
	uint16_t rtsp_port;
	char rtsp_path[128];

	/* Optional ISP params: -1 means keep current SDK value. */
	int ae_bypass;
	int ae_mode;              /* 0=auto, 1=manual */
	int ae_run_interval;
	int ae_speed;
	int ae_compensation;
	int ae_ev_bias;
	int ae_exp_min;
	int ae_exp_max;
	int ae_again_min;
	int ae_again_max;
	int ae_dgain_min;
	int ae_dgain_max;
	int ae_ispdgain_min;
	int ae_ispdgain_max;
	int ae_meter_mode;        /* 0=multi,1=average,2=highlight,3=fisheye */
	int ae_strategy;          /* 0=highlight prior,1=lowlight prior */
	int ae_antiflicker_enable;
	int ae_antiflicker_freq;  /* 0=60Hz,1=50Hz */
	int ae_antiflicker_mode;  /* 0=normal,1=auto */

	int exp_time;             /* shutter, sensor exposure lines */
	int again;                /* analog gain; 1024=1x; alias: iso */
	int dgain;
	int ispdgain;
	int gain_type;            /* 0=gain,1=iso */
	int iso_num;
	int iso_op;               /* 0=auto,1=manual */

	int wb_bypass;
	int wb_mode;              /* 0=auto,1=manual */
	int awb_run_interval;
	int awb_enable;
	int awb_ref_ct;
	int awb_speed;
	int awb_high_ct;
	int awb_low_ct;
	int awb_static0;
	int awb_static1;
	int awb_static2;
	int awb_static3;
	int awb_rg_strength;
	int awb_bg_strength;
	int awb_zone_sel;
	int awb_gain_norm;
	int awb_natural_cast;

	int wb_rgain;
	int wb_grgain;
	int wb_gbgain;
	int wb_bgain;
} RPConfig;

int rp_config_load(const char *path, RPConfig *cfg);
void rp_config_dump(const RPConfig *cfg);

#endif
