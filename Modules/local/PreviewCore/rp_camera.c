#include <stdio.h>
#include <string.h>

#include "cvi_ae.h"
#include "cvi_awb.h"
#include "sample_comm.h"

#include "rp_camera.h"

#define RP_ISP_PIPE 0

static SAMPLE_VI_CONFIG_S g_vi_config;
static SAMPLE_INI_CFG_S g_ini_config;
static int g_camera_inited = 0;

static int rp_camera_sys_init(SIZE_S stSize)
{
	VB_CONFIG_S stVbConf;
	CVI_U32 u32BlkSize;
	CVI_U32 u32BlkRotSize;
	CVI_S32 ret;

	memset(&stVbConf, 0, sizeof(stVbConf));
	stVbConf.u32MaxPoolCnt = 1;

	u32BlkSize = COMMON_GetPicBufferSize(stSize.u32Width, stSize.u32Height,
		SAMPLE_PIXEL_FORMAT, DATA_BITWIDTH_8, COMPRESS_MODE_NONE, DEFAULT_ALIGN);
	u32BlkRotSize = COMMON_GetPicBufferSize(stSize.u32Height, stSize.u32Width,
		SAMPLE_PIXEL_FORMAT, DATA_BITWIDTH_8, COMPRESS_MODE_NONE, DEFAULT_ALIGN);
	u32BlkSize = (u32BlkSize > u32BlkRotSize) ? u32BlkSize : u32BlkRotSize;

	stVbConf.astCommPool[0].u32BlkSize = u32BlkSize;
	stVbConf.astCommPool[0].u32BlkCnt =
		(stSize.u32Width <= 640 && stSize.u32Height <= 240) ? 12 : 8;
	stVbConf.astCommPool[0].enRemapMode = VB_REMAP_MODE_CACHED;

	printf("[camera] VB pool BlkSize %u BlkCnt %u\n",
	       u32BlkSize, stVbConf.astCommPool[0].u32BlkCnt);

	ret = SAMPLE_COMM_SYS_Init(&stVbConf);
	if (ret != CVI_SUCCESS) {
		printf("[camera] SAMPLE_COMM_SYS_Init failed: %#x\n", ret);
		return -1;
	}
	return 0;
}

static int clamp_i32(int v, int lo, int hi)
{
	if (v < lo)
		return lo;
	if (v > hi)
		return hi;
	return v;
}

static CVI_BOOL to_bool(int v)
{
	return v ? CVI_TRUE : CVI_FALSE;
}

static int to_op_type(int v, ISP_OP_TYPE_E *out)
{
	if (v == 0) {
		*out = OP_TYPE_AUTO;
		return 0;
	}
	if (v == 1) {
		*out = OP_TYPE_MANUAL;
		return 0;
	}
	return -1;
}

static void apply_range(ISP_AE_RANGE_S *range, int min, int max)
{
	if (min >= 0)
		range->u32Min = (CVI_U32)clamp_i32(min, 0, 0x7fffffff);
	if (max >= 0)
		range->u32Max = (CVI_U32)clamp_i32(max, 0, 0x7fffffff);
}

static int has_isp_config(const RPConfig *cfg)
{
	const int *p = &cfg->ae_bypass;
	size_t count = ((size_t)&cfg->wb_bgain - (size_t)&cfg->ae_bypass) / sizeof(int) + 1;
	size_t i;

	for (i = 0; i < count; i++) {
		if (p[i] >= 0)
			return 1;
	}
	return 0;
}

