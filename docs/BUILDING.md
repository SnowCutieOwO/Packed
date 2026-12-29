# 构建、测试与发布

## 环境

- Windows 10/11 x64
- Visual Studio 2022 Build Tools，包含 MSVC x64 编译器、Windows SDK 与 `vswhere.exe`
- PowerShell 5.1+（仓库脚本在 Windows PowerShell 与 PowerShell 7 下均可运行）
- Python 3.10+（仅端到端冒烟测试需要，无第三方包依赖）
- Git（只需要提交仓库时使用）

## 构建

在仓库根目录执行：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\build.ps1 -Target all
```

构建脚本会依次生成：

1. `build/bin/rcpack.exe`：只用于构建的资源压缩工具；
2. `build/bin/PackedSFX.exe`：自解压引导程序（内嵌压缩后的 7-Zip 引擎）；
3. `build/res/sfx_template.pkr`：压缩后的模板资源；
4. `build/bin/Packed.exe`：制作器（内嵌压缩后的模板）；
5. `dist/Packed.exe` 与 `dist/PackedSFX-template.exe`。

单独构建可用 `-Target sfx` 或 `-Target builder`；`builder` 目标复用 `build/bin/PackedSFX.exe`。

## 构建优化说明

- 主程序与 SFX 共用一套 C++ 源码，开启 `/O1 /GL /Gy /Gw /Zc:inline`，链接时使用 `/LTCG /OPT:REF /OPT:ICF` 并静态链接 CRT，没有额外运行库依赖。
- 编译器调用加入 `/MP`，在 8 核开发机上 `-Target all` 从约 33 秒降到约 17 秒。
- 7-Zip 引擎只在运行时需要：`tools/rcpack.cpp` 用 Windows 自带的 XPRESS 压缩为 `PKR1` 容器，制作器与 SFX 启动时在内存中解压到私有临时目录。制作器不再保存两份原始引擎；原始 `7z.exe + 7z.dll` 约 2.47 MB，压缩后约 1.48 MB，模板与主程序都直接使用压缩资源。
- 制作器当前版本约 2.44 MB，独立的 SFX 模板约 1.82 MB；上一版分别约 6.07 MB 与 2.85 MB。

## 测试

```powershell
python tests\smoke_test.py
```

冒烟测试为真实 GUI 路径：用独立的 `PACKED_DATA_DIR` 启动制作器，点击“开始打包”，启动生成的 SFX，点击“开始”和“完成”，最后逐字节核对解出的中文 UTF-8 文件。测试数据只写入 `build/opt-smoke-test`，不会读写 `dist/PackedData`。

## 发布打包

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tools\package-release.ps1 -Version 1.0.0
```

输出位于 `release/Packed-v1.0.0-win64.zip` 与同名 `.sha256`。压缩包只包含可执行文件、许可证、第三方声明与使用说明，不包含本机 `PackedData` 状态或构建中间文件。发布新版本时可把 zip 上传到 GitHub Releases。

## 持续集成

`.github/workflows/build.yml` 在推送到 `main`、拉取请求和手动运行时使用 `windows-latest` 构建、执行冒烟测试，并上传两个可执行文件作为 CI 产物。

## 仓库约定

- `README.md` 是原始需求说明，保持只读。
- `dist/PackedData` 是本机运行状态，已被 `.gitignore` 排除，提交前应保持未跟踪。
- 不要把 `build/`、`release/`、编辑器文件或崩溃转储提交到仓库。

