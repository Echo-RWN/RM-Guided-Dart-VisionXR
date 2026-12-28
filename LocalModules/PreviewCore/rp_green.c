#include "rp_green.h"

#include "cvi_sys.h"

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define RP_GREEN_MAX_W 640
#define RP_GREEN_MAX_H 480
#define RP_GREEN_MAX_PIXELS (RP_GREEN_MAX_W * RP_GREEN_MAX_H)
#define RP_GREEN_MAX_COMPS 256
#define RP_GREEN_MAX_CLUSTERS 64

#define RP_GREEN_MIN_GREEN 25
#define RP_GREEN_MIN_BRIGHT 60
#define RP_GREEN_MAX_U 120
#define RP_GREEN_MAX_V 120
#define RP_GREEN_DETECT_SCALE 2
#define RP_GREEN_ROI_MARGIN 30
#define RP_GREEN_ROI_MIN 80
#define RP_GREEN_ROI_MAX 240
#define RP_GREEN_MIN_AREA 1
#define RP_GREEN_MAX_AREA 20000
#define RP_GREEN_CLOSE_RADIUS 0
#define RP_GREEN_CLOSE_ITERS 0
#define RP_GREEN_CLUSTER_DIST 6.0f
#define RP_GREEN_GATE 44.0f
#define RP_GREEN_CENTER_PRIOR 0.10f
#define RP_GREEN_MAX_MISSED 15
#define RP_GREEN_COAST_DAMP 0.9f

typedef struct {
  int valid;
  int root;
  uint32_t x, y, w, h;
  uint32_t area;
  float cx, cy;
  int peak;
  float mean;
  float fill;
  float aspect;
  uint64_t sum_w;
  uint64_t sum_xw;
  uint64_t sum_yw;
  uint64_t sum_score;
} RPGreenRegion;

typedef struct {
  int valid;
  float cx, cy;
  float vx, vy;
  int bw, bh;   /* last accepted bbox size in full-frame pixels */
  int age;
  int missed;
} RPGreenTrack;

static uint8_t g_score[RP_GREEN_MAX_PIXELS];
static uint8_t g_bright[RP_GREEN_MAX_PIXELS];
static uint8_t g_mask[RP_GREEN_MAX_PIXELS];
static uint8_t g_tmp[RP_GREEN_MAX_PIXELS];
static uint32_t g_labels[RP_GREEN_MAX_PIXELS];
static uint32_t g_stack[RP_GREEN_MAX_PIXELS];
static RPGreenRegion g_comps[RP_GREEN_MAX_COMPS];
static RPGreenRegion g_clusters[RP_GREEN_MAX_CLUSTERS];
static RPGreenTrack g_track;
static uint32_t g_frame_index;

#define RP_GREEN_MAP_CACHE 64
typedef struct {
  CVI_U64 phy;
  CVI_U32 len;
  CVI_U8 *vir;
  int used;
} RPGreenMap;

static RPGreenMap g_map_cache[RP_GREEN_MAP_CACHE];
static int g_map_cache_count;
static RPGreenMap g_map_cache_nc[RP_GREEN_MAP_CACHE];
static int g_map_cache_nc_count;

static CVI_U8 *g_overlay_y;
static CVI_U8 *g_overlay_uv;
static CVI_U8 *g_overlay_u;
static CVI_U8 *g_overlay_v;
static CVI_U32 g_overlay_stride0;
static CVI_U32 g_overlay_stride1;
static CVI_U32 g_overlay_stride2;
static CVI_U64 g_overlay_phy0;
static CVI_U64 g_overlay_phy1;
static CVI_U64 g_overlay_phy2;
static CVI_U32 g_overlay_len0;
static CVI_U32 g_overlay_len1;
static CVI_U32 g_overlay_len2;
static int g_overlay_uv_is_vu;

static CVI_U8 *rp_green_map_get(CVI_U64 phy, CVI_U32 len)
{
  if (!phy || len == 0)
    return NULL;

  for (int i = 0; i < g_map_cache_count; i++) {
    if (g_map_cache[i].used && g_map_cache[i].phy == phy &&
        g_map_cache[i].len >= len) {
      return g_map_cache[i].vir;
    }
  }

  if (g_map_cache_count >= RP_GREEN_MAP_CACHE)
    return NULL;

  static int map_debug_printed = 0;
  if (!map_debug_printed) {
    map_debug_printed = 1;
    printf("[green] before mmap phy=%llx len=%u\n",
           (unsigned long long)phy, len);
    fflush(stdout);
  }

  CVI_U8 *vir = (CVI_U8 *)CVI_SYS_MmapCache(phy, len);

  if (!map_debug_printed) {
    map_debug_printed = 1;
    printf("[green] after mmap phy=%llx len=%u vir=%p\n",
           (unsigned long long)phy, len, (void *)vir);
    fflush(stdout);
  }
  if (!vir || vir == (CVI_U8 *)-1)
    return NULL;

  RPGreenMap *m = &g_map_cache[g_map_cache_count++];
  m->phy = phy;
  m->len = len;
  m->vir = vir;
  m->used = 1;
  return vir;
}

