#pragma once

// clang-format off
/* === MODULE MANIFEST V2 ===
module_description: OV5647 VI/ISP/VENC core，发布 H264 NAL 到 XRobot topic
depends:
  - local/PreviewContract
=== END MANIFEST === */
// clang-format on

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>

#include "PreviewContract.hpp"
#include "libxr.hpp"

extern "C" {
#include "rp_config.h"
}

struct PreviewCoreConfig
{
  int width{1920};
  int height{1080};
  int src_fps{30};
  int fps{30};
  int bitrate{6000};
  int gop{30};
};

class PreviewCore
{
 public:
  PreviewCore(const PreviewTopicConfig& output, const PreviewCoreConfig& cfg = {});
  ~PreviewCore();

  PreviewCore(const PreviewCore&) = delete;
  PreviewCore& operator=(const PreviewCore&) = delete;

  void OnMonitor();

 private:
  static void BridgePublish(const uint8_t* data, uint32_t len, uint8_t nal_type,
                            uint8_t frame_end, uint64_t pts_ms,
                            const uint8_t* meta_json, uint32_t meta_len, void* ctx);
  static void Worker(PreviewCore* self);

  PreviewCoreConfig cfg_{};
  LibXR::Topic::Domain output_domain_;
  LibXR::Topic output_topic_{};
  RPConfig running_cfg_{};
  std::thread worker_{};
  std::atomic<bool> running_{false};
  std::atomic<uint32_t> frame_id_{0};
};