static int rp_camera_apply_exposure(const RPConfig *cfg)
{
	ISP_EXPOSURE_ATTR_S attr;
	CVI_S32 ret;

	ret = CVI_ISP_GetExposureAttr(RP_ISP_PIPE, &attr);
	if (ret != CVI_SUCCESS) {
		printf("[camera] CVI_ISP_GetExposureAttr failed: %#x\n", ret);
		return -1;
	}

	if (cfg->ae_bypass >= 0)
		attr.bByPass = to_bool(cfg->ae_bypass);
	if (cfg->ae_mode >= 0) {
		if (to_op_type(cfg->ae_mode, &attr.enOpType) != 0) {
			printf("[camera] invalid ae_mode=%d\n", cfg->ae_mode);
			return -1;
		}
		if (attr.enOpType == OP_TYPE_MANUAL) {
			attr.stManual.enExpTimeOpType = OP_TYPE_MANUAL;
			attr.stManual.enAGainOpType = OP_TYPE_MANUAL;
			attr.stManual.enDGainOpType = OP_TYPE_MANUAL;
			attr.stManual.enISPDGainOpType = OP_TYPE_MANUAL;
		}
	}
	if (cfg->ae_run_interval >= 0)
		attr.u8AERunInterval = (CVI_U8)clamp_i32(cfg->ae_run_interval, 1, 255);
	if (cfg->ae_speed >= 0)
		attr.stAuto.u8Speed = (CVI_U8)clamp_i32(cfg->ae_speed, 0, 255);
	if (cfg->ae_compensation >= 0)
		attr.stAuto.u8Compensation = (CVI_U8)clamp_i32(cfg->ae_compensation, 0, 255);
	if (cfg->ae_ev_bias >= 0)
		attr.stAuto.u16EVBias = (CVI_U16)clamp_i32(cfg->ae_ev_bias, 0, 65535);

	apply_range(&attr.stAuto.stExpTimeRange, cfg->ae_exp_min, cfg->ae_exp_max);
	apply_range(&attr.stAuto.stAGainRange, cfg->ae_again_min, cfg->ae_again_max);
	apply_range(&attr.stAuto.stDGainRange, cfg->ae_dgain_min, cfg->ae_dgain_max);
	apply_range(&attr.stAuto.stISPDGainRange, cfg->ae_ispdgain_min, cfg->ae_ispdgain_max);

	if (cfg->ae_meter_mode >= 0)
		attr.enMeterMode = (ISP_AE_METER_MODE_E)clamp_i32(cfg->ae_meter_mode,
		                                                   AE_METER_MULTI, AE_METER_FISHEYE);
	if (cfg->ae_strategy >= 0)
		attr.stAuto.enAEStrategyMode = (ISP_AE_STRATEGY_E)clamp_i32(cfg->ae_strategy,
		                                                            AE_EXP_HIGHLIGHT_PRIOR,
		                                                            AE_EXP_LOWLIGHT_PRIOR);
	if (cfg->ae_antiflicker_enable >= 0)
		attr.stAuto.stAntiflicker.bEnable = to_bool(cfg->ae_antiflicker_enable);
	if (cfg->ae_antiflicker_freq >= 0)
		attr.stAuto.stAntiflicker.enFrequency =
			(ISP_AE_ANTIFLICKER_FREQUENCE_E)clamp_i32(cfg->ae_antiflicker_freq, 0, 1);
	if (cfg->ae_antiflicker_mode >= 0)
		attr.stAuto.stAntiflicker.enMode =
			(ISP_ANTIFLICKER_MODE_E)clamp_i32(cfg->ae_antiflicker_mode, 0, 1);

	if (cfg->exp_time >= 0) {
		attr.stManual.enExpTimeOpType = OP_TYPE_MANUAL;
		attr.stManual.u32ExpTime = (CVI_U32)clamp_i32(cfg->exp_time, 0, 0x7fffffff);
	}
	if (cfg->again >= 0) {
		attr.stManual.enAGainOpType = OP_TYPE_MANUAL;
		attr.stManual.u32AGain = (CVI_U32)clamp_i32(cfg->again, 0x400, 0x7fffffff);
	}
	if (cfg->dgain >= 0) {
		attr.stManual.enDGainOpType = OP_TYPE_MANUAL;
		attr.stManual.u32DGain = (CVI_U32)clamp_i32(cfg->dgain, 0x400, 0x7fffffff);
	}
	if (cfg->ispdgain >= 0) {
		attr.stManual.enISPDGainOpType = OP_TYPE_MANUAL;
		attr.stManual.u32ISPDGain = (CVI_U32)clamp_i32(cfg->ispdgain, 0x400, 0x40000);
	}
	if (cfg->gain_type >= 0) {
		ISP_AE_GAIN_TYPE_E type = (ISP_AE_GAIN_TYPE_E)clamp_i32(cfg->gain_type,
		                                                       AE_TYPE_GAIN, AE_TYPE_ISO);
		attr.stManual.enGainType = type;
		attr.stAuto.enGainType = type;
	}
	if (cfg->iso_num >= 0) {
		attr.stManual.enISONumOpType = OP_TYPE_MANUAL;
		attr.stManual.u32ISONum = (CVI_U32)clamp_i32(cfg->iso_num, 0x64, 0x7fffffff);
	}
	if (cfg->iso_op >= 0 && to_op_type(cfg->iso_op, &attr.stManual.enISONumOpType) != 0) {
		printf("[camera] invalid iso_op=%d\n", cfg->iso_op);
		return -1;
	}

	ret = CVI_ISP_SetExposureAttr(RP_ISP_PIPE, &attr);
	if (ret != CVI_SUCCESS) {
		printf("[camera] CVI_ISP_SetExposureAttr failed: %#x\n", ret);
		return -1;
	}
	return 0;
}