static CVI_U8 *rp_green_map_get_noncache(CVI_U64 phy, CVI_U32 len)
{
  if (!phy || len == 0)
    return NULL;

  for (int i = 0; i < g_map_cache_nc_count; i++) {
    if (g_map_cache_nc[i].used && g_map_cache_nc[i].phy == phy &&
        g_map_cache_nc[i].len >= len) {
      return g_map_cache_nc[i].vir;
    }
  }

  if (g_map_cache_nc_count >= RP_GREEN_MAP_CACHE)
    return NULL;

  CVI_U8 *vir = (CVI_U8 *)CVI_SYS_Mmap(phy, len);
  if (!vir || vir == (CVI_U8 *)-1)
    return NULL;

  RPGreenMap *m = &g_map_cache_nc[g_map_cache_nc_count++];
  m->phy = phy;
  m->len = len;
  m->vir = vir;
  m->used = 1;
  return vir;
}

static void overlay_set_pixel(uint32_t width, uint32_t height,
                              int x, int y, int yy, int uu, int vv)
{
  if (x < 0 || y < 0 || (uint32_t)x >= width || (uint32_t)y >= height)
    return;

  if (g_overlay_y)
    g_overlay_y[(size_t)y * g_overlay_stride0 + (size_t)x] = (CVI_U8)yy;

  if (g_overlay_uv) {
    size_t uv_off = (size_t)(y >> 1) * g_overlay_stride1 +
                    (size_t)(x & ~1);
    if (g_overlay_uv_is_vu) {
      g_overlay_uv[uv_off] = (CVI_U8)vv;
      g_overlay_uv[uv_off + 1] = (CVI_U8)uu;
    } else {
      g_overlay_uv[uv_off] = (CVI_U8)uu;
      g_overlay_uv[uv_off + 1] = (CVI_U8)vv;
    }
  } else {
    size_t c_off = (size_t)(y >> 1) * g_overlay_stride1 + (size_t)(x >> 1);
    if (g_overlay_u) g_overlay_u[c_off] = (CVI_U8)uu;
    if (g_overlay_v) g_overlay_v[c_off] = (CVI_U8)vv;
  }
}

static void overlay_hline(uint32_t width, uint32_t height,
                          int x0, int x1, int y, int yy, int uu, int vv)
{
  if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
  for (int x = x0; x <= x1; x++)
    overlay_set_pixel(width, height, x, y, yy, uu, vv);
}

static void overlay_vline(uint32_t width, uint32_t height,
                          int x, int y0, int y1, int yy, int uu, int vv)
{
  if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
  for (int y = y0; y <= y1; y++)
    overlay_set_pixel(width, height, x, y, yy, uu, vv);
}

static void overlay_rect(uint32_t width, uint32_t height,
                         int x, int y, int w, int h,
                         int yy, int uu, int vv)
{
  overlay_hline(width, height, x, x + w - 1, y, yy, uu, vv);
  overlay_hline(width, height, x, x + w - 1, y + h - 1, yy, uu, vv);
  overlay_vline(width, height, x, y, y + h - 1, yy, uu, vv);
  overlay_vline(width, height, x + w - 1, y, y + h - 1, yy, uu, vv);
}

static void overlay_cross(uint32_t width, uint32_t height,
                          int cx, int cy, int r,
                          int yy, int uu, int vv)
{
  overlay_hline(width, height, cx - r, cx + r, cy, yy, uu, vv);
  overlay_vline(width, height, cx, cy - r, cy + r, yy, uu, vv);
}

static void overlay_flush(void)
{
  if (g_overlay_y && g_overlay_phy0)
    CVI_SYS_IonFlushCache(g_overlay_phy0, g_overlay_y, g_overlay_len0);
  if (g_overlay_uv && g_overlay_phy1)
    CVI_SYS_IonFlushCache(g_overlay_phy1, g_overlay_uv, g_overlay_len1);
  if (g_overlay_u && g_overlay_phy1)
    CVI_SYS_IonFlushCache(g_overlay_phy1, g_overlay_u, g_overlay_len1);
  if (g_overlay_v && g_overlay_phy2)
    CVI_SYS_IonFlushCache(g_overlay_phy2, g_overlay_v, g_overlay_len2);
}

static inline int clamp_u8(int v)
{
  if (v < 0) return 0;
  if (v > 255) return 255;
  return v;
}

static uint64_t monotonic_us(void)
{
  struct timespec ts;
  clock_gettime(CLOCK_MONOTONIC, &ts);
  return (uint64_t)ts.tv_sec * 1000000ULL + (uint64_t)ts.tv_nsec / 1000ULL;
}

