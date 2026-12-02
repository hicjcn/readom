# PW4 Android 内核 · 5.15.1.1 版

这是参考版 `device/amazon/pw4/porting/kernel/`（5.18.1.1.1）在 **PW4 原厂 5.15.1.1** 上的移植。
补丁正文和 5.18.1.1.1 那份相同，区别只在源码、配置和原厂包缺的文件，下面逐条写清楚。

- 原厂固件：`5.15.1.1`，`005-juno_150101_moonshine_rex-392498`
- 原厂内核：`Linux 4.1.15-lab126 #1 SMP PREEMPT Fri Feb 10 03:39:26 UTC 2023`，gcc 4.9.1
- GPL 源码：`linux-4.1.15-5.15.1.1.tar.gz`（本仓库不存；构建机放在 `/artifacts/`）
- 板子、CPU、内存划分、设备树、外设和 5.18.1.1.1 是同一台 `amzn,imx6sll-rex`，所以交接计划
  （2G/2G、`0x80000000`、`identity_limit=0xa0000000`）不变。

## 一、和 5.18.1.1.1 的差别

### 1. 原厂 GPL 包缺文件

5.15.1.1 的 `linux-4.1.15.tar.gz` 里 `drivers/video/fbdev/mxc/mxc_epdc_v2_fb.c` 仍然

```c
#include "mxc_epdc_fb_lab126.c"
```

但 `mxc_epdc_fb_lab126.c`、`neon/neon_ops.c`、`neon/Makefile` 不在包里，`mxc/Makefile` 也没有
`obj-$(CONFIG_KERNEL_MODE_NEON) += neon/` 这一行。这是亚马逊打包漏了，不是 5.15 和 5.18 的
真实差异：两份源码里 `mxc_epdc_v2_fb.c`、`epdc_v2_regs.h`、`mxc_epdc_v2_adwbf.c` 逐字节相同。

`patches/0000-pw4-5.15.1.1-restore-files-amazon-left-out.patch` 用 5.18.1.1.1 包里的同一份
文件补齐（`mxc_epdc_fb_lab126.c` 73273 字节，SHA-256 `c158a298…`），并把 `neon/` 加回
`mxc/Makefile`。**先打 0000，再打 0001–0037。**

### 2. 原厂配置

5.15.1.1 的原厂 `.config` 比 5.18.1.1.1 少这些（其余相同）：

| 符号 | 5.15.1.1 | 5.18.1.1.1 | 处理 |
|---|---|---|---|
| `CONFIG_NAMESPACES` 及 `NET_NS`/`PID_NS`/`IPC_NS`/`UTS_NS` | 关 | 开 | 草稿配置打开；`olddefconfig` 生效 |
| `CONFIG_ZSMALLOC` | 关 | 开 | **草稿配置必须显式 `CONFIG_ZSMALLOC=y`**；`ZRAM` 依赖它，不写这一行 `olddefconfig` 会把 `ZRAM` 丢掉，安卓就没有 swap |
| `CONFIG_ZRAM` | 关 | 开 | 草稿配置打开（依赖上一行） |
| `CONFIG_CHECKPOINT_RESTORE` | 关 | 开 | 安卓 8.1 不需要，保持关 |
| `CONFIG_USER_NS` | 关 | 关 | 保持关（参考版的 kconfig 审计也是关） |

`android-4.1-draft.config` 已按上表处理。用 `merge_config.sh` 以**原厂配置为底**合并，
不要用 5.18 的 `config.txt` 当底。

### 3. 补丁

`0001`–`0037` 这 37 个补丁按顺序全部**原样打上**（2026-11-30 在 5.15.1.1 源码上逐个验证），
没有一处需要改正文；只有 `0000` 是 5.15.1.1 新增的补文件补丁。之前单看某一个补丁会报 hunk
失败，是因为 `0033`–`0036` 的 eMMC 改动前后叠在一起、
`0030`/`0031` 依赖 `0028`–`0029` 的上下文；按 series 顺序打就没有冲突。

`0037` 的 zram lz4 依赖 `CONFIG_ZRAM_LZ4_COMPRESS=y`，草稿配置已开。

## 二、构建

构建机需要：

| 东西 | 位置 |
|---|---|
| ARM 交叉编译器 | AOSP `arm-linux-androideabi-4.9`（`arm-linux-androidkernel-*` 入口），例如 `/work/gcc49/bin` |
| 宿主机 gcc | 较新的 gcc 要加 `HOSTCFLAGS=… -fcommon`，否则 `scripts/dtc` 的 `yylloc` 重复定义 |
| `lzop` | 只在 `CONFIG_KERNEL_LZO` 时需要；这里用 gzip，可不要 |

