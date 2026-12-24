#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rp_config.h"

static void trim(char *s)
{
	char *end;

	while (*s == ' ' || *s == '\t' || *s == '\r' || *s == '\n')
		s++;
	end = s + strlen(s);
	while (end > s && (end[-1] == ' ' || end[-1] == '\t' || end[-1] == '\r' || end[-1] == '\n'))
		*--end = '\0';
}

static void strip_comment(char *s)
{
	char *p = strchr(s, '#');

	if (p)
		*p = '\0';
}

static int parse_u32(const char *s, uint32_t *out)
{
	char *end = NULL;
	unsigned long v;

	if (!s || !*s)
		return -1;
	v = strtoul(s, &end, 0);
	if (end == s || *end != '\0' || v == 0 || v > UINT32_MAX)
		return -1;
	*out = (uint32_t)v;
	return 0;
}

static int parse_u16(const char *s, uint16_t *out)
{
	uint32_t v;

	if (parse_u32(s, &v) || v > UINT16_MAX)
		return -1;
	*out = (uint16_t)v;
	return 0;
}

static int parse_i32(const char *s, int *out)
{
	char *end = NULL;
	long v;

	if (!s || !*s)
		return -1;
	v = strtol(s, &end, 0);
	if (end == s || *end != '\0' || v < INT_MIN || v > INT_MAX)
		return -1;
	*out = (int)v;
	return 0;
}

static int parse_mode(const char *s, int *out)
{
	if (!s || !*s)
		return -1;
	if (!strcmp(s, "auto")) {
		*out = 0;
		return 0;
	}
	if (!strcmp(s, "manual")) {
		*out = 1;
		return 0;
	}
	return parse_i32(s, out);
}

#define SET_INT(cfg, field, value) do { \
	int parsed; \
	if (parse_i32(value, &parsed)) goto invalid; \
	(cfg)->field = parsed; \
} while (0)

#define SET_MODE(cfg, field, value) do { \
	int parsed; \
	if (parse_mode(value, &parsed)) goto invalid; \
	(cfg)->field = parsed; \
} while (0)

static void set_optional_defaults(RPConfig *cfg)
{
	int *p = &cfg->ae_bypass;
	size_t count = ((size_t)&cfg->wb_bgain - (size_t)&cfg->ae_bypass) / sizeof(int) + 1;
	size_t i;

	for (i = 0; i < count; i++)
		p[i] = -1;
}