void rp_green_reset(void)
{
  memset(&g_track, 0, sizeof(g_track));
  g_frame_index = 0;
}

static int build_measure(const VIDEO_FRAME_INFO_S *frame,
                         uint32_t width, uint32_t height,
                         uint32_t roi_x0, uint32_t roi_y0,
                         uint32_t scale, uint32_t dw, uint32_t dh)
{
  const VIDEO_FRAME_S *vf = &frame->stVFrame;
  const uint8_t *y_plane = vf->pu8VirAddr[0];
  if (!y_plane)
    return -1;

  const uint8_t *u_plane = NULL;
  const uint8_t *v_plane = NULL;
  const uint8_t *uv_plane = vf->pu8VirAddr[1];
  int uv_is_vu = 1;

  if (vf->enPixelFormat == PIXEL_FORMAT_NV21) {
    uv_is_vu = 1;
  } else if (vf->enPixelFormat == PIXEL_FORMAT_NV12) {
    uv_is_vu = 0;
  } else if (vf->enPixelFormat == PIXEL_FORMAT_YUV_PLANAR_420) {
    u_plane = vf->pu8VirAddr[1];
    v_plane = vf->pu8VirAddr[2];
    if (!u_plane || !v_plane)
      return -1;
  } else {
    return -2;
  }

  for (uint32_t y = 0; y < dh; y++) {
    uint32_t sy = roi_y0 + y * scale;
    uint32_t uv_y = sy >> 1;
    const uint8_t *yrow = y_plane + (size_t)sy * vf->u32Stride[0];
    const uint8_t *uvrow = NULL;
    if (!u_plane && uv_plane)
      uvrow = uv_plane + (size_t)uv_y * vf->u32Stride[1];

    for (uint32_t x = 0; x < dw; x++) {
      uint32_t sx = roi_x0 + x * scale;
      uint32_t uv_x = sx >> 1;
      int yy = (int)yrow[sx];
      int uu, vv;

      if (u_plane && v_plane) {
        uu = (int)u_plane[(size_t)uv_y * vf->u32Stride[1] + uv_x];
        vv = (int)v_plane[(size_t)uv_y * vf->u32Stride[2] + uv_x];
      } else {
        if (!uvrow)
          return -1;
        uint32_t uv_index = uv_x * 2;
        if (uv_is_vu) {
          vv = (int)uvrow[uv_index];
          uu = (int)uvrow[uv_index + 1];
        } else {
          uu = (int)uvrow[uv_index];
          vv = (int)uvrow[uv_index + 1];
        }
      }

      int gs = 255 - (uu > vv ? uu : vv);
      if (gs < 0) gs = 0;
      if (gs > 255) gs = 255;

      size_t idx = (size_t)y * dw + x;
      g_score[idx] = (uint8_t)gs;
      g_bright[idx] = (uint8_t)yy;
      g_mask[idx] = (yy >= RP_GREEN_MIN_BRIGHT &&
                     uu <= RP_GREEN_MAX_U &&
                     vv <= RP_GREEN_MAX_V) ? 1 : 0;
    }
  }

  return 0;
}

static void build_mask(uint32_t width, uint32_t height)
{
  size_t total = (size_t)width * height;
  for (size_t i = 0; i < total; i++) {
    g_mask[i] = (g_score[i] >= RP_GREEN_MIN_GREEN &&
                 g_bright[i] >= RP_GREEN_MIN_BRIGHT) ? 1 : 0;
  }
}

static void dilate_mask(uint32_t width, uint32_t height, int radius)
{
  /* separable binary dilation: horizontal then vertical */
  for (uint32_t y = 0; y < height; y++) {
    size_t row = (size_t)y * width;
    for (uint32_t x = 0; x < width; x++) {
      int hit = 0;
      int x0 = (int)x - radius;
      int x1 = (int)x + radius;
      if (x0 < 0) x0 = 0;
      if (x1 >= (int)width) x1 = (int)width - 1;
      for (int xx = x0; xx <= x1; xx++) {
        if (g_mask[row + (size_t)xx]) {
          hit = 1;
          break;
        }
      }
      g_tmp[row + x] = (uint8_t)hit;
    }
  }

  for (uint32_t y = 0; y < height; y++) {
    size_t row = (size_t)y * width;
    for (uint32_t x = 0; x < width; x++) {
      int hit = 0;
      int y0 = (int)y - radius;
      int y1 = (int)y + radius;
      if (y0 < 0) y0 = 0;
      if (y1 >= (int)height) y1 = (int)height - 1;
      for (int yy = y0; yy <= y1; yy++) {
        if (g_tmp[(size_t)yy * width + x]) {
          hit = 1;
          break;
        }
      }
      g_mask[row + x] = (uint8_t)hit;
    }
  }
}

