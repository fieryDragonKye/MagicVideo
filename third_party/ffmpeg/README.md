# VideoMagic FFmpeg 工具说明

## 用途

VideoMagic 使用 FFmpeg 工具完成媒体信息探测，以及后续阶段的视频转码、帧扫描和帧导出：

- `ffprobe.exe`：输出媒体容器、音视频流、分辨率、帧率、时长、码率和可用帧数信息。
- `ffmpeg.exe`：供后续转码、精确帧处理和帧导出阶段使用。

程序通过独立进程调用这些工具，不直接链接 FFmpeg 的 `libavcodec`、`libavformat` 等开发库。

## 当前工具信息

- FFmpeg 版本：`8.0-essentials_build-www.gyan.dev`
- 构建提供方：Gyan.dev
- 编译器：`gcc 15.2.0 (Rev8, Built by MSYS2 project)`
- 上游项目：https://ffmpeg.org/
- Windows 构建页面：https://www.gyan.dev/ffmpeg/builds/
- 本机原先通过 Chocolatey 安装。
- 本项目使用的是从 Chocolatey 实际安装目录复制出的原始二进制，不是 Chocolatey shim。
- 当前工具验证日期：2026-07-18

工作区内路径：

```text
third_party/ffmpeg/bin/ffmpeg.exe
third_party/ffmpeg/bin/ffprobe.exe
```

主要构建配置：

```text
--enable-static
--enable-gpl
--enable-version3
```

由当前配置可确认：

- 这是静态构建。
- 已启用 GPL 组件。
- 已启用 version3。
- 当前构建应按照 GPLv3 相关条件管理。

主要库版本：

| 库 | 版本 |
|---|---|
| libavutil | 60.8.100 |
| libavcodec | 62.11.100 |
| libavformat | 62.3.100 |

## Git 与发布规则

- `ffmpeg.exe` 和 `ffprobe.exe` 不提交到 Git。
- `third_party/ffmpeg/bin/.gitkeep` 提交到 Git，用于保留目录结构。
- 本说明文件应提交到 Git。
- 后续补充的正式许可证文本和分发说明不应被忽略。
- 下载压缩包、解压临时目录和中间文件不提交到 Git。
- 正式发布前必须补充并核对当前构建对应的许可证文本、第三方组件许可和二进制分发义务。
- 发布包中是否携带二进制、许可证、源码获取说明或其他材料，应以正式核对后的许可要求为准。

## 重新获取工具

重新获取时应采用以下流程：

1. 从 Gyan.dev Windows 构建页面获取与项目要求一致的 Windows x64 essentials build。
2. 任何联网或下载操作开始前，先按项目权限规则列出网址、下载内容、许可证、保存位置和完整命令，并取得明确批准。
3. 如通过 Chocolatey 获取，应定位并复制实际安装目录中的原始 `ffmpeg.exe` 和 `ffprobe.exe`，不得复制 shim。
4. 将原始二进制保存到本说明记录的工作区路径，不依赖系统 `PATH`。
5. 分别运行 `ffmpeg.exe -version` 和 `ffprobe.exe -version`，核对版本、提供方、编译器、构建配置及主要库版本。
6. 记录获取日期、实际版本和校验信息，并在发布前完成许可证核对。

二进制来源和版本发生变化时，必须同步更新本说明。