int rp_config_load(const char *path, RPConfig *cfg)
{
	FILE *fp;
	char line[512];
	int lineno = 0;

	if (!path || !cfg)
		return -1;

	memset(cfg, 0, sizeof(*cfg));
	set_optional_defaults(cfg);
	strncpy(cfg->sensor_cfg, "/mnt/data/sensor_cfg.ini", sizeof(cfg->sensor_cfg) - 1);
	cfg->width = 640;
	cfg->height = 360;
	cfg->src_fps = 15;
	cfg->fps = 15;
	cfg->bitrate = 800;
	cfg->gop = 30;
	cfg->rtsp_port = 8554;
	strncpy(cfg->rtsp_path, "/live", sizeof(cfg->rtsp_path) - 1);

	fp = fopen(path, "r");
	if (!fp) {
		fprintf(stderr, "[config] cannot open %s\n", path);
		return -1;
	}

	while (fgets(line, sizeof(line), fp)) {
		char *key, *value, *eq;
		uint32_t u32;
		uint16_t u16;

		lineno++;
		trim(line);
		if (!line[0] || line[0] == '#' || line[0] == ';' || line[0] == '[')
			continue;

		eq = strchr(line, '=');
		if (!eq)
			continue;
		*eq = '\0';
		key = line;
		value = eq + 1;
		trim(key);
		trim(value);
		strip_comment(value);
		trim(value);
		if (!value[0])
			continue;

		if (!strcmp(key, "sensor_cfg")) {
			strncpy(cfg->sensor_cfg, value, sizeof(cfg->sensor_cfg) - 1);
		} else if (!strcmp(key, "width")) {
			if (parse_u32(value, &u32)) goto invalid;
			cfg->width = u32;
		} else if (!strcmp(key, "height")) {
			if (parse_u32(value, &u32)) goto invalid;
			cfg->height = u32;
		} else if (!strcmp(key, "src_fps")) {
			if (parse_u32(value, &u32)) goto invalid;
			cfg->src_fps = u32;
		} else if (!strcmp(key, "fps")) {
			if (parse_u32(value, &u32)) goto invalid;
			cfg->fps = u32;
		} else if (!strcmp(key, "bitrate")) {
			if (parse_u32(value, &u32)) goto invalid;
			cfg->bitrate = u32;
		} else if (!strcmp(key, "gop")) {
			if (parse_u32(value, &u32)) goto invalid;
			cfg->gop = u32;
		} else if (!strcmp(key, "rtsp_port")) {
			if (parse_u16(value, &u16)) goto invalid;
			cfg->rtsp_port = u16;
		} else if (!strcmp(key, "rtsp_path")) {
			strncpy(cfg->rtsp_path, value, sizeof(cfg->rtsp_path) - 1);
		} else if (!strcmp(key, "ae_bypass")) {
			SET_INT(cfg, ae_bypass, value);
		} else if (!strcmp(key, "ae_mode")) {
			SET_MODE(cfg, ae_mode, value);
		} else if (!strcmp(key, "ae_run_interval")) {
			SET_INT(cfg, ae_run_interval, value);
		} else if (!strcmp(key, "ae_speed")) {
			SET_INT(cfg, ae_speed, value);
		} else if (!strcmp(key, "ae_compensation")) {
			SET_INT(cfg, ae_compensation, value);
		} else if (!strcmp(key, "ae_ev_bias")) {
			SET_INT(cfg, ae_ev_bias, value);
		} else if (!strcmp(key, "ae_exp_min")) {
			SET_INT(cfg, ae_exp_min, value);
		} else if (!strcmp(key, "ae_exp_max")) {
			SET_INT(cfg, ae_exp_max, value);
		} else if (!strcmp(key, "ae_again_min")) {
			SET_INT(cfg, ae_again_min, value);
		} else if (!strcmp(key, "ae_again_max")) {
			SET_INT(cfg, ae_again_max, value);
		} else if (!strcmp(key, "ae_dgain_min")) {
			SET_INT(cfg, ae_dgain_min, value);
		} else if (!strcmp(key, "ae_dgain_max")) {
			SET_INT(cfg, ae_dgain_max, value);
		} else if (!strcmp(key, "ae_ispdgain_min")) {
			SET_INT(cfg, ae_ispdgain_min, value);
		} else if (!strcmp(key, "ae_ispdgain_max")) {
			SET_INT(cfg, ae_ispdgain_max, value);
		} else if (!strcmp(key, "ae_meter_mode")) {
			SET_INT(cfg, ae_meter_mode, value);
		} else if (!strcmp(key, "ae_strategy")) {
			SET_INT(cfg, ae_strategy, value);
		} else if (!strcmp(key, "ae_antiflicker_enable")) {
			SET_INT(cfg, ae_antiflicker_enable, value);
		} else if (!strcmp(key, "ae_antiflicker_freq")) {
			SET_INT(cfg, ae_antiflicker_freq, value);
		} else if (!strcmp(key, "ae_antiflicker_mode")) {
			SET_INT(cfg, ae_antiflicker_mode, value);
		} else if (!strcmp(key, "exp_time") || !strcmp(key, "shutter")) {
			SET_INT(cfg, exp_time, value);
		} else if (!strcmp(key, "again") || !strcmp(key, "iso")) {
			SET_INT(cfg, again, value);
		} else if (!strcmp(key, "dgain")) {
			SET_INT(cfg, dgain, value);
		} else if (!strcmp(key, "ispdgain")) {
			SET_INT(cfg, ispdgain, value);
		} else if (!strcmp(key, "gain_type")) {
			SET_INT(cfg, gain_type, value);
		} else if (!strcmp(key, "iso_num")) {
			SET_INT(cfg, iso_num, value);
		} else if (!strcmp(key, "iso_op")) {
			SET_MODE(cfg, iso_op, value);
		} else if (!strcmp(key, "wb_bypass")) {
			SET_INT(cfg, wb_bypass, value);
		} else if (!strcmp(key, "wb_mode")) {
			SET_MODE(cfg, wb_mode, value);
		} else if (!strcmp(key, "awb_run_interval")) {
			SET_INT(cfg, awb_run_interval, value);
		} else if (!strcmp(key, "awb_enable")) {
			SET_INT(cfg, awb_enable, value);
		} else if (!strcmp(key, "awb_ref_ct")) {
			SET_INT(cfg, awb_ref_ct, value);
		} else if (!strcmp(key, "awb_speed")) {
			SET_INT(cfg, awb_speed, value);
		} else if (!strcmp(key, "awb_high_ct")) {
			SET_INT(cfg, awb_high_ct, value);
		} else if (!strcmp(key, "awb_low_ct")) {
			SET_INT(cfg, awb_low_ct, value);
		} else if (!strcmp(key, "awb_static0")) {
			SET_INT(cfg, awb_static0, value);
		} else if (!strcmp(key, "awb_static1")) {
			SET_INT(cfg, awb_static1, value);
		} else if (!strcmp(key, "awb_static2")) {
			SET_INT(cfg, awb_static2, value);
		} else if (!strcmp(key, "awb_static3")) {
			SET_INT(cfg, awb_static3, value);
		} else if (!strcmp(key, "awb_rg_strength")) {
			SET_INT(cfg, awb_rg_strength, value);
		} else if (!strcmp(key, "awb_bg_strength")) {
			SET_INT(cfg, awb_bg_strength, value);
		} else if (!strcmp(key, "awb_zone_sel")) {
			SET_INT(cfg, awb_zone_sel, value);
		} else if (!strcmp(key, "awb_gain_norm")) {
			SET_INT(cfg, awb_gain_norm, value);
		} else if (!strcmp(key, "awb_natural_cast")) {
			SET_INT(cfg, awb_natural_cast, value);
		} else if (!strcmp(key, "wb_rgain")) {
			SET_INT(cfg, wb_rgain, value);
		} else if (!strcmp(key, "wb_grgain")) {
			SET_INT(cfg, wb_grgain, value);
		} else if (!strcmp(key, "wb_gbgain")) {
			SET_INT(cfg, wb_gbgain, value);
		} else if (!strcmp(key, "wb_bgain")) {
			SET_INT(cfg, wb_bgain, value);
		}
		continue;

invalid:
		fprintf(stderr, "[config] invalid value at %s:%d: %s=%s\n", path, lineno, key, value);
	}

	fclose(fp);
	return 0;
}