static void erode_mask(uint32_t width, uint32_t height, int radius)
{
  /* separable binary erosion: horizontal then vertical */
  for (uint32_t y = 0; y < height; y++) {
    size_t row = (size_t)y * width;
    for (uint32_t x = 0; x < width; x++) {
      int all = 1;
      int x0 = (int)x - radius;
      int x1 = (int)x + radius;
      if (x0 < 0) x0 = 0;
      if (x1 >= (int)width) x1 = (int)width - 1;
      for (int xx = x0; xx <= x1; xx++) {
        if (!g_mask[row + (size_t)xx]) {
          all = 0;
          break;
        }
      }
      g_tmp[row + x] = (uint8_t)all;
    }
  }

  for (uint32_t y = 0; y < height; y++) {
    size_t row = (size_t)y * width;
    for (uint32_t x = 0; x < width; x++) {
      int all = 1;
      int y0 = (int)y - radius;
      int y1 = (int)y + radius;
      if (y0 < 0) y0 = 0;
      if (y1 >= (int)height) y1 = (int)height - 1;
      for (int yy = y0; yy <= y1; yy++) {
        if (!g_tmp[(size_t)yy * width + x]) {
          all = 0;
          break;
        }
      }
      g_mask[row + x] = (uint8_t)all;
    }
  }
}

static void close_mask(uint32_t width, uint32_t height)
{
  for (int it = 0; it < RP_GREEN_CLOSE_ITERS; it++) {
    dilate_mask(width, height, RP_GREEN_CLOSE_RADIUS);
    erode_mask(width, height, RP_GREEN_CLOSE_RADIUS);
  }
}

static int label_components(uint32_t width, uint32_t height, uint32_t *count)
{
  memset(g_labels, 0, (size_t)width * height * sizeof(uint32_t));
  memset(g_comps, 0, sizeof(g_comps));
  *count = 0;

  static const int dxs[8] = {-1, 0, 1, -1, 1, -1, 0, 1};
  static const int dys[8] = {-1, -1, -1, 0, 0, 1, 1, 1};

  for (uint32_t y = 0; y < height; y++) {
    for (uint32_t x = 0; x < width; x++) {
      size_t start = (size_t)y * width + x;
      if (!g_mask[start] || g_labels[start])
        continue;

      if (*count >= RP_GREEN_MAX_COMPS)
        return 0;

      uint32_t label = *count + 1;
      uint32_t top = 0;
      g_stack[top++] = (uint32_t)start;
      g_labels[start] = label;

      RPGreenRegion *r = &g_comps[*count];
      memset(r, 0, sizeof(*r));
      r->valid = 1;
      r->x = x;
      r->y = y;
      r->w = 1;
      r->h = 1;

      while (top) {
        size_t idx = g_stack[--top];
        uint32_t py = (uint32_t)(idx / width);
        uint32_t px = (uint32_t)(idx % width);
        int score = g_score[idx];
        int bright = g_bright[idx];
        uint64_t weight = (uint64_t)(score > 0 ? score : 1) *
                          (uint64_t)(bright > 1 ? bright : 1) / 255ULL;

        r->area++;
        r->sum_w += weight;
        r->sum_xw += weight * px;
        r->sum_yw += weight * py;
        r->sum_score += (uint64_t)score;
        if (score > r->peak) r->peak = score;

        if (px < r->x) r->x = px;
        if (py < r->y) r->y = py;
        if (px > r->x + r->w - 1) r->w = px - r->x + 1;
        if (py > r->y + r->h - 1) r->h = py - r->y + 1;

        for (int k = 0; k < 8; k++) {
          int nx = (int)px + dxs[k];
          int ny = (int)py + dys[k];
          if (nx < 0 || nx >= (int)width || ny < 0 || ny >= (int)height)
            continue;
          size_t nidx = (size_t)ny * width + (size_t)nx;
          if (g_mask[nidx] && !g_labels[nidx]) {
            g_labels[nidx] = label;
            g_stack[top++] = (uint32_t)nidx;
          }
        }
      }

      if (r->area < RP_GREEN_MIN_AREA || r->area > RP_GREEN_MAX_AREA ||
          r->sum_w == 0) {
        r->valid = 0;
      } else {
        r->cx = (float)r->x + (float)(r->w - 1) * 0.5f;
        r->cy = (float)r->y + (float)(r->h - 1) * 0.5f;
        r->mean = (float)r->sum_score / (float)r->area;
        r->fill = (float)r->area / (float)(r->w * r->h);
        r->aspect = (float)(r->w > r->h ? r->w : r->h) /
                    (float)(r->w < r->h ? r->w : r->h);
        (*count)++;
      }
    }
  }

  return 0;
}

static int find_parent(int parent[], int x)
{
  while (parent[x] != x) {
    parent[x] = parent[parent[x]];
    x = parent[x];
  }
  return x;
}

