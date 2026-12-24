#pragma once

// clang-format off
/* === MODULE MANIFEST V2 ===
module_description: XRobot RTSP 预览模块，订阅 H264 NAL topic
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

struct RtspPreviewConfig
{
  int port{8554};
  int fps{30};
};

class RtspPreview
{
 public:
  RtspPreview(const PreviewTopicConfig& access_unit, const RtspPreviewConfig& cfg = {});
  ~RtspPreview();

  RtspPreview(const RtspPreview&) = delete;
  RtspPreview& operator=(const RtspPreview&) = delete;

  void OnMonitor();

 private:
  static void OnAccessUnit(
      bool in_isr, RtspPreview* self,
      const LibXR::Topic::MessageView<PreviewH264TopicPayload>& message);
  static void PollThread(RtspPreview* self);

  RtspPreviewConfig cfg_{};
  LibXR::Topic::Domain access_unit_domain_;
  LibXR::Topic access_unit_topic_{};
  LibXR::Topic::Callback access_unit_cb_{};
  std::thread poll_thread_{};
  std::atomic<bool> running_{false};
};
