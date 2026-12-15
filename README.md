# MagicVideo

VideoMagic 是一款 Windows 桌面视频播放器，支持拖放打开、精确逐帧、像素标点、PNG 和图片序列导出，以及 FFmpeg 转码。

## Windows x64 便携版（本机内测）

将 `VideoMagic-v0.1.0-Windows-x64.zip` 完整解压至可写目录，双击解压后的 **VideoMagic.exe**。保留同级的 `app` 文件夹和运行库。无需安装 Qt 或编译工具。GitHub 自动生成的 Source code 压缩包只包含源码。

## 在已部署的开发电脑上启动

在资源管理器中双击项目根目录的 **`Start-VideoMagic.cmd`**。无需启动 VS Code 或 Qt Creator。启动脚本会检查本机运行文件，随后打开 `dist/VideoMagic/VideoMagic.exe`。

将一个本地视频拖到窗口中，或按 **Ctrl+O** 选择视频。拖动进度条只预览时间，帧号显示“未确认”。按 **D / F** 逐帧后显示精确帧号。暂停并确认画面后可使用“像素标点”。

| 快捷键 | 操作 |
| --- | --- |
| 空格 | 播放或暂停 |
| D / F | 上一帧或下一帧，支持长按 |
| F11 / Esc | 切换全屏或分层退出 |

## 从源码构建

Git 仓库不含可执行文件、测试视频和本机运行库。新电脑需要先准备以下依赖，单独复制 CMD 或下载源码 ZIP 无法直接运行。

1. 安装 Qt 6.11.1 MinGW 64 位版、MinGW 13.1、CMake 和 Ninja。脚本默认使用 `E:\Qt`，可通过 `-QtRoot` 指定安装目录。
2. 将 `ffmpeg.exe` 和 `ffprobe.exe` 放到 `third_party/ffmpeg/bin/`。
3. 将经过验证的定制引擎目录放到 `third_party/libmpv/indexed/`，包括 `libmpv-2.dll`、`libmpv.dll.a`、配套 DLL 和 `runtime-manifest.json`。普通 libmpv 缺少本项目使用的精确定位接口。仓库保留了相对 [mpv 71ebd0840](https://github.com/mpv-player/mpv/tree/71ebd0840) 的[引擎补丁](third_party/libmpv/indexed-mpv.patch)，构建脚本仅编译主程序。
4. 关闭正在运行的日常版，在项目根目录执行以下命令。

```powershell
powershell.exe -NoProfile -ExecutionPolicy RemoteSigned -File .\tools\Build-VideoMagic.ps1
.\Start-VideoMagic.cmd -CheckOnly
```

构建脚本将中间文件放入 `builds/local-release/`，运行文件和校验清单放入 `dist/VideoMagic/`。清单使用本机绝对路径，移动工程或更新依赖后请重新构建。运行时保留 Qt、定制引擎目录和部署目录。若只开发基础播放功能，可使用 CMake 默认的 Qt Multimedia 后端，需安装 Multimedia 和 MultimediaWidgets。

## 本地打包

在准备好上述依赖的开发电脑上，用 Python 3.11 或更高版本运行：

```powershell
python .\tools\package_windows.py --qt-root E:\Qt
```

脚本在 `builds/portable-release` 编译，在 `dist/packages/v0.1.0` 生成便携版、开发备份和 SHA256SUMS.txt。同版本再次打包会更新旧产物。开发备份包含源码、定制引擎二进制和 FFmpeg，另需 Qt 及编译工具，不包含 Git 历史。打包前请核对 Git 跟踪的文件，脚本读取工作区内容，新增源码应先纳入 Git。

ZIP、运行库和构建目录均不提交 Git。两份本机备份均包含第三方二进制，公开发布前仍需补齐并核验对应源代码及分发材料。不要直接将开发备份作为公开发行附件。

## 开发记录

详见[开发进度](doc/开发进度.md)。旧的本机试用版仍可通过启动参数选择，依赖各自的历史构建目录。