static void merge_components(uint32_t count, uint32_t width, uint32_t height,
                             uint32_t *cluster_count)
{
  int parent[RP_GREEN_MAX_COMPS];
  for (uint32_t i = 0; i < count; i++) parent[i] = (int)i;

  for (uint32_t i = 0; i < count; i++) {
    RPGreenRegion *a = &g_comps[i];
    if (!a->valid) continue;
    for (uint32_t j = i + 1; j < count; j++) {
      RPGreenRegion *b = &g_comps[j];
      if (!b->valid) continue;

      float dc = sqrtf((a->cx - b->cx) * (a->cx - b->cx) +
                       (a->cy - b->cy) * (a->cy - b->cy));
      uint32_t ax2 = a->x + a->w;
      uint32_t ay2 = a->y + a->h;
      uint32_t bx2 = b->x + b->w;
      uint32_t by2 = b->y + b->h;
      uint32_t gap_x = 0, gap_y = 0;
      if (b->x > ax2) gap_x = b->x - ax2;
      if (a->x > bx2) gap_x = a->x - bx2;
      if (b->y > ay2) gap_y = b->y - ay2;
      if (a->y > by2) gap_y = a->y - by2;

      if (dc <= RP_GREEN_CLUSTER_DIST ||
          (gap_x <= RP_GREEN_CLUSTER_DIST &&
           gap_y <= RP_GREEN_CLUSTER_DIST)) {
        int ra = find_parent(parent, (int)i);
        int rb = find_parent(parent, (int)j);
        if (ra != rb) parent[rb] = ra;
      }
    }
  }

  memset(g_clusters, 0, sizeof(g_clusters));
  *cluster_count = 0;

  for (uint32_t i = 0; i < count; i++) {
    RPGreenRegion *c = &g_comps[i];
    if (!c->valid) continue;
    int root = find_parent(parent, (int)i);

    int slot = -1;
    for (uint32_t k = 0; k < *cluster_count; k++) {
      if (g_clusters[k].valid && g_clusters[k].root == root) {
        slot = (int)k;
        break;
      }
    }

    if (slot < 0) {
      if (*cluster_count >= RP_GREEN_MAX_CLUSTERS)
        continue;
      slot = (int)(*cluster_count)++;
      memset(&g_clusters[slot], 0, sizeof(g_clusters[slot]));
      g_clusters[slot].valid = 1;
      g_clusters[slot].root = root;
    }

    RPGreenRegion *cl = &g_clusters[slot];
    if (cl->area == 0) {
      cl->x = c->x;
      cl->y = c->y;
      cl->w = c->w;
      cl->h = c->h;
    } else {
      uint32_t x2 = c->x + c->w;
      uint32_t y2 = c->y + c->h;
      if (c->x < cl->x) cl->x = c->x;
      if (c->y < cl->y) cl->y = c->y;
      if (x2 > cl->x + cl->w) cl->w = x2 - cl->x;
      if (y2 > cl->y + cl->h) cl->h = y2 - cl->y;
    }
    cl->area += c->area;
    cl->sum_w += c->sum_w;
    cl->sum_xw += c->sum_xw;
    cl->sum_yw += c->sum_yw;
    cl->sum_score += c->sum_score;
    if (c->peak > cl->peak) cl->peak = c->peak;
  }

  /* Finalize clusters: restore bbox, derive center from bbox, keep score data. */
  for (uint32_t k = 0; k < *cluster_count; k++) {
    RPGreenRegion *cl = &g_clusters[k];
    if (!cl->valid || cl->sum_w == 0) {
      cl->valid = 0;
      continue;
    }
    cl->cx = (float)cl->x + (float)(cl->w - 1) * 0.5f;
    cl->cy = (float)cl->y + (float)(cl->h - 1) * 0.5f;
    cl->mean = (float)cl->sum_score / (float)cl->area;
    cl->fill = (float)cl->area / (float)(cl->w * cl->h);
    cl->aspect = (float)(cl->w > cl->h ? cl->w : cl->h) /
                 (float)(cl->w < cl->h ? cl->w : cl->h);
  }

  (void)width;
  (void)height;
}

static float score_cluster(const RPGreenRegion *c,
                           uint32_t width, uint32_t height,
                           uint32_t roi_x0, uint32_t roi_y0, uint32_t scale,
                           int predicted, float px, float py,
                           int track_age)
{
  /* Convert grid-local center to full-frame pixel coordinates. */
  float fcx = (float)roi_x0 + c->cx * (float)scale;
  float fcy = (float)roi_y0 + c->cy * (float)scale;

  float diag = sqrtf((float)width * width + (float)height * height);
  float center_dist = sqrtf((fcx - (float)width / 2.0f) *
                                (fcx - (float)width / 2.0f) +
                            (fcy - (float)height / 2.0f) *
                                (fcy - (float)height / 2.0f)) / diag;

  float s = 0.0f;
  s += logf(1.0f + (float)c->area) * 0.55f;
  s += (float)c->peak / 50.0f;
  s += c->mean / 80.0f;
  s += c->fill * 0.8f;
  if (c->aspect > 2.0f) s -= (c->aspect - 2.0f) * 1.2f;
  s += RP_GREEN_CENTER_PRIOR * (1.0f - center_dist);

  if (predicted) {
    float d = sqrtf((fcx - px) * (fcx - px) +
                    (fcy - py) * (fcy - py));
    if (d <= RP_GREEN_GATE) {
      s += 3.0f * (1.0f - d / RP_GREEN_GATE);
      s += (track_age < 20 ? track_age : 20) * 0.05f;
    } else {
      s -= 2.0f;
    }
  }

  return s;
}

