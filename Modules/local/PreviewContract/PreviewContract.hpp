#pragma once

// clang-format off
/* === MODULE MANIFEST V2 ===
module_description: Preview 工程的 topic 契约与借用式 H264 access unit
depends: []
standalone: false
=== END MANIFEST === */
// clang-format on

#include <cstddef>
#include <cstdint>

#include "libxr.hpp"

/// @brief XRobot topic 名与 domain 配置（生成代码使用聚合初始化）。
struct PreviewTopicConfig
{
  const char* name{"preview/h264_nal"};
  const char* domain{"vision"};
};

/// @brief 一帧 H264 NAL；data 只在 topic 同步回调期间有效。
struct PreviewH264Unit
{
  const std::uint8_t* data{nullptr};
  std::uint32_t len{0};
  std::uint8_t nal_type{0};
  std::uint8_t frame_end{0};
  std::uint32_t frame_id{0};
  std::uint32_t timestamp_ms{0};
  std::uint16_t width{0};
  std::uint16_t height{0};
  /* Per-frame JSON metadata (dxmeteor format 0x0401), attached on frame_end.
   * Points to static storage owned by the bridge; valid during the callback. */
  const std::uint8_t* meta_json{nullptr};
  std::uint32_t meta_len{0};
};

using PreviewH264TopicPayload = const PreviewH264Unit*;

class PreviewContract
{
 public:
  PreviewContract() = default;
};