static void dump_optional(const char *name, int value)
{
	if (value >= 0)
		printf("[config] %s=%d\n", name, value);
}

void rp_config_dump(const RPConfig *cfg)
{
	printf("[config] sensor_cfg=%s\n", cfg->sensor_cfg);
	printf("[config] preview=%ux%u src_fps=%u encode_fps=%u bitrate=%ukbps gop=%u\n",
	       cfg->width, cfg->height, cfg->src_fps, cfg->fps, cfg->bitrate, cfg->gop);
	printf("[config] rtsp=rtsp://0.0.0.0:%u%s\n", cfg->rtsp_port, cfg->rtsp_path);

	dump_optional("ae_bypass", cfg->ae_bypass);
	dump_optional("ae_mode", cfg->ae_mode);
	dump_optional("ae_run_interval", cfg->ae_run_interval);
	dump_optional("ae_speed", cfg->ae_speed);
	dump_optional("ae_compensation", cfg->ae_compensation);
	dump_optional("ae_ev_bias", cfg->ae_ev_bias);
	dump_optional("ae_exp_range", cfg->ae_exp_min);
	dump_optional("ae_exp_range", cfg->ae_exp_max);
	dump_optional("ae_again_range", cfg->ae_again_min);
	dump_optional("ae_again_range", cfg->ae_again_max);
	dump_optional("ae_ispdgain_range", cfg->ae_ispdgain_min);
	dump_optional("ae_ispdgain_range", cfg->ae_ispdgain_max);
	dump_optional("ae_meter_mode", cfg->ae_meter_mode);
	dump_optional("ae_strategy", cfg->ae_strategy);
	dump_optional("ae_antiflicker_enable", cfg->ae_antiflicker_enable);
	dump_optional("ae_antiflicker_freq", cfg->ae_antiflicker_freq);
	dump_optional("ae_antiflicker_mode", cfg->ae_antiflicker_mode);
	dump_optional("exp_time", cfg->exp_time);
	dump_optional("again/iso", cfg->again);
	dump_optional("dgain", cfg->dgain);
	dump_optional("ispdgain", cfg->ispdgain);
	dump_optional("gain_type", cfg->gain_type);
	dump_optional("iso_num", cfg->iso_num);
	dump_optional("iso_op", cfg->iso_op);
	dump_optional("wb_bypass", cfg->wb_bypass);
	dump_optional("wb_mode", cfg->wb_mode);
	dump_optional("awb_run_interval", cfg->awb_run_interval);
	dump_optional("awb_enable", cfg->awb_enable);
	dump_optional("awb_ref_ct", cfg->awb_ref_ct);
	dump_optional("awb_speed", cfg->awb_speed);
	dump_optional("awb_high_ct", cfg->awb_high_ct);
	dump_optional("awb_low_ct", cfg->awb_low_ct);
	dump_optional("wb_rgain", cfg->wb_rgain);
	dump_optional("wb_grgain", cfg->wb_grgain);
	dump_optional("wb_gbgain", cfg->wb_gbgain);
	dump_optional("wb_bgain", cfg->wb_bgain);
}
