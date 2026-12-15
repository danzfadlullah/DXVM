# DXVM

**用于 Mali 的 DirectX 到 Vulkan 转换。** 一个 Vulkan-on-Vulkan ICD，让 DXVK 在 Mali GPU 上运行，面向 Winlator 和 Bannerlator。

[![Release](https://img.shields.io/github/v/release/danzfadlullah/DXVM?label=release)](https://github.com/danzfadlullah/DXVM/releases)
[![License](https://img.shields.io/github/license/danzfadlullah/DXVM?label=license)](LICENSE)
[![Platform](https://img.shields.io/badge/platform-Android%20arm64-555)](docs/device-probe.txt)
[![DXVK](https://img.shields.io/badge/DXVK-3.1.1-478AD6)](https://github.com/doitsujin/dxvk)

[English](README.md) · [Bahasa Indonesia](README.id.md) · **中文** · [العربية](README.ar.md) · [Русский](README.ru.md) · [हिन्दी](README.hi.md)

[这是什么](#这是什么) · [状态](#状态) · [快速开始](#快速开始) · [支持](#支持) · [覆盖范围](#覆盖范围) · [已知限制](#已知限制)

## 这是什么

DXVM 位于 DXVK 和真正的 Mali 驱动之间。它补齐 Mali 未开放的 Vulkan 功能，例如块压缩纹理、clip 与 cull distance、dual-source blend 和 multi-viewport，然后将其余工作转发给驱动。它通过 Mesa X11 WSI 呈现画面（默认软件路径；原生 AHardwareBuffer WSI 可通过 `DXVM_WSI_AHB=1` 选择启用）。

DXVM 不是 Vulkan layer。loader 将它视为 ICD，DXVM 将工作转发给真正的驱动。

![Windows 游戏的 D3D9、D3D11、D3D12 或 OpenGL 调用被转换为 Vulkan，经过 DXVM ICD，最终到达 Mali blob 或 PanVK 驱动](docs/architecture-final.svg)

## 状态

**v0.6.0** 是当前版本（DXVK 2.x/3.x 支持线）。

- **原生同步对象 (v0.5.20)。** `VkSemaphore` 和 `VkFence` 现为 DXVM 自有的 Mesa 对象，其永久同步由下游信号量或栅栏支持（见 `docs/architecture-native-driver.md` 第一阶段）。Mesa WSI 将其临时对象附加到 DXVM 自己的对象上，因此 acquire 信号量可原生信号，手动信号已移除。提交转换转发下游句柄，并丢弃对 WSI 临时对象的等待（其表示已信号）。已在 PanVK (DX9 32/0、DX11 69/3) 和 Mali blob 上验证，与 v0.5.15 基线相比无逐例回归。
- **外部驱动 (PanVK) 支持仍为实验性 (v0.5.20)。** 在 PanVK 下游下，DXVM 现已达到原生基线结果（BCnBench DX9 32/0、DX11 69/3、DX12 93/1），但该路径仍属实验性：BC 纹理与管道创建依赖 DXVM 透传下的 PanVK 原生路径（Mali 专用着色器处理、描述符刷新与 DX9 管道防护仅限于需要的驱动），扩展广播按运行时 Android 允许集过滤以使严格的 Mesa 下游接受设备创建，且 WSI acquire 信号量通过 DXVM 自有的同步对象原生信号。PanVK 专有路径仍可能有粗糙之处（例如进程内首次冷编译较慢）；Mali blob 仍是主要验证目标。
- **旧版 pure 路径已修复（v0.5.18）。** `pure` BCn 路径（CPU 解码至 RGBA8）现可正确处理 BC6H/BC7、奇数尺寸和 3D 上传；BC7 sRGB 视图会落到 sRGB 格式。仅剩 pure 特有的怪癖：`lifecycle`/`image_to_image` 用例失败。
- **BCn 路径选择器（v0.5.17）。** `DXVM_BCN_PATH=full|pure` 选择模拟路径（默认 `full`）。旧别名 `DXVM_BCN_LEGACY=1`（=pure）与 `DXVM_NO_ARRAY_RGBA=1`（=full）仍然有效。
- **数组/3D BCn 纹理默认路由到 RGBA8（v0.5.16）。** Mali blob 对阵列 ASTC 图像的采样读取返回零，且 BC 数组的逐层 SRV 采样在各种形式下均为黑色；因此数组/3D BC 纹理改用解码为 RGBA8 图像（关闭开关 `DXVM_NO_ARRAY_RGBA=1`）。全数组 SRV 采样已验证正确；2D BCn 纹理仍使用完整 ASTC 转码。
- **DX9 不再因 FFP/实例化管线崩溃 (v0.5.15)。** DXVK-D3D9 固定功能管线在实例速率绑定上带有许多占位属性，会使 Mali 编译器崩溃；wrapper 现在会优雅地拒绝这种精确签名（可用 `DXVM_NO_DX9_PIPE_GUARD=1` 关闭），DX9 测试套件因此能够完成，相关用例只是失败而不会导致进程死亡。DX11/DX12 不受影响。
- **DXVK 3.1.1 可在 Mali 上运行。** D3D11 和 D3D9 游戏能够启动、渲染和呈现。已用 [BCnBench](https://github.com/danzfadlullah/BCnBench) x64（DX11 和 DX9）以及 Need for Speed Most Wanted Black Edition（D3D9）验证。
- **BCn 纹理现在能在 Mali 上正确采样（v0.5.14）。** BC 到 ASTC 的端到端采样已通过 BCnBench DX11 验证（BC1/2/3/4/6H/7）。修复：wrapper 在图形绑定前重新发出已跟踪的 uniform-buffer 描述符，以补偿 Mali 驱动在绑定时对描述符的快照。
- **BCn 支持通过 `vkGetPhysicalDeviceFormatProperties2` 上报**，这是 DXVK 2.x/3.x 查询块压缩支持的地方。
- **保留 sRGB BCn 视图。** D3D9 通过 UNORM 资源上的 sampler state 启用 sRGB。ASTC 重写现在同时保留 UNORM 和 sRGB 视图格式，并转换请求的视图，从而恢复 sRGB 解码。
- **维护5 布局查询已模拟。** Mali blob 缺少 DXVK 3.x 对 DIRECT 映射纹理无条件调用的 `vkGetDeviceImageSubresourceLayoutKHR`；wrapper 现在通过临时图像回答该查询。这修复了 Naruto Storm 3 (DX11) 的崩溃。发布包同时经过 strip 并以 `-Os` 构建（约 4.9 MB）。
- **Direct3D 12 可通过 vkd3d-proton 运行。** Mali 上成功创建了 FL 12.1 设备：wrapper 提供了 vkd3d-proton 硬性要求的接口（顶点属性除数、push descriptor、具有 100 万 update-after-bind 限制的描述符索引），并模拟了 push descriptor。已通过 BCnBench DX12 套件验证；该 GPU 仍不支持网格着色器和光线追踪。
- **想亲自验证？** 获取 [BCnBench](https://github.com/danzfadlullah/BCnBench)，即上面用于 DX9/DX11 检查的 BCn 纹理基准测试。
- **默认关闭 `VK_KHR_present_wait`**，因为 Mali blob 在 `vkWaitForPresentKHR` 中会 fault。设置 `NO_PRESENT_WAIT=0` 可重新启用。
- **`vkCmdPipelineBarrier2` 模板面修复**，以及 DXVK 2.x/3.x 所需的更完整的 maintenance5/6 转发。
- **BCn 上传读取走应用自身映射**，staging 缓冲区仅在队列排空后销毁。这消除了 DXVK 3.1.1 中间歇性的纹理损坏与闪烁。
- 已验证的 DXVK 1.10.3 路径仍然可用。

### BCn 模拟路径

DXVM 通过在上传时转换来在不支持 BC 的 Mali 上模拟 BCn 纹理。`DXVM_BCN_PATH` 选择策略（默认 `full`）；旧别名 `DXVM_BCN_LEGACY=1`（= `pure`）和 `DXVM_NO_ARRAY_RGBA=1`（= `full`）继续有效：

| 路径 | 工作原理 | 优点 | 缺点 |
|---|---|---|---|
| `full`（默认） | 每个 BCn 纹理在上传时转码为 ASTC 4x4（BC6H 转为 ASTC HDR）。 | 内存最低（每 4x4 块 16 字节，与 BCn 相同）；原生 ASTC 采样速度；全数组 SRV 采样可正常工作。 | BC 数组的逐层 SRV 采样和 3D 体积采样在 Mali blob 上返回黑色/垃圾值（见已知限制）。 |
| `pure` | 每个 BCn 纹理在 CPU 上解码为 RGBA8（BC6H 为 RGBA16F）；完全不使用 ASTC。 | 解码精确、无转码损失（BC5 边缘伪影消失）；在 ASTC 路径不可用时仍可工作。 | 内存最高（每 4x4 块 64 字节，BC6H 为 128 字节）；仍有旧版路径怪癖（`lifecycle`/`image_to_image` 用例失败）。 |

已验证设备：Mali-G615 MC2（`vendorID 0x13b5`，`deviceID 0xb8a31030`），驱动 `v1.r44p1-01eac0...`，通过 WineVulkan 使用 Vulkan 1.3.247。DXVK 和 HUD 将设备识别为 `DXVM(Mali-G615 MC2) 0.6.0`。

*DXVM 目前仅在上述设备上经过验证。在其他 Mali GPU 或驱动版本上的结果可能不同，应视为实验性；欢迎反馈你的观察结果。*

## 快速开始

1. 从 [Releases](https://github.com/danzfadlullah/DXVM/releases) 下载 `dxvm-v0.6.0.tzst`。
2. 通过应用内的 Wrapper Manager 导入，或将 `usr/` 解压到容器的 imagefs 根目录。
3. 为容器或游戏选择 **DXVM** 作为 Vulkan wrapper。

<details>
<summary>包内容</summary>

```text
usr/lib/libvulkan_wrapper.so
usr/lib/libdxvm_wsi_layer.so        # 不生效；无需 layer 环境变量
usr/lib/libadrenotools.so
usr/lib/lib{file_redirect_hook,hook_impl,main_hook,gsl_alloc_hook}.so
usr/lib/libc++_shared.so
usr/share/vulkan/icd.d/wrapper_icd.aarch64.json
usr/share/vulkan/explicit_layer.d/VkLayer_DXVM_WSI.json
```

</details>

## 支持

| DXVK | D3D9 | D3D11 | D3D12 |
|---|---|---|---|
| 3.1.1 | 已验证 | 已验证 | 已验证 (vkd3d) |
| 1.10.3 | 已验证 | 已验证 | 不支持 |

DXVK 3.1.1 已用 [BCnBench](https://github.com/danzfadlullah/BCnBench) x64 和 NFS Most Wanted 验证。DXVK 1.10.3 保持在其已验证的路径上。

## 覆盖范围

| 方面 | 策略 |
|---|---|
| BC1 到 BC7 | 通过 basisu 路径将 BCn 转码为 4x4 ASTC；旧的 compute shader 路径需通过 `DXVM_BCN_LEGACY=1` 启用 |
| BCn 能力查询 | 将 `vkGetPhysicalDeviceFormatProperties2` 从 BCn 转换为 ASTC，使 DXVK 2.x/3.x 能看到支持 |
| sRGB BCn 视图 | 将 UNORM 图像上的 ASTC sRGB 视图保留为兼容的视图格式 |
| `dualSrcBlend` | 用深拷贝状态重写为 single-source 因子 |
| `fillModeNonSolid` | line 和 point 模式映射为 fill |
| `multiViewport` | 在命令时限制数量 |
| `shaderClipDistance` / `shaderCullDistance` | 向 DXVK 1.10.3 声明（必需），并用打过补丁的 SPIRV-Tools 降级 |
| `VK_EXT_robustness2` | 核心 robustness 加 dummy 资源替换 |
| `VK_KHR_load_store_op_none` | `NONE` 转换为 `DONT_CARE` |
| `VK_KHR_maintenance5/6` | 转发到核心等价项 |
| `VK_KHR_present_wait` | 默认关闭；Mali blob 在 `vkWaitForPresentKHR` 中 fault |
| 呈现 | 默认 Mesa 软件 WSI；原生 AHB WSI 通过 `DXVM_WSI_AHB=1` 选择启用（可能在 DXVK 3.1.1 下冻结 NFS MW）|
| Depth clip | 仅对 DXVK 3.x 模拟；对 DXVK 1.10.3 隐藏，以匹配原始 wrapper |

绝不要向 DXVK 1.10.3 隐藏 clip/cull 功能：当它们为 false 时，DXVK 1.10.3 会拒绝 FL 11_0、10_1 和 10_0。解决办法是降级，而不是移除功能。

参见 [gap matrix](docs/gap-matrix.md) 和 [device probe](docs/device-probe.txt)。

<details>
<summary>环境变量</summary>

Mesa 软件 WSI 默认开启；无需 `DXVM_WSI_AHB`。仅在需要原生 AHB 呈现路径时设置 `DXVM_WSI_AHB=1`。

| 变量 | 取值 | 含义 |
|---|---|---|
| `DXVM_WSI_AHB` | `1`, `0`（默认） | `1` 强制原生 AHB 呈现路径；`0` 或未设置使用 Mesa 软件 WSI |
| `DXVM_BCN_PATH` | `full`（默认）, `pure` | `full`：所有 BCn 纹理转码为 ASTC。`pure`：用 CPU 解码为 RGBA8 |
| `DXVM_BCN_LEGACY` | `1`, `0`（默认） | `1` 使用旧的 compute shader 路径，等同于 `DXVM_BCN_PATH=pure` |
| `DXVM_NO_ARRAY_RGBA` | `1`, `0`（默认） | `1` 强制 `DXVM_BCN_PATH=full` |
| `DXVM_NO_BINDFLUSH` | `1`, `0`（默认） | `1` 跳过 graphics 绑定前的 uniform-buffer 描述符刷新（故障排查开关） |
| `DXVM_BCN_ASTC_DIAG` | `1`, `0`（默认） | `1` 打印 `[BCN-ASTC]` 转码标记 |
| `DXVM_BCN_ARTIFACTS` | `1`, `0`（默认） | `1` 将转码 artifact 写入磁盘 |
| `ADRENOTOOLS_DRIVER_PATH` | 目录或文件路径 | 真实 Vulkan 驱动所在位置：目录或驱动文件本身 |
| `ADRENOTOOLS_DRIVER_NAME` | 驱动文件名，例如 `libvulkan_panvk.so` | `ADRENOTOOLS_DRIVER_PATH` 内的驱动文件名 |
| `ADRENOTOOLS_HOOKS_PATH` | 目录路径 | adrenotools hook 库所在目录 |
| `USE_VVL` | `1`, `0`（默认） | `1` 走被拦截的 Vulkan Validation Layers 路径 |
| `DXVM_LOG_LEVEL` | `error`（默认）, `trace`, `debug`, `verbose`, `all` | wrapper 日志详细程度。未设置即为 `error`；其他值关闭日志 |
| `DXVM_CMD_LOG_LEVEL` | `none`（默认）, `name`, `all` | 命令日志详细程度。`name` 只记录入口名，`all` 连参数一起记录，会明显拖慢帧 |
| `DXVK_HUD` | `0`（默认）, `1`, 或 DXVK HUD 列表 | DXVK 的 HUD 显示。为最大 FPS 保持未设置 |
| `DXVK_LOG_LEVEL` | DXVK 的级别，例如 `none`, `error`, `warn`, `info`, `debug` | DXVK 日志详细程度 |
| `MESA_LOG` | 逗号分隔的 Mesa 调试标志，例如 `wsi` | Mesa 诊断 |
| `MESA_LOG_FILE` | 文件路径 | 接收 Mesa 日志的文件 |

布尔变量只读取 `1` 和 `0`。其他文本或未设置都会保持默认值。

为获得干净的运行，将 Environment Variables 留空。取消设置 `DXVK_HUD`、`DXVK_LOG_LEVEL`、`DXVM_LOG_LEVEL` 和 `DXVM_CMD_LOG_LEVEL`。

不要设置 `VK_INSTANCE_LAYERS`、`VK_LOADER_LAYERS_ENABLE`、`VK_LOADER_LAYERS_ALLOW`、`VK_LOADER_LAYERS_DISABLE` 或 `MESA_VK_WSI_DEBUG`。此构建会在内部处理这些。

为 Mali 稳定性推荐的 `dxvk.conf`：

```ini
dxvk.numCompilerThreads = 1
dxvk.numAsyncThreads = 1
dxvk.enableStateCache = True
```

</details>

<details>
<summary>从源码构建</summary>

仓库包含 DXVM ICD 模块、Mesa 补丁、打包脚本和验证测试。将其应用在 `patches/mesa-revision.txt` 记录的 Mesa 版本之上：

```sh
git clone https://gitlab.freedesktop.org/mesa/mesa
git clone https://github.com/danzfadlullah/DXVM
cd mesa
git checkout 681b4df9a55dd94315f87011ea9a6ec27d3a96bb
git am ../DXVM/patches/mesa-681b4df9/*.patch
# 将打过补丁的 SPIRV-Tools 静态库放到 src/vulkan/dxvm/lib/
# （前置条件见 docs/build.md）

meson setup build-dxvm-android --cross-file ../DXVM/scripts/meson-android-aarch64.txt \
  -Dvulkan-drivers=dxvm -Dgallium-drivers= -Dopengl=false \
  -Dgles1=false -Dgles2=false -Dvulkan-layers= -Dtools= \
  -Dplatforms=android,x11 -Dandroid-stub=true -Dllvm=false \
  -Dplatform-sdk-version=35 -Ddxvm-patched-spirv-tools=true
ninja -C build-dxvm-android src/vulkan/dxvm/libvulkan_wrapper.so
python3 ../DXVM/scripts/package_dxvm.py \
  --so build-dxvm-android/src/vulkan/dxvm/libvulkan_wrapper.so \
  --out dxvm-v0.6.0.tzst
```

主机 smoke 构建以及 entrypoint、dispatch、contract 测试位于 `tests/dxvm/` 和 `scripts/verify_dxvm.sh`。

</details>

## 已知限制

- D3D9 上 BC4 和 BC5（ATI1/ATI2）的验证仍会报告不一致。BCn 到 ASTC 的转码本身已验证正确；差异在 D3D9 的采样和回读路径。
- 通过逐层 SRV 采样的 BCn 纹理数组与 3D 视图仍为黑色；全数组 SRV 采样在 ASTC 路径（v0.5.19 默认）和 RGBA8 路径（`DXVM_BCN_PATH=pure`）上均可正常工作。2D BCn 采样正确。
- 原生 AHB 呈现（`DXVM_WSI_AHB=1`）可能在 DXVK 3.1.1 下冻结 Need for Speed Most Wanted。该游戏请使用默认软件 WSI。
- D3D12 需要 vkd3d-proton，而非 DXVK。

## 分支和发布

- `main`：v0.6.0，DXVK 2.x/3.x 源码线。
- `mesa`：应用了 DXVM 补丁的完整 Mesa 树；用于构建 wrapper。
- 发布标签 `dxvm-v0.6.0` 是当前版本。

## 致谢和许可

移植自 [Mesa](https://gitlab.freedesktop.org/mesa/mesa)、[leegao/bionic-vulkan-wrapper](https://github.com/leegao/bionic-vulkan-wrapper)、SPIRV-Tools 和 Vulkan Loader。DXVM 遵循其上游来源的许可；参见各文件中的 SPDX 头、[LICENSE](LICENSE)，以及 [NOTICE](NOTICE) 中的上游来源和 AI 作者说明。