static int rp_camera_apply_wb(const RPConfig *cfg)
{
	ISP_WB_ATTR_S attr;
	CVI_S32 ret;

	ret = CVI_ISP_GetWBAttr(RP_ISP_PIPE, &attr);
	if (ret != CVI_SUCCESS) {
		printf("[camera] CVI_ISP_GetWBAttr failed: %#x\n", ret);
		return -1;
	}

	if (cfg->wb_bypass >= 0)
		attr.bByPass = to_bool(cfg->wb_bypass);
	if (cfg->wb_mode >= 0 && to_op_type(cfg->wb_mode, &attr.enOpType) != 0) {
		printf("[camera] invalid wb_mode=%d\n", cfg->wb_mode);
		return -1;
	}
	if (cfg->awb_run_interval >= 0)
		attr.u8AWBRunInterval = (CVI_U8)clamp_i32(cfg->awb_run_interval, 1, 255);
	if (cfg->awb_enable >= 0)
		attr.stAuto.bEnable = to_bool(cfg->awb_enable);
	if (cfg->awb_ref_ct >= 0)
		attr.stAuto.u16RefColorTemp = (CVI_U16)clamp_i32(cfg->awb_ref_ct, 0, 65535);
	if (cfg->awb_speed >= 0)
		attr.stAuto.u16Speed = (CVI_U16)clamp_i32(cfg->awb_speed, 0, 0xfff);
	if (cfg->awb_high_ct >= 0)
		attr.stAuto.u16HighColorTemp = (CVI_U16)clamp_i32(cfg->awb_high_ct, 0, 65535);
	if (cfg->awb_low_ct >= 0)
		attr.stAuto.u16LowColorTemp = (CVI_U16)clamp_i32(cfg->awb_low_ct, 0, 65535);
	if (cfg->awb_static0 >= 0)
		attr.stAuto.au16StaticWB[0] = (CVI_U16)clamp_i32(cfg->awb_static0, 0, 65535);
	if (cfg->awb_static1 >= 0)
		attr.stAuto.au16StaticWB[1] = (CVI_U16)clamp_i32(cfg->awb_static1, 0, 65535);
	if (cfg->awb_static2 >= 0)
		attr.stAuto.au16StaticWB[2] = (CVI_U16)clamp_i32(cfg->awb_static2, 0, 65535);
	if (cfg->awb_static3 >= 0)
		attr.stAuto.au16StaticWB[3] = (CVI_U16)clamp_i32(cfg->awb_static3, 0, 65535);
	if (cfg->awb_rg_strength >= 0)
		attr.stAuto.u8RGStrength = (CVI_U8)clamp_i32(cfg->awb_rg_strength, 0, 255);
	if (cfg->awb_bg_strength >= 0)
		attr.stAuto.u8BGStrength = (CVI_U8)clamp_i32(cfg->awb_bg_strength, 0, 255);
	if (cfg->awb_zone_sel >= 0)
		attr.stAuto.u16ZoneSel = (CVI_U16)clamp_i32(cfg->awb_zone_sel, 0, 0xff);
	if (cfg->awb_gain_norm >= 0)
		attr.stAuto.bGainNormEn = to_bool(cfg->awb_gain_norm);
	if (cfg->awb_natural_cast >= 0)
		attr.stAuto.bNaturalCastEn = to_bool(cfg->awb_natural_cast);

	if (cfg->wb_rgain >= 0)
		attr.stManual.u16Rgain = (CVI_U16)clamp_i32(cfg->wb_rgain, 1, 0x3fff);
	if (cfg->wb_grgain >= 0)
		attr.stManual.u16Grgain = (CVI_U16)clamp_i32(cfg->wb_grgain, 1, 0x3fff);
	if (cfg->wb_gbgain >= 0)
		attr.stManual.u16Gbgain = (CVI_U16)clamp_i32(cfg->wb_gbgain, 1, 0x3fff);
	if (cfg->wb_bgain >= 0)
		attr.stManual.u16Bgain = (CVI_U16)clamp_i32(cfg->wb_bgain, 1, 0x3fff);

	ret = CVI_ISP_SetWBAttr(RP_ISP_PIPE, &attr);
	if (ret != CVI_SUCCESS) {
		printf("[camera] CVI_ISP_SetWBAttr failed: %#x\n", ret);
		return -1;
	}
	return 0;
}