```sh
# 在 PW4 构建容器里（/repo 是仓库，/artifacts 放原厂包和配置）
sh device/amazon/pw4/porting/kernel-5.15.1.1/build.sh
```

脚本做四件事：解包 → 按序打 `patches/*.patch` → `merge_config.sh` 原厂配置 + 草稿配置 →
`make zImage modules`，编译参数带 `KCFLAGS="-fno-pic -fno-pie"`（模块里不能出现
`_GLOBAL_OFFSET_TABLE_`）。

2026-11-30 的构建结果（构建产物留在 `work/pw4-5.15.1.1/android-515-*`）：

| 产物 | 值 |
|---|---|
| `arch/arm/boot/zImage` | 6 648 040 字节，SHA-256 `1a3137e00e3567913979809991ddf598aed56c30e6a41fd95323e274980f1459` |
| `Module.symvers` | SHA-256 `495dc5f383e9ea6128d33522df255e7508184205287a27a5dea8fe328ff8e2fb` |
| `.config` | SHA-256 `fbd842172bf6d62896a7c7f650c782f0b9d356dbf01eb1444ec74afb00eeb526` |
| `include/config/kernel.release` | `4.1.15-lab126-pw4-android81` |
| 关键配置 | `ZSMALLOC=y`、`ZRAM=y`、`ZRAM_LZ4_COMPRESS=y`、`NAMESPACES=y`、`VMSPLIT_3G=y`、`RFKILL=y`、`SECURITY_SELINUX=y`、`USB_CONFIGFS_UEVENT=y` |
| 模块 | `mxc_epdc_v2_fb.ko`、`bcmdhd.ko`、`gt9xx_ts.ko` 等都编出 |
| 错误 | 0 |

## 三、原厂模块 CRC 核对（5.15.1.1 要重做）

参考版第六节“设备 CRC 核对”是在 **5.18.1.1.1** 上做的（3343 个符号引用全部一致）。5.15.1.1
的原厂配置少了 `ZSMALLOC`/`ZRAM`/`NAMESPACES` 等，但这些不影响 `bcmdhd`、`mxc_epdc_v2_fb`、
`gt9xx_ts`、`falcon` 用到的导出符号。仍要按同样方法核对一次：

1. 从设备 `/lib/modules/4.1.15-lab126/` 拷回原厂 `.ko`（只读，见 `Readom Probe 3`）；
2. 读每个 `.ko` 的 `__versions`，和本次构建的 `Module.symvers` 比；
3. vermagic 必须是 `4.1.15-lab126 SMP preempt mod_unload modversions ARMv7 p2v8`。

`work/pw4-5.15.1.1/preflight/*.json` 里已有一次 binder/显示实验的核对（`matched_symbol_versions:
167`），但那是另一棵源码；**这次 37 补丁的 `Module.symvers` 要单独核**。交接模块也对着这份
源码 + 设备配置编，vermagic 一致才加载。

## 四、固件相关的运行期门禁

内核本身不认固件版本；认版本的是交接模块：

- `boot/profiles/pw4-5.15.1.1.json` 的 `stock_functions` 固定 `pm_test_show`、
  `l2c210_flush_all`、`l2c310_disable` 三个函数的字节数和 SHA-256。5.15.1.1 的函数地址和
  代码与 5.18.1.1.1 不同，**必须重新在设备上采**：
  - 书库里运行 `tools/pw4-stock-functions-probe.sh`（只读，写 `/mnt/us/readom-pw4-profile/`）；
  - 把整个目录拷回电脑；
  - `tools/pw4-profile.py --probe <目录> --write` 填进 profile。
- `any_firmware: true` 表示不比较原厂 build string，但板子（`amzn,imx6sll-rex`）和上面三个
  函数体仍然比较；5.18.1.1.1 的哈希对不上，所以不会误装。
- 原厂升级后三个函数的地址/代码可能变，profile 要重采，交接模块会以 E101 拒绝加载。

## 五、下一步

1. 在 5.15.1.1 真机上跑 `tools/pw4-stock-functions-probe.sh`，填好 profile；
2. 用 `boot/build_module.py --profile boot/profiles/pw4-5.15.1.1.json --kernel-source … --kernel-output …`
   对着 5.15.1.1 原厂源码/配置编交接模块，先 `--probe-only`；
3. 按 `device/amazon/pw4/porting/` 的 Jump 流程做第一次真机 PROBE；
4. 原厂模块 CRC 核对（第三节）。

