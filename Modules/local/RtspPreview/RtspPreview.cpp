#include "RtspPreview.hpp"

#include <chrono>

extern "C" {
#include "rtsp_bridge.h"
}

RtspPreview::RtspPreview(const PreviewTopicConfig& access_unit, const RtspPreviewConfig& cfg)
    : cfg_(cfg),
      access_unit_domain_(access_unit.domain ? access_unit.domain : "vision"),
      access_unit_topic_(LibXR::Topic::FindOrCreate<PreviewH264TopicPayload>(
          access_unit.name ? access_unit.name : "preview/h264_nal",
          &access_unit_domain_))
{
  if (rtsp_bridge_init(static_cast<uint16_t>(cfg_.port),
                       static_cast<uint32_t>(cfg_.fps)) != 0)
  {
    XR_LOG_ERROR("[rtsp] init failed\n");
    return;
  }

  access_unit_cb_ = LibXR::Topic::Callback::Create(OnAccessUnit, this);
  access_unit_topic_.RegisterCallback(access_unit_cb_);
  running_.store(true);
  poll_thread_ = std::thread(&RtspPreview::PollThread, this);
  XR_LOG_INFO("[rtsp] serving rtsp://<board>:%d/live\n", cfg_.port);
}

RtspPreview::~RtspPreview()
{
  running_.store(false);
  if (poll_thread_.joinable())
  {
    poll_thread_.join();
  }
  rtsp_bridge_deinit();
}

void RtspPreview::OnAccessUnit(
    bool in_isr, RtspPreview* self,
    const LibXR::Topic::MessageView<PreviewH264TopicPayload>& message)
{
  (void)in_isr;
  if (self == nullptr || message.data == nullptr || *message.data == nullptr)
  {
    return;
  }

  const PreviewH264Unit& unit = **message.data;
  rtsp_bridge_push(unit.data, unit.len, unit.nal_type, unit.frame_end,
                   unit.timestamp_ms, unit.meta_json, unit.meta_len);
}

void RtspPreview::PollThread(RtspPreview* self)
{
  while (self->running_.load())
  {
    rtsp_bridge_poll();
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
}

void RtspPreview::OnMonitor()
{
  if (!running_.load())
  {
    XR_LOG_ERROR("[rtsp] worker stopped\n");
  }
}