static int rp_camera_apply_isp(const RPConfig *cfg)
{
	if (!has_isp_config(cfg)) {
		printf("[camera] no runtime ISP overrides\n");
		return 0;
	}
	if (rp_camera_apply_exposure(cfg) != 0)
		return -1;
	if (rp_camera_apply_wb(cfg) != 0)
		return -1;
	printf("[camera] runtime ISP overrides applied\n");
	return 0;
}

int rp_camera_apply_runtime_isp(const RPConfig *cfg)
{
	return rp_camera_apply_isp(cfg);
}

static int rp_camera_init_vi(const RPConfig *cfg)
{
	PIC_SIZE_E en_pic_size;
	SIZE_S st_size;
	CVI_S32 ret;

	memset(&g_ini_config, 0, sizeof(g_ini_config));
	memset(&g_vi_config, 0, sizeof(g_vi_config));

	ret = SAMPLE_COMM_VI_SetIniPath(cfg->sensor_cfg);
	if (ret != CVI_SUCCESS) {
		printf("[camera] SAMPLE_COMM_VI_SetIniPath failed: %#x\n", ret);
		return -1;
	}

	ret = SAMPLE_COMM_VI_ParseIni(&g_ini_config);
	if (ret != CVI_SUCCESS) {
		printf("[camera] SAMPLE_COMM_VI_ParseIni failed: %#x\n", ret);
		return -1;
	}

	CVI_VI_SetDevNum(g_ini_config.devNum);

	ret = SAMPLE_COMM_VI_IniToViCfg(&g_ini_config, &g_vi_config);
	if (ret != CVI_SUCCESS) {
		printf("[camera] SAMPLE_COMM_VI_IniToViCfg failed: %#x\n", ret);
		return -1;
	}

	ret = SAMPLE_COMM_VI_GetSizeBySensor(g_ini_config.enSnsType[0], &en_pic_size);
	if (ret != CVI_SUCCESS) {
		printf("[camera] SAMPLE_COMM_VI_GetSizeBySensor failed: %#x\n", ret);
		return -1;
	}

	ret = SAMPLE_COMM_SYS_GetPicSize(en_pic_size, &st_size);
	if (ret != CVI_SUCCESS) {
		printf("[camera] SAMPLE_COMM_SYS_GetPicSize failed: %#x\n", ret);
		return -1;
	}

	printf("[camera] sensor input: %ux%u\n", st_size.u32Width, st_size.u32Height);

	if (rp_camera_sys_init(st_size) != 0) {
		printf("[camera] camera VB init failed\n");
		return -1;
	}

	ret = SAMPLE_PLAT_VI_INIT(&g_vi_config);
	if (ret != CVI_SUCCESS) {
		printf("[camera] SAMPLE_PLAT_VI_INIT failed: %#x\n", ret);
		return -1;
	}

	if (rp_camera_apply_isp(cfg) != 0)
		return -1;

	return 0;
}

int rp_camera_init(const RPConfig *cfg)
{
	if (g_camera_inited)
		return 0;

	if (rp_camera_init_vi(cfg) != 0)
		return -1;

	g_camera_inited = 1;
	printf("[camera] VI/ISP init OK\n");
	return 0;
}

void rp_camera_deinit(void)
{
	if (!g_camera_inited)
		return;

	SAMPLE_COMM_VI_DestroyIsp(&g_vi_config);
	SAMPLE_COMM_VI_DestroyVi(&g_vi_config);
	SAMPLE_COMM_SYS_Exit();
	g_camera_inited = 0;
	printf("[camera] VI/ISP deinit OK\n");
}
