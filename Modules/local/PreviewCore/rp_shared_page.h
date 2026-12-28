#ifndef RP_SHARED_PAGE_H
#define RP_SHARED_PAGE_H

/* Big-core -> little-core vision command half of the shared page.
 * Must match ActionXR/User/shared_page.hpp offsets (Linux -> C906L half @0x80).
 * Physical address 0x8FF00000 is inside the 2 MiB rproc carveout.
 */
#include <stdint.h>

#define RP_SHARED_PAGE_PHYS   0x8FF00000UL
#define RP_VISION_CMD_MAGIC   0x56495331UL  /* "VIS1" */

/* Offsets within RP_SHARED_PAGE_PHYS */
#define RP_CMD_OFF_MAGIC       0x80
#define RP_CMD_OFF_SEQ         0x84
#define RP_CMD_OFF_FOUND       0x88
#define RP_CMD_OFF_DX          0x8C
#define RP_CMD_OFF_DY          0x90
#define RP_CMD_OFF_CX          0x94
#define RP_CMD_OFF_CY          0x98
#define RP_CMD_OFF_AREA        0x9C
#define RP_CMD_OFF_FRAME       0xA0
#define RP_CMD_OFF_TS_MS       0xA8

/* C906L -> Linux half (@0x00), matches ActionXR/User/shared_page.hpp */
#define RP_TELEM_OFF_MAGIC     0x00
#define RP_TELEM_OFF_GYRO      0x18   /* float[3], rad/s */
#define RP_TELEM_OFF_ACCL      0x24   /* float[3], g */
#define RP_TELEM_MAGIC         0x41585231UL  /* "AXR1" */

#endif
