"""Build two local Windows ZIPs. No Git writes or network operations."""
import argparse
import hashlib
import json
import os
import re
import subprocess
import zipfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
BUILD = ROOT / "builds/portable-release"
ENGINE = ROOT / "third_party/libmpv/indexed"
FFMPEG = ROOT / "third_party/ffmpeg/bin"


def source_files():
    # Repack from a development archive without requiring its original .git.
    if (ROOT / ".git").exists():
        raw = subprocess.check_output(["git", "ls-files", "-z"], cwd=ROOT)
        paths = set(raw.decode().rstrip("\0").split("\0"))
    else:
        paths = set((ROOT / "source-files.txt").read_text("utf-8").splitlines())
    paths.update(["tools/package_windows.py", "tools/PortableLauncher.cpp"])
    paths.update(p.relative_to(ROOT).as_posix() for p in (ROOT / "third_party/notices").glob("*.txt"))
    for path in sorted(paths):
        item = (ROOT / path).resolve()
        if not item.is_relative_to(ROOT) or item.relative_to(ROOT).as_posix() != path:
            raise ValueError(path)
        if path.startswith(("builds/", "dist/", ".git/")) or item.suffix.lower() in (
                ".exe", ".dll", ".zip", ".mov", ".mp4", ".log", ".obj", ".7z"):
            raise ValueError(path)
        yield path, item


def make_zip(target, entries):
    temp = target.with_suffix(".zip.partial")
    with zipfile.ZipFile(temp, "w", zipfile.ZIP_DEFLATED, compresslevel=2) as z:
        for name, data in sorted(entries.items()):
            arc = target.stem + "/" + name
            if isinstance(data, Path):
                z.write(data, arc)
            else:
                z.writestr(arc, data)
    with zipfile.ZipFile(temp) as z:
        bad = z.testzip()
        if bad:
            raise ValueError(bad)
    temp.replace(target)
    print(target, target.stat().st_size, flush=True)
    with target.open("rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest() + "  " + target.name


def package(qt):
    version = re.search(r"project\(VideoMagic VERSION ([\d.]+)", (ROOT / "CMakeLists.txt").read_text("utf-8"))[1]
    out = ROOT / "dist/packages" / ("v" + version)
    out.mkdir(parents=True, exist_ok=True)
    base = "VideoMagic-v" + version
    source = dict(source_files())
    dev = dict(source)
    dev["source-files.txt"] = "\n".join(source) + "\n"
    dev["third_party/libmpv/indexed/libmpv.dll.a"] = ENGINE / "libmpv.dll.a"
    app = {"VideoMagic.exe": BUILD / "VideoMagicLauncher.exe",
           "app/VideoMagic.exe": BUILD / "VideoMagic.exe",
           "app/qt.conf": "[Paths]\nPrefix=.\nPlugins=plugins\n",
           "使用说明.txt": "完整解压到可写目录，双击根目录 VideoMagic.exe。\r\n请保留 app 文件夹。拖入一个视频或按 Ctrl+O 打开。空格播放或暂停，D/F 逐帧，F11 全屏。\r\n本机内测，第三方分发材料尚未完成核对。\r\n"}
    for name, path in source.items():
        if name.startswith(("third_party/notices/", "third_party/libmpv/LICENSE", "third_party/libmpv/Copyright")):
            app["licenses/" + path.name] = path
    for name in ["Qt6Core", "Qt6Gui", "Qt6Widgets", "Qt6Concurrent", "Qt6Svg"]:
        app[f"app/{name}.dll"] = qt / f"bin/{name}.dll"
    for plugin in ["platforms/qwindows", "iconengines/qsvgicon", "imageformats/qsvg",
                   "styles/qmodernwindowsstyle"]:
        app[f"app/plugins/{plugin}.dll"] = qt / f"plugins/{plugin}.dll"
    original = json.loads((ENGINE / "runtime-manifest.json").read_text("utf-8-sig"))
    manifest = json.dumps({k: original[k] for k in ("schema", "verified_modules")}, indent=2)
    app["app/runtime-manifest.json"] = dev["third_party/libmpv/indexed/runtime-manifest.json"] = manifest
    for dll in ENGINE.glob("*.dll"):
        app["app/" + dll.name] = dev["third_party/libmpv/indexed/" + dll.name] = dll
    for name in ("ffprobe.exe", "ffmpeg.exe"):
        app["app/tools/ffmpeg/bin/" + name] = dev["third_party/ffmpeg/bin/" + name] = FFMPEG / name
    checks = [make_zip(out / (base + "-Windows-x64.zip"), app),
              make_zip(out / (base + "-Development.zip"), dev)]
    (out / "SHA256SUMS.txt").write_text("\n".join(checks) + "\n", encoding="ascii")


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--qt-root", type=Path, default=Path("E:/Qt"))
    qt_root = parser.parse_args().qt_root.resolve()
    shell = Path(os.environ["SystemRoot"]) / "System32/WindowsPowerShell/v1.0"
    subprocess.run([str(shell / "powershell.exe"), "-NoProfile", "-ExecutionPolicy", "RemoteSigned",
                    "-File", str(ROOT / "tools/Build-VideoMagic.ps1"), "-Portable",
                    "-QtRoot", str(qt_root)], cwd=ROOT, check=True,
                   env=dict(os.environ, PSModulePath=str(shell / "Modules")))
    package(qt_root / "6.11.1/mingw_64")
