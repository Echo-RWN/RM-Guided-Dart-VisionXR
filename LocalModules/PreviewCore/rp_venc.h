#ifndef RP_VENC_H
#define RP_VENC_H

#include <signal.h>

#include "rp_config.h"

int rp_venc_init(const RPConfig *cfg);
int rp_venc_run(RPConfig *cfg, const char *cfg_path,
                volatile sig_atomic_t *exit_flag,
                volatile sig_atomic_t *reload_flag);
void rp_venc_deinit(void);

#endif