/* Inertial coasting while the target is missed: advance the track by its
   last velocity each frame with damping, so the ROI and the smoothing
   prediction (both derived from g_track) follow fast motion together. */
static void rp_green_track_coast(void)
{
  g_track.cx += g_track.vx * 0.005f;
  g_track.cy += g_track.vy * 0.005f;
  g_track.vx *= RP_GREEN_COAST_DAMP;
  g_track.vy *= RP_GREEN_COAST_DAMP;
  g_track.missed++;
  if (g_track.missed > RP_GREEN_MAX_MISSED)
    memset(&g_track, 0, sizeof(g_track));
}

int rp_green_detect(const VIDEO_FRAME_INFO_S *frame, RPGreenResult *out,
                    int draw_overlay)
{
  if (!out)
    return -1;
  memset(out, 0, sizeof(*out));
  out->frame_index = ++g_frame_index;

  static int enter_printed = 0;
  if (!enter_printed) {
    enter_printed = 1;
    write(2, "[green] detect entered\n", 21);
  }

  uint64_t t0 = monotonic_us();

  if (!frame)
    return -1;

  uint64_t stage1 = 0;

  uint32_t width = frame->stVFrame.u32Width;
  uint32_t height = frame->stVFrame.u32Height;
  if (width == 0 || height == 0 ||
      width > RP_GREEN_MAX_W || height > RP_GREEN_MAX_H)
    return -2;

  /* ROI follows the tracked target at full resolution; fall back to
     full-frame downsampled search whenever no target is tracked. */
  uint32_t roi_x0 = 0, roi_y0 = 0;
  uint32_t scale = RP_GREEN_DETECT_SCALE;
  uint32_t dw = (width + scale - 1) / scale;
  uint32_t dh = (height + scale - 1) / scale;
  if (g_track.valid) {
    /* Dynamic ROI: last accepted bbox + fixed margin, clamped to [MIN, MAX].
       If the required side exceeds MAX, fall back to full-frame scale=2. */
    int need = (g_track.bw > g_track.bh ? g_track.bw : g_track.bh) +
               2 * RP_GREEN_ROI_MARGIN;
    if (need <= RP_GREEN_ROI_MAX) {
      int side = need;
      if (side < RP_GREEN_ROI_MIN) side = RP_GREEN_ROI_MIN;
      float pred_x = g_track.cx + g_track.vx * 0.005f;
      float pred_y = g_track.cy + g_track.vy * 0.005f;
      int cx = (int)(pred_x + 0.5f);
      int cy = (int)(pred_y + 0.5f);
      int half = side / 2;
      int x0 = cx - half;
      int y0 = cy - half;
      if (x0 < 0) x0 = 0;
      if (y0 < 0) y0 = 0;
      if (x0 + side > (int)width) x0 = (int)width - side;
      if (y0 + side > (int)height) y0 = (int)height - side;
      if (x0 < 0) x0 = 0;
      if (y0 < 0) y0 = 0;
      roi_x0 = (uint32_t)x0;
      roi_y0 = (uint32_t)y0;
      scale = 1;
      dw = (uint32_t)side;
      dh = (uint32_t)side;
    }
  }

  {
    VIDEO_FRAME_INFO_S mapped = *frame;
    CVI_U32 len0 = mapped.stVFrame.u32Length[0];
    CVI_U32 len1 = mapped.stVFrame.u32Length[1];
    CVI_U32 len2 = mapped.stVFrame.u32Length[2];

    if (len0 == 0) len0 = mapped.stVFrame.u32Stride[0] * height;
    if (len1 == 0) len1 = mapped.stVFrame.u32Stride[1] * ((height + 1) / 2);
    if (len2 == 0) len2 = mapped.stVFrame.u32Stride[2] * ((height + 1) / 2);

    mapped.stVFrame.pu8VirAddr[0] =
        rp_green_map_get(mapped.stVFrame.u64PhyAddr[0], len0);
    mapped.stVFrame.pu8VirAddr[1] =
        rp_green_map_get(mapped.stVFrame.u64PhyAddr[1], len1);
    mapped.stVFrame.pu8VirAddr[2] =
        rp_green_map_get(mapped.stVFrame.u64PhyAddr[2], len2);

    g_overlay_y = rp_green_map_get_noncache(mapped.stVFrame.u64PhyAddr[0], len0);
    g_overlay_uv = NULL;
    g_overlay_u = NULL;
    g_overlay_v = NULL;
    g_overlay_stride0 = mapped.stVFrame.u32Stride[0];
    g_overlay_stride1 = mapped.stVFrame.u32Stride[1];
    g_overlay_stride2 = mapped.stVFrame.u32Stride[2];
    g_overlay_phy0 = mapped.stVFrame.u64PhyAddr[0];
    g_overlay_phy1 = mapped.stVFrame.u64PhyAddr[1];
    g_overlay_phy2 = mapped.stVFrame.u64PhyAddr[2];
    g_overlay_len0 = len0;
    g_overlay_len1 = len1;
    g_overlay_len2 = len2;

    if (mapped.stVFrame.enPixelFormat == PIXEL_FORMAT_NV21) {
      g_overlay_uv = rp_green_map_get_noncache(mapped.stVFrame.u64PhyAddr[1], len1);
      g_overlay_uv_is_vu = 1;
    } else if (mapped.stVFrame.enPixelFormat == PIXEL_FORMAT_NV12) {
      g_overlay_uv = rp_green_map_get_noncache(mapped.stVFrame.u64PhyAddr[1], len1);
      g_overlay_uv_is_vu = 0;
    } else {
      g_overlay_u = rp_green_map_get_noncache(mapped.stVFrame.u64PhyAddr[1], len1);
      g_overlay_v = rp_green_map_get_noncache(mapped.stVFrame.u64PhyAddr[2], len2);
    }

    for (int plane = 0; plane < 3; plane++) {
      if (mapped.stVFrame.pu8VirAddr[plane] &&
          mapped.stVFrame.u64PhyAddr[plane]) {
        CVI_U32 len = plane == 0 ? len0 : (plane == 1 ? len1 : len2);
        CVI_SYS_IonInvalidateCache(mapped.stVFrame.u64PhyAddr[plane],
                                   mapped.stVFrame.pu8VirAddr[plane], len);
      }
    }

    uint64_t stage0 = monotonic_us();
    int build_ret = build_measure(&mapped, width, height,
                                  roi_x0, roi_y0, scale, dw, dh);
    stage1 = monotonic_us();
    out->convert_us = (uint32_t)(stage1 - stage0);

    if (build_ret != 0) {
      static int build_fail_printed = 0;
      if (!build_fail_printed) {
        build_fail_printed = 1;
        printf("[green] build_measure failed ret=%d fmt=%d compress=%d "
               "p0=%p p1=%p p2=%p stride0=%u stride1=%u stride2=%u\n",
               build_ret,
               (int)frame->stVFrame.enPixelFormat,
               (int)frame->stVFrame.enCompressMode,
               frame->stVFrame.pu8VirAddr[0],
               frame->stVFrame.pu8VirAddr[1],
               frame->stVFrame.pu8VirAddr[2],
               frame->stVFrame.u32Stride[0],
               frame->stVFrame.u32Stride[1],
               frame->stVFrame.u32Stride[2]);
        fflush(stdout);
      }
      return -3;
    }
  }

  close_mask(dw, dh);
  uint64_t stage2 = monotonic_us();
  out->close_us = (uint32_t)(stage2 - stage1);

  uint32_t comp_count = 0;
  label_components(dw, dh, &comp_count);
  uint64_t stage3 = monotonic_us();
  out->label_us = (uint32_t)(stage3 - stage2);
  out->raw_components = comp_count;

  uint32_t cluster_count = 0;
  merge_components(comp_count, dw, dh, &cluster_count);
  out->clusters = cluster_count;

  if ((out->frame_index % 30) == 0) {
    uint32_t mask_count = 0;
    for (uint32_t i = 0; i < dw * dh; i++)
      mask_count += g_mask[i] ? 1 : 0;
    uint32_t max_area = 0;
    for (uint32_t i = 0; i < RP_GREEN_MAX_COMPS; i++)
      if (g_comps[i].area > max_area) max_area = g_comps[i].area;
    printf("[green] dbg frame=%u mask=%u raw=%u cluster=%u max_area=%u "
           "roi=%u,%u,%ux%u scale=%u\n",
           out->frame_index, mask_count, comp_count, cluster_count, max_area,
           roi_x0, roi_y0, dw, dh, scale);
    fflush(stdout);
  }

  int predicted = g_track.valid;
  float px = 0.0f, py = 0.0f;
  if (predicted) {
    px = g_track.cx + g_track.vx * 0.005f;
    py = g_track.cy + g_track.vy * 0.005f;
  }

  int best_index = -1;
  float best_score = 0.0f;
  if (scale == 1) {
    /* ROI locked on target: skip weighted scoring, pick largest area directly. */
    uint32_t best_area = 0;
    for (uint32_t i = 0; i < cluster_count; i++) {
      if (!g_clusters[i].valid) continue;
      if (g_clusters[i].area >= best_area) {
        best_area = g_clusters[i].area;
        best_index = (int)i;
      }
    }
    best_score = (float)best_area;
  } else {
    /* Full-frame search: weighted scoring selects among competing candidates. */
    best_score = -1e9f;
    for (uint32_t i = 0; i < cluster_count; i++) {
      if (!g_clusters[i].valid) continue;
      float s = score_cluster(&g_clusters[i], width, height,
                              roi_x0, roi_y0, scale,
                              predicted, px, py,
                              g_track.age);
      if (s > best_score) {
        best_score = s;
        best_index = (int)i;
      }
    }
  }

  if (best_index >= 0) {
    RPGreenRegion *best = &g_clusters[best_index];
    float best_fx = (float)roi_x0 + best->cx * (float)scale;
    float best_fy = (float)roi_y0 + best->cy * (float)scale;
    int accepted = 0;

    if (!g_track.valid) {
      g_track.valid = 1;
      g_track.cx = best_fx;
      g_track.cy = best_fy;
      g_track.vx = 0.0f;
      g_track.vy = 0.0f;
      g_track.age = 1;
      g_track.missed = 0;
      accepted = 1;
    } else {
      /* Inside ROI (scale==1) the window is already centered on the predicted
         position, so no extra circle gate; full-frame search still needs it. */
      int in_gate = (scale == 1);
      if (!in_gate) {
        float d = sqrtf((best_fx - px) * (best_fx - px) +
                        (best_fy - py) * (best_fy - py));
        in_gate = (d <= RP_GREEN_GATE);
      }
      if (in_gate) {
        float old_cx = g_track.cx;
        float old_cy = g_track.cy;
        const float alpha = 0.55f;
        g_track.cx = alpha * best_fx + (1.0f - alpha) * px;
        g_track.cy = alpha * best_fy + (1.0f - alpha) * py;
        g_track.vx = 0.75f * g_track.vx +
                     0.25f * (g_track.cx - old_cx) / 0.005f;
        g_track.vy = 0.75f * g_track.vy +
                     0.25f * (g_track.cy - old_cy) / 0.005f;
        g_track.age++;
        g_track.missed = 0;
        accepted = 1;
      } else {
        rp_green_track_coast();
      }
    }

    if (accepted) {
      g_track.bw = (int)(best->w * scale);
      g_track.bh = (int)(best->h * scale);
      out->found = 1;
      out->cx = g_track.cx;
      out->cy = g_track.cy;
      out->dx = out->cx - (float)width / 2.0f;
      out->dy = out->cy - (float)height / 2.0f;
      out->area = best->area * scale * scale;
      out->score = best_score;
      out->bbox_x = (float)roi_x0 + best->x * (float)scale;
      out->bbox_y = (float)roi_y0 + best->y * (float)scale;
      out->bbox_w = best->w * (float)scale;
      out->bbox_h = best->h * (float)scale;
    }
  } else if (g_track.valid) {
    rp_green_track_coast();
  }

  if (draw_overlay) {
    static int overlay_before_printed = 0;
    static int overlay_after_printed = 0;
    if (!overlay_before_printed) {
      overlay_before_printed = 1;
      printf("[green] overlay ptr y=%p uv=%p stride0=%u len0=%u "
             "before_center_y=%u\n",
             (void *)g_overlay_y, (void *)g_overlay_uv,
             g_overlay_stride0, g_overlay_len0,
             g_overlay_y ? g_overlay_y[(size_t)(height / 2) * g_overlay_stride0 +
                                       (size_t)(width / 2)] : 999);
      fflush(stdout);
    }

    /* image center: blue cross */
    overlay_cross(width, height, (int)width / 2, (int)height / 2,
                  6, 90, 240, 110);

    if (!overlay_after_printed) {
      overlay_after_printed = 1;
      printf("[green] after_center_y=%u\n",
             g_overlay_y ? g_overlay_y[(size_t)(height / 2) * g_overlay_stride0 +
                                       (size_t)(width / 2)] : 999);
      fflush(stdout);
    }

    /* ROI sampling window: cyan (inset 1px to stay visible at frame edge) */
    {
      int rx = (int)roi_x0 + 1;
      int ry = (int)roi_y0 + 1;
      int rw = (int)(dw * scale) - 2;
      int rh = (int)(dh * scale) - 2;
      if (rw > 2 && rh > 2)
        overlay_rect(width, height, rx, ry, rw, rh, 180, 160, 20);
    }

    if (out->found) {
      /* target box: red, center cross: white */
      overlay_rect(width, height,
                   (int)out->bbox_x, (int)out->bbox_y,
                   (int)out->bbox_w, (int)out->bbox_h,
                   90, 80, 240);
      overlay_cross(width, height,
                    (int)out->cx, (int)out->cy,
                    8, 235, 128, 128);
    }
    overlay_flush();
  }

  out->detect_us = (uint32_t)(monotonic_us() - t0);
  return 0;
}
