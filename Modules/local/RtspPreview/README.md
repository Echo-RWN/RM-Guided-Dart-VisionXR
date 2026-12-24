# RtspPreview

## 1. 模块作用

RTSP server for preview H264 topic

<!-- 模块做什么、何时运行：中文一段，英文一段。
     What the Module does and when it runs: a Chinese paragraph, then an English one. -->

## 2. 构造接口

```cpp
RtspPreview(const RtspPreviewConfig& cfg = {}, const PreviewContractTopicConfig& access_unit = {});
```

配置参数 / Configuration:

- `const RtspPreviewConfig& cfg = {}` <!-- 用途 / purpose -->
- `const PreviewContractTopicConfig& access_unit = {}` <!-- 用途 / purpose -->

## 3. Topic

<!-- 发布和订阅的 Topic：名称、类型和用途；没有时写“无 / None”。
     Topics published and subscribed: name, type and purpose; None when there are none. -->

## 4. 配置示例

`xrobot instance add` 按下面的形式写出实例。依赖参数留空，填为 BSP 中用 `XR_REGISTER` 注册的名字或前面实例的 id。

`xrobot instance add` writes the instance in the form below. The dependencies are left empty and take names the BSP registers with `XR_REGISTER` or ids of earlier instances.

```yaml
modules:
  - module: RtspPreview
    id: rtsppreview_0
    args:
      - cfg: '{}'
      - access_unit: '{}'
```

## 5. 依赖与硬件

模块依赖 / Module dependencies:

无 / None

硬件 / Hardware:

无 / None
