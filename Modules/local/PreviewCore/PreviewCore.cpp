#include "PreviewCore.hpp"

#include <csignal>
#include <cstdio>

extern "C" {
#include "preview_bridge.h"
#include "rp_camera.h"
#include "rp_venc.h"
}

static volatile sig_atomic_t g_exit = 0;
static volatile sig_atomic_t g_reload = 0;

static void PreviewSignal(int signo)
{
  if (signo == SIGHUP)
  {
    g_reload = 1;
  }
  else
  {
    g_exit = 1;
  }
}

PreviewCore::PreviewCore(const PreviewTopicConfig& output, const PreviewCoreConfig& cfg)
    : cfg_(cfg), output_domain_(output.domain ? output.domain : "vision"),
      output_topic_(LibXR::Topic::FindOrCreate<PreviewH264TopicPayload>(
          output.name ? output.name : "preview/h264_nal", &output_domain_))
{
  preview_bridge_set_publisher(&PreviewCore::BridgePublish, this);
  running_.store(true);
  worker_ = std::thread(&PreviewCore::Worker, this);
}

PreviewCore::~PreviewCore()
{
  running_.store(false);
  g_exit = 1;
  if (worker_.joinable())
  {
    worker_.join();
  }
  preview_bridge_set_publisher(nullptr, nullptr);
}

void PreviewCore::BridgePublish(const uint8_t* data, uint32_t len, uint8_t nal_type,
                                uint8_t frame_end, uint64_t pts_ms,
                                const uint8_t* meta_json, uint32_t meta_len, void* ctx)
{
  PreviewCore* self = static_cast<PreviewCore*>(ctx);
  if (self == nullptr || data == nullptr || len == 0)
  {
    return;
  }

  PreviewH264Unit unit{};
  unit.data = data;
  unit.len = len;
  unit.nal_type = nal_type;
  unit.frame_end = frame_end;
  unit.frame_id = self->frame_id_.fetch_add(1) + 1;
  unit.timestamp_ms = static_cast<uint32_t>(pts_ms);
  unit.width = static_cast<uint16_t>(self->cfg_.width);
  unit.height = static_cast<uint16_t>(self->cfg_.height);
  unit.meta_json = meta_json;
  unit.meta_len = meta_len;

  PreviewH264TopicPayload payload = &unit;
  self->output_topic_.PublishFromCallback(
      payload,
      LibXR::MicrosecondTimestamp(static_cast<std::uint64_t>(pts_ms) * 1000u),
      false);
}

void PreviewCore::Worker(PreviewCore* self)
{
  RPConfig cfg{};
  if (rp_config_load(RP_DEFAULT_CONFIG_PATH, &cfg) != 0)
  {
    XR_LOG_ERROR("[preview] cannot load %s\n", RP_DEFAULT_CONFIG_PATH);
    self->running_.store(false);
    return;
  }
  cfg.width = static_cast<uint32_t>(self->cfg_.width);
  cfg.height = static_cast<uint32_t>(self->cfg_.height);
  cfg.src_fps = static_cast<uint32_t>(self->cfg_.src_fps);
  cfg.fps = static_cast<uint32_t>(self->cfg_.fps);
  cfg.bitrate = static_cast<uint32_t>(self->cfg_.bitrate);
  cfg.gop = static_cast<uint32_t>(self->cfg_.gop);
  self->running_cfg_ = cfg;

  if (rp_camera_init(&self->running_cfg_) != 0)
  {
    XR_LOG_ERROR("[preview] camera init failed\n");
    self->running_.store(false);
    return;
  }

  signal(SIGINT, PreviewSignal);
  signal(SIGTERM, PreviewSignal);
  signal(SIGHUP, PreviewSignal);

  if (rp_venc_init(&self->running_cfg_) != 0)
  {
    XR_LOG_ERROR("[preview] VENC init failed\n");
    rp_camera_deinit();
    self->running_.store(false);
    return;
  }

  rp_venc_run(&self->running_cfg_, RP_DEFAULT_CONFIG_PATH, &g_exit, &g_reload);
  rp_venc_deinit();
  rp_camera_deinit();
  self->running_.store(false);
}

void PreviewCore::OnMonitor()
{
  if (!running_.load())
  {
    XR_LOG_ERROR("[preview] worker stopped\n");
  }
}