## 六、AOSP 侧（本次不动）

5.15.1.1 和 5.18.1.1.1 是同一台板子、同一套 AOSP 设备树，`device/amazon/pw4/` 和参考版对
`device/amazon/pw3/`（EPDC 契约、gralloc、lights、power、preinit、health、initcheck、sepolicy）
的改动都与固件版本无关。本目录只做**版本相关**的内核和交接层；做系统镜像时从参考仓库
`kindle_android_readom-kpw4` 原样取这些 AOSP 文件即可，不需要为 5.15.1.1 改。

真正随设备走的东西仍然每次启动现场读：EPDC 固件/波形、Wi-Fi 固件与 NVRAM、蓝牙补丁、
面板 VCOM——和 5.18.1.1.1 一样，不进仓库。

## 七、5.15.1.1 真机验证（2026-11-30）

用上面编出的内核 + probe-only/完整模块，在维护者的 PW4（原厂 5.15.1.1）上跑了两轮：

1. **PROBE**（`pw4-probe ... `，模块 `--probe-only`）：
   `RESULT READY`。payload 1804 页、control 8 页、collision 0、footprint verified；
   `pm_test=core` 回调里 `suspend_samples=1`、`resume_samples=1`、`backend result=0`、
   `dcp idle=1`、`usb idle=1`；模块卸载、`pm_test` 恢复 `none`。
2. **JUMP**（同一套载荷，模块去掉 `--probe-only`，`pw4-probe ... jump`）：
   报告停在 `JUMP: committing now; the Android kernel starts and this program does not return`，
   没有 `JUMP RETURNED`、没有 `dmesg-after.txt`，说明提交发生了。测试 initramfs 的 PID 1
   随后跑了（前光脉冲、灰条/文字上屏），约 15 秒后自己重启回原厂系统。

一个已知现象：这次 `/proc/printkbuf` 里的 256 KB 不是内核日志文本，而是 EPDC 帧缓冲/波形一类
的数据。测试 initramfs 初始化 EPDC 后把 `0x9be00000` 的 printk 缓冲覆盖了，所以测试 init 的
日志没留下来；屏幕现象是这次的确认。正式 Android 起来后可以用 `dmesg` 读；如果要保留挂死时的
日志，下一步要把 printk 区从 EPDC 的分配里真正留出来（或在波形/帧缓冲分配前把日志写盘）。

结论：**交接（DTB 代替 ATAG、2G/2G 私有页表、L2 回调、设备停机检查）在 5.15.1.1 上成立，
Android 内核能起来，EPDC 和测试 PID 1 能跑。** 剩下的就是正式 Readom initramfs/AOSP 侧。

## 八、Readom Android 真机启动（2026-12-01）

设备使用者确认，运行原厂固件 5.15.1.1 的 Kindle Paperwhite 第十代，已通过
`Readom PW4 5.15.1.1 Test` 进入 Readom Android 8.1。

- 真机测试包以参考项目 [v1.0.3 发行](https://github.com/zmnqaz/kindle_android_readom/releases/tag/v1.0.3)
  的 Android 用户空间为基础，替换本次重编的 5.15.1.1 内核、引导程序和五个系统内核模块。
  验证了模块内容、权限、SELinux 标签和 ext4 镜像一致性。
- Kindle 从 USB 拷入的载荷离线安装了 512 MiB `system.img` 和 2 GiB `data.img`（数据格式 41）。
  两个镜像都从 Kindle 用户盘读回并通过 SHA-256 校验。
- 首次三轮交接检查均报告多个时钟门仍开启。新版启动脚本保留首次检查时的原厂 Wi-Fi 挂起路径，
  并在交接结果文件中保存原始寄存器值。保持同一次原厂启动时仍可复现拒绝。
  后续安排了完整重启再启动的复测，设备使用者随后确认进入了 Android。
- 成功版启动脚本 SHA-256 为 `f9df754b65e6ddf2950d07d14bee2596972d8a43ba5650ee620accaef9063166`，
  系统载荷 SHA-256 为 `f07f4b2ae95a0b14375f58ecc8676ce28381ff36aebda0138b15cc057e722f4c`。

随后构建并安装了本项目的 `pw4-userdebug` 源码版。真机状态记录为
`system=ready pw4-5.15.1.1-dev` 和 `data=ready 41`，交接预检通过，设备使用者确认可以正常使用。
新版系统镜像 SHA-256 为 `89f78cdf46fbad8581801da6022a84b05a6aea9505d81430dfe11b0bf28b97c9`。
