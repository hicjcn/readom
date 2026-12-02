# 启动链

从「在 Kindle 书库里点一下」到「Android 的 init 跑起来」之间的全部代码。
这一整块是 **GPL-2.0-only**（见 [THIRD_PARTY.md](../THIRD_PARTY.md)）：交接模块是内核模块，
其余程序和它一起分发。

```
handoff/          交接模块 pw3_first_kernel.ko：在原厂内核里把 Readom 的内核和启动参数
                  装进内存，再跳过去。不写分区、不改引导。tests/ 下是 QEMU 夹具
handoff-init/     交接之后那个 PID 1：把原厂挂起路径留在挂起电平上的 PMIC 寄存器
                  （LDO7「keeper」1.8 V→3.2 V、BUCK1 的电源时序）放回去，加载 EPDC
                  驱动并把「正在启动 Android」重画上屏，再原样 exec 存储入口
launcher/         书库里那一下点击实际执行的程序（取锁、轮转日志、写报告区、调安装器）
devicedata/       每次启动现场从原厂系统读设备专属数据（波形、Wi-Fi 校准、存储布局）
profiles/         机型描述，一个 JSON 一款机器
build_module.py   编交接模块
build_launcher.py 编 launcher 和 helper
build_entry.py    把上面这些 + 内核 + 安装器 + 画面压成一个 Readom.sh
```

## 两件决定了这套设计的事

**入口里不含任何设备数据。** 波形、Wi-Fi 校准、MAC 这些每台机器都不一样的东西，一律每次启动
现场读（`devicedata/`），不打进发行件。这是它能开源的前提——否则发出去的就是某一台 Kindle 的
身份。入口的构建回执里有 `contains_device_data: false`，发行清单第 10 步会核它。

**启动镜像要保持不变。** `boot-*.art`/`.oat`/`.vdex` 一变，使用者 `/data` 里所有应用的机器码
就作废，升级后第一次开机要重编译（一个大应用 1–3 分钟，装得多就更久）。所以改 framework 资源
只改值、不加名；每次构建后逐字节比对这几个文件。理由和做法在
[docs/design/release-build.md](../docs/design/release-build.md)。

## 这里的代码怎么测

交接这件事没法在宿主机上验，所以有一套 QEMU 夹具：一个第一级 Linux 加载模块、被拒绝它该拒绝的
东西、再跳到第二级。套件里叫 `handoff-in-qemu` 和 `handoff-client`，要构建机里的 loader 内核。
`launcher/` 和 `devicedata/` 的逻辑有宿主机测试（`user-log`、`device-data`、`launcher-name`、
`launcher-call-sites`、`handoff-start-picture` 等），`tools/run-tests.py --list` 列得全。

## PW4 Wi-Fi 固件 5.15.1.1 的启动试验

[`pw4/prepare_ram_boot.py`](pw4/prepare_ram_boot.py) 从已编译的 `4.1.15` 内核和 Moonshine WFO 原厂 DTB
生成 `zImage`、`test.dtb`、`initramfs.cpio.gz` 与构建回执。它从内核实际的 ELF 和 LZO 载荷核对
解压范围，按实测设置 512 MiB 内存和 initramfs 地址，检查各段避开设备树保留区。initramfs 只有
控制台和一个向串口写出启动标记的 PID 1。

[`pw4/build_abi_probe.py`](pw4/build_abi_probe.py) 另行生成书库诊断脚本。脚本核对固件、机型和
模块哈希，用内置的 ARM 程序调用原厂内核的模块加载与卸载接口，将结果写到 Kindle 用户盘的
`readom-pw4-boot-probe/report.txt`。2026-11-29，探针在上述固件的 Wi-Fi 版 PW4 真机上完成
加载和卸载，并读到 `online_cpus=1`、`possible_cpus=1`。原厂内核启用了 `CONFIG_SMP`。
现有交接模块只接受单核配置和 ATAG，PW4 的物理跳转还要通过 SMP、缓存和设备停机检查。
页表探针由 `--ram-payload` 指定一份已验证的 RAM 工件，核对所需的物理区间在运行中的页表里
是否经过恒等映射。`identity_ranges` 的低三位依次代表内核解压区、initramfs、设备树。
同一台 PW4 的运行态实测得到 `TTBCR=0`、`TTBR0` 属性位 `0x59`、`identity_ranges=7`。
三段均通过 1 MiB 恒等映射检查。

`Readom PW4 Core Test` 在运行态检查通过后，将原厂 `pm_test` 临时设为 `core` 再请求进入挂起。
模块在 `syscore` 回调采样三段映射和 CPU 状态，并返回 `-ECANCELED`，让内核恢复设备。
脚本验证原厂 `pm_test` 设定已恢复，再卸载探针，报告写在 `readom-pw4-core-test/report.txt`。
真机试运行在 `syscore` 回调中读到一个在线 CPU、IRQ 屏蔽位 `0x80` 和 `core_identity_ranges=7`。
挂起调用按预期以 `-ECANCELED` 退出，原来的 `pm_test=none` 已恢复。首版脚本因把 IRQ 屏蔽位
误当成布尔值而给出 `core_test_unresolved`，报告保留原始数值，后续脚本已修正判定。

`Readom PW4 DMA Test` 复用挂起试运行，在同一回调中采集 i.MX6SLL 的时钟门控、USB、USDHC、
DCP 和 PL310 状态。控制器的时钟和 AIPS 桥均开启时才读它的寄存器。控制器状态 `0/1/2/3` 依次
表示未知、时钟已关、观察到空闲、未满足空闲条件。`outer_known_ops` 记录与已知 PL310 回调吻合的
位图。这次测试只读取状态，`dma_cache_sampled` 表示采样完成，不能用作物理跳转的放行条件。
首轮真机采样确认了 PL310 已启用、四个回调均与原厂实现吻合。采样曾在 `CCGR4=0xffffffff`
处提前退出。修正版会记录全部七组，并用 `ccgr_usable` 标出可用的位，只跳过依赖不明确组的
控制器寄存器读取。
修正版真机采样完成了七组读取。EPDC、PXP、SDMA 和 FALCON eMMC 使用的 USDHC2 已关时钟，
DCP 的控制位显示复位和内部时钟门控。USDHC1/3 采样时没有命令或数据活动。USB OTG1 的
`RUN` 已清除，端点状态的合并值仍为 `0x2`。原厂设备树将 CSI 和 LCDIF 标为禁用，实测时钟仍开，
需要核对控制器本身的使能位。这两项观察仍需在物理跳转前解决。

`Readom PW4 Controller Test` 分别采样 USB 的 `ENDPTPRIME`、`ENDPTFLUSH` 和 `ENDPTSTAT`，
并在门控允许时读取 CSI 的采集与 DMA 请求使能位及 LCDIF 的 `RUN`、`MASTER` 位。
报告写在 `readom-pw4-controller-test/report.txt`。`controller_state_sampled` 表示报告采集完成。

首次物理启动另用 `pw4/ram-kernel.config`。在原厂源码副本应用 `pw4/ram-kernel-no-mmc.patch`
和 `pw4/ram-kernel-bd71827.patch`。板级 Wi-Fi 和 PMIC 挂起回调随各自的配置开关关闭，
稳压器仍沿用原厂的 PMIC 中断状态清除顺序。
把配置片段和原厂 `.config` 合并到单独的 `O=`
目录，在该目录运行 `olddefconfig` 和 `zImage`。它关闭块设备、MMC、MTD、Falcon 和模块加载，
保留 ROHM BD71827 稳压器和板载 TI LM3695 前光。用 `prepare_ram_boot.py --frontlight` 验证最终配置并生成镜像。
这个 PID 1 仍写串口标记，并通过 `/sys/class/backlight/bl/brightness` 循环两次低亮到较高亮度，
然后写回刚启动时读到的亮度值。生成原厂探针时，`--kernel-output` 指向原厂构建目录，另外用
`--ram-kernel-output` 指向测试内核构建目录以校验实际的解压范围。

真机控制器报告中，两个 USB 的三组端点寄存器均为零，CSI 采集和 DMA 请求关闭，LCDIF 控制字
为 `0xc0000000`，处于复位与门控。此前 USB 的 `0x2` 在这次采样未出现。
`build_abi_probe.py --stage-payload` 可以把经过校验的镜像打进 `Readom PW4 RAM Staging Test`。
测试通过原厂分配器取得源页，避开目标及内核解压范围，逐页写入并重新计算哈希，随后再采样
挂起回调中的状态。报告写在 `readom-pw4-ram-staging-test/report.txt`。卸载时释放全部源页。

真机装载了 649 页并通过哈希检查，原厂 `pm_test` 已恢复。此轮 USB OTG1 的 `RUN` 已清除，
`ENDPTPRIME` 和 `ENDPTFLUSH` 均为零，`ENDPTSTAT` 为 `0x2`。后续交接必须使用同一次
回调的控制器状态，`handoff_devices_quiet` 在这个状态下为零。物理跳转还需要另行验证缓存与跳转路径。

`pw4/run_qemu_handoff.py` 使用实际生成的 PW4 镜像，在 QEMU Cortex-A9 上运行共用的 ARM 缓存尾部
和物理复制代码。用 GDB 在 zImage 入口及解压后的内核入口停住，逐字节核对 zImage、initramfs、
设备树和解压后的 `Image`，同时验证页表切换、MMU 与缓存位、设备树传参。它也检查缓存仍开启、
复制清单过早结束、物理目标越界和清单计数耗尽时的停机路径。运行需要独立的 PW4 源码和构建目录、
`prepare_ram_boot.py --frontlight` 生成的镜像目录、ARM 工具链、QEMU 和 `gdb-multiarch`。
模拟范围止于解压后的入口。真机使用同一次现场采集的 `handoff_devices_quiet` 和 `handoff_cache_ready`。
后者检查原厂 ARM 页表和缓存属性、PL310 ID、控制位和四个已识别的回调。

`Readom PW4 Handoff Check Test` 还会分配原厂内核上的复制清单、控制页和对齐的 16 KiB 临时页表。
用 `run_qemu_handoff.py --transition-blob` 导出通过模拟的控制页数据，再把报告和二进制分别传给
`build_abi_probe.py --rehearse-handoff` 和 `--transition-blob`。报告与镜像哈希必须吻合。
原厂挂起回调核对清单和控制页，并从活页表复制出新表，只重写控制页所在的 1 MiB 段。
`ram_snapshot_ready` 记录这一次预演的缓存和设备条件。预演从挂起回调返回并释放分配的页，
结果保存到 `readom-pw4-handoff-check-test/report.txt`。真机复核时 `ram_table_checks=255`，
控制页位于原厂 1 MiB 恒等映射中。USB 在挂起前和挂起回调中都没有端点活动，缓存检查也通过。

`build_abi_probe.py --boot-ram` 使用这份真机复核报告生成独立的 `Readom PW4 RAM Start Test`。
它为每一次运行创建目录，进入实际跳转请求之前写入 `ram_boot_requested` 并同步文件系统。
挂起回调临时屏蔽 FIQ，重新检查 OTG1 的 VBUS、端点与运行位，再用原厂 PL310 回调关闭外层缓存。
在确认外层缓存关闭后，ARM 汇编尾部清理内层缓存，切换页表并执行 RAM 跳转。
如果原厂系统恢复，报告会给出未跳原因。`ram_boot_requested` 表示请求已记录，前光或串口标记才说明
RAM 内核进入了 PID 1。RAM 镜像用保留的电源键硬件重启返回原厂系统。
`ram_boot_refusal` 的 `1/2/3/4/5` 分别对应预演条件、CPU 模式、最后一次 USB 检查、
外层缓存关闭读回、最后一次 DCP 检查。已从挂起回调正常返回时，报告还会验证原厂 `pm_test` 恢复。
`readom-pw4-ram-boot-sequence/latest-run.txt` 指向最近一次运行目录，其中的 `attempt-N/report.txt`
保留每一次结果。仅原厂系统已恢复且拒绝原因为 `1`、`3` 或 `5` 时等待 8 秒重试，单次脚本运行最多三次。
原厂系统中的启动脚本正常结束时，同一目录也会写入 `returned.txt`。
若原厂 OTG 控制器仍报告 USB 会话有效，请求会留在原厂系统中等待，最长 12 秒。
到时仍有效会记为 `usb_session_still_active`，跳转前还会检查一次会话和端点状态。
真机首次通过时，单独的尝试目录保留了 `ram_boot_requested`，启动脚本原地中断且未写入
`returned.txt`。设备用户确认同一次出现 PID 1 的两轮前光变化，重启后原厂用户盘重新挂载。
首版单次启动的真机报告显示 `CCGR0=0xffffffff`，启动前未能确认 USB 时钟。保护条件退出，
`pm_test` 已恢复。这次的亮度变化和记录结果未能共同确认 RAM 启动。
随后三次尝试均正常退出。其中后两次 USB 已空闲，DCP 通道使能掩码为 `0xff`，活动位和信号量均为零。
修正后的判定按原厂启动配置核对控制字、上下文指针和多次空闲读回，然后在关闭缓存前再次复核。
真机下一次确认 DCP 已空闲，原厂 USB 驱动也在进入挂起回调前清除了连接状态之外的传输状态。
挂起前的 USB 读数保留供诊断，跳转放行使用挂起回调和关闭缓存前的现场读数。
后续报告的 `OTGSC.BSV=1` 表明控制器在采样时仍将 B 会话视为有效，且接收端点 1 有残留。

Android 内核的 `pw4/android-kernel-baseline.config` 从原厂 `.config` 启用 4.1 已提供的 Android 接口。
用 `merge_config.sh` 和 `olddefconfig` 在独立目录合并配置，沿用 Readom 的软件渲染，关闭
`MXC_GPU_VIV`。配置验证时已交叉编译原厂 Binder、ashmem 和 lowmemorykiller 对象。
原厂 Binder 仍缺 Oreo 所需的多个上下文和 scatter-gather 事务。
接口要求见 [AOSP Binder 文档](https://source.android.com/docs/core/architecture/hidl/binder-ipc)。

`pw4/prepare_android_binder.py` 将 Android Common Oreo MR1 的 Binder 驱动移植到新的 PW4 源码目录，
并逐项核对原厂文件与上游文件的 SHA-256。驱动和分配器已按 PW4 配置通过交叉编译。
`pw4/run_qemu_binder.py` 使用单独的 ARM VExpress 内核，验证三个设备可同时各自注册服务管理器、
32 位协议版本 7，以及两个进程间的 scatter-gather 请求、应答和文件描述符传递。运行通过 134 项事务检查。
上游文件固定在 [Android Common 55cecca35d11](https://android.googlesource.com/kernel/common/+/55cecca35d111ea993d3475d891f70dbb9137a63/drivers/android/)。

模拟内核从 `vexpress_defconfig` 构建。设置 `LOCALVERSION="-pw4-binder-smoke"`，关闭
`LOCALVERSION_AUTO` 和 `MXC_MMA8451`，开启 `BLK_DEV_INITRD`、`RD_GZIP`、`DEVTMPFS`、
`TMPFS`、`PROC_FS`、`ANDROID` 和 `ANDROID_BINDER_IPC`。确认 `ANDROID_BINDER_IPC_32BIT=y`
及 `ANDROID_BINDER_DEVICES="binder,hwbinder,vndbinder"`，再构建 `zImage` 和 `vexpress-v2p-ca9.dtb`。
现代宿主 GCC 编译旧版 DTC 时使用 `HOSTCFLAGS="-O2 -Wall -fcommon"`。

PW4 原厂使用 `mxc_epdc_v2_fb` 模块。这个固件的公开源码缺少模块的 `mxc_epdc_fb_lab126.c`。
`pw4/display-probe.sh` 在原厂系统读取 framebuffer 参数，保存本机原厂模块和哈希到用户盘。
报告用于在 Mac 核对模块符号和版本，脚本不加载模块，也不向屏幕发送刷新请求。
真机读回的模块需要 167 个带版本的符号，其中 166 个与公开源码构建的同版本原厂内核相符。
公开驱动引用 `do_pixel_line` 做灰阶扫描，源码包里没有它的实现或导出。
Android 配置的内核与原厂模块有 69 个符号版本差异，并缺少 `do_pixel_line`，因此需要重新编译模块。

亚马逊的 PW4 5.18.1.1.1 源码包补齐了缺失的 EPDC 源文件及 NEON 灰阶实现。
向 `pw4/prepare_android_binder.py` 加 `--display-source-archive`，指向 `Kindle_src_5.18.1.1.1_4769680023.tar.gz`，
即可在保留 5.15.1.1 EPDC 主文件和固件的前提下补入四个固定哈希的源文件。
EPDC 主文件与 NEON 实现均已在 PW4 Android 配置下分别交叉编译。
源码由 [亚马逊 Kindle 源码归档](https://fireos-eink-src.s3.amazonaws.com/sOWZpneAqEhkBzj4AMF7W8OvtS/index.html) 提供。
同一构建目录先构建 `zImage`，再构建 `drivers/video/fbdev/mxc/mxc_epdc_v2_fb.ko`。
两步都使用 `KCFLAGS="-fno-pic -fno-pie"`，以生成 PW4 ARM 模块加载器支持的重定位。
最终构建的墨水屏模块依赖 166 个内核符号，连同 `module_layout` 的 167 个版本均与同批 `zImage` 匹配。
实际模块只用了加载器识别的 7 种 ARM 重定位。本批内核和屏幕模块仍待真机显示验证。

真机的 framebuffer 是 1072×1448、8 位灰阶、旋转值 3、行步长 1088 字节。
按 5.15.1.1 头文件编译核对，`MXCFB_SEND_UPDATE` 需要 80 字节参数，ioctl 为 `0x4050462e`。
温度字段在偏移 28，抖动和量化字段在偏移 36、40，两个直方图波形字段在末尾的偏移 72、76。
等待更新仍使用 8 字节 marker。共用的 gralloc 根据驱动上报的版本选择刷新请求。
PW3 继续使用 72 字节请求；PW4 使用 80 字节请求、自动测温 `0x1000`，首次移植使用 GC16。
本机原厂波形版本为 `0x41`，包含十种波形。宿主测试覆盖两种请求、PW4 波形版本及错误输入。

`Readom PW4 Collect Board Data` 一次读出当前波形、刷屏几何、前光、输入设备名和用户盘参数。
波形在本机读取两次，内容一致才留存，不随源码或公开安装包分发。用 `epdc-android-contract.patch`
编译驱动后，它从私有 initramfs 读取该波形，验 SHA-256，首次 GC16 更新完成后才上报就绪版本 2。

合并测试沿用 `ram-kernel.config`，再加 `ram-panel-kernel.config`。存储、USB、网络和充电管理驱动
均关闭，只打包本次构建的 EPDC 模块。用 `prepare_ram_boot.py --panel-data` 打包已校验的真机采集目录。
`run_qemu_handoff.py` 对同一个载荷验证复制、解压、校准字段以及交接拒绝路径。用
`build_abi_probe.py --boot-with-live-check` 和匹配的模拟报告生成 `Readom PW4 Combined Test`。
一次点击先在原厂系统检查电量和当前波形，再把原厂读取的两项屏幕校准值写进内存设备树的预定字段。
同一次挂起回调核对复制清单、页表、DMA 和缓存，然后才跳转。原厂日志在 `readom-pw4-combined-test/`。
RAM 里的 PID 1 检查前光写入和恢复、三个 Binder 上下文、ashmem 映射、EPDC 就绪及一次用户态刷新。
全部通过时显示黑、深灰、浅灰、白四条色带。若能用前光报告失败，会出现两轮由暗变亮且没有色带。
合并试验后通过电源键长按重启回原厂系统。触摸、电源键和存储的采集结果来自原厂系统，
完整 Android 的应用和交互仍需在系统镜像移植后验证。

首次合并真机试验中，第一次自动尝试因控制器状态无法确认而返回原厂系统。第二次核对通过了
屏幕校准和 813 页载荷，记录了 `ram_boot_requested`。本次没有留下 RAM 测试的视觉结果。

需要机器可读回执时，额外应用 `usb-serial-busfreq.patch` 与 `ram-panel-usb-kernel.config`，
打包时传 `--usb-results`。合并 USB 版本只启用外围设备 CDC ACM，块设备、eMMC、网络和 USB
主机仍关闭。PID 1 调用测试后，独立的报告进程通过 `Readom-PW4-Diagnostics` 上报当前步骤、已通过项目
和最终结果。Mac 端使用 `pw4/read_usb_results.py --output <新报告路径>` 接收。
点 `Readom PW4 Combined USB Test` 后在 RAM 系统运行期间接回 Mac，收完回执再重启。
真机在保持测试状态时接线，Mac 未枚举诊断串口。重新启动原厂系统后，USB 用户盘正常挂载。
最近一次报告中屏幕校准和 831 页载荷通过检查。第一次自动尝试在 USB 临界检查返回原厂系统，
第二次记录 `ram_boot_requested`，没有写下原厂脚本的返回记录。当前记录未确认 RAM 用户态是否运行。

原厂 PW4 的 `USB_REX` 路径通过 MAX14656 判断数据接口，由 BD71827 的插线中断唤醒检测工作项。
首版串口测试缺少这条链路。新版 `Readom PW4 USB Data Test` 另应用 `usb-data-detect.patch`，
在保持 BD71827 充电管理关闭的 RAM 配置中轮询原厂检测器。只在识别到有效数据接口时沿用原厂流程
打开 PHY 并启用 USB 数据会话。拔线或接入纯充电器时关闭会话。报告仍由 Mac 接收。
新版真机测试的第一次试跳在 USB 临界检查返回。第二次核对通过 832 页载荷和屏幕校准，并记录
`ram_boot_requested`。重新插线时 Mac 仍无 USB 数据设备，屏幕保留了原厂 Wi-Fi 图标。长按重启后
原厂磁盘恢复挂载。由于新内核没有回传，仍无法确认是否到达 RAM 用户态。

前一版 `Readom PW4 Panel Progress Test` 的真机日志先记录 USB 检查返回，重试后写入
`ram_boot_requested`。同次测试观察到两轮由暗变亮，符合 RAM 用户态的失败信号。没有出现四条色带，
设备随后自动重启，具体失败阶段待确认。

`Readom PW4 Portrait Test` 的真机短闪为 2 次，定位到 Binder 或 ashmem。与真机配置相同的 Binder、
ashmem 和无块设备配置在 ARM VExpress 上通过了同样的用户态检查。原厂系统的 `/proc/printkbuf`
可读，但本次重启后没有回收到这些驱动的错误记录。

`Readom PW4 IPC Test` 的真机短闪为 2 次，确认失败发生在 Binder 节点打开或身份校验。重启后原厂
日志缓冲区未保留这次的诊断字段。

`Readom PW4 Binder Device Test` 的真机短闪仍为 2 次，表示未能从 sysfs 核对到 Binder 的设备号。
设备上的脚本与构建产物逐字节一致。实际载荷的内核包含 Binder 初始化函数和三个设备的配置。

省略 `--usb-results` 生成 `Readom PW4 IPC and Display Test`。测试显式传入三个 Binder 名称，
先从 `/sys/class/misc/<name>/dev` 读取登记的设备号，路径缺失时再查 `/proc/misc`，必要时在 RAM 的
`/dev` 创建字符设备。通过 `initcall_debug` 记录 Binder 初始化返回值。前光亮约 3 秒表示进入 RAM
用户态。IPC 失败时先闪一组，随后继续测墨水屏。四条色带表示实测刷屏通过。短闪次数 1 对应挂载或前光，
2 对应 Binder 登记，3 对应 Binder 节点打开或身份校验，4 对应 Binder 接口，5 对应 ashmem，
6 对应显示驱动或面板就绪，7 对应 framebuffer 映射或刷屏。原厂跳转记录在
`readom-pw4-ipc-display-test/`，失败阶段、目标设备和错误码同时写入 `/dev/kmsg`。
`Readom PW4 Read Boot Log` 可在回到原厂系统后从 `/proc/printkbuf` 导出已保留的诊断字段到
`readom-pw4-boot-log/`。

该版真机的第二次尝试记录了跳转请求，用户观察到前光变化和状态栏图标，始终未出现灰阶色带，约三到
四分钟后重启。`Readom PW4 Display Timeout Test` 改为直接从 initramfs 读取波形，去掉固件用户助手
回退，并在独立进程中执行显示测试。父进程记录最近一步，超过 40 秒仍无结果就报超时。短闪 6 次对应
EPDC 模块加载，7 次对应 framebuffer 模式或面板就绪，8 次对应映射或刷屏。RAM 诊断报告结果后保留约
15 秒供观察，再请求正常重启。原厂跳转记录写入 `readom-pw4-display-timeout-test/`。

真机在此版没有显示色带，也没有观察到显示阶段快闪，重启前观察到两次快闪。旧的单标记等待接口
在标记被取消或已经移出队列时都可能返回成功。`Readom PW4 Refresh Verify Test` 在驱动上报面板
就绪前核对首次刷新标记，随后要求测试帧的标记出现在 EPDC 中断写入的完成列表。仅在找到测试帧
的标记时用两次约 2 秒的长亮报告控制器完成。短闪 6–8 次保留给显示失败。跳转记录写入
`readom-pw4-refresh-verify-test/`。仅用真机观察的色带确认物理面板显示结果。

该版真机的第一次尝试因 USB 临界检查返回原厂系统，第二次验证了 815 页载荷及屏幕校准后记录跳转
请求。同次观察中既没有完成提示的两次长亮，也没有四条色带。回到原厂系统后用户盘正常挂载，另行
保存的 `/proc/printkbuf` 报告也没有 RAM 测试诊断字段。当前真机证据未确认 EPDC 的完成中断或物理
刷新，完整 Android 镜像的安装与启动仍待验证。继续定位需要一次能保留 RAM 内核和 PID 1 日志的
启动记录；测试内核的控制台参数为 `console=ttymxc0,115200`。

### 直接保存 RAM 启动日志

用 `ram-panel-file-kernel.config` 构建独立内核，打包时传 `--panel-data <采集目录> --file-results`，
生成 `Readom PW4 Early Boot Log Test`。原厂脚本在跳转前核对用户 FAT 卷的分区和 8192 字节偏移，
写入并同步本轮测试标记，将卷切到只读。跳转被拒绝时恢复原厂卷的可写挂载。RAM 系统核对 MMC 用户
分区，先只读挂载 FAT，验证标记和输出文件名后才以可写
方式打开同一个文件系统。每次运行在 `readom-pw4-runtime/` 创建唯一的 `.txt`，旧日志保留。

日志在用户盘就绪后开始，写入当前阶段及错误号后同步。还会保存开始和结束时的内核
日志缓冲区，能记录程序启动前已进入缓冲区的消息。如果内核在用户盘可用前停住，这一路径仍没有文件；
原厂一侧的跳转报告在 `readom-pw4-early-boot-test/`。

这条路径先在 ARM VExpress 上用一块虚拟 FAT 盘验证（`file-log-test-v9/`）：写入后同步并重启，
从同一个卷读回本轮日志；没有 `armed.txt` 时 RAM 系统拒绝创建文件；同名输出已存在时保留原文件；
标记格式不对时同样拒绝。对应输出为 `PW4_FILE_LOG_SYNCED`、`PW4_FILE_LOG_UNARMED_REFUSED` 和
`PW4_FILE_LOG_EXISTING_PRESERVED`，读回的文件以 `READOM PW4 PANEL STEP` 开头。标记的 13 字节
格式由 `log-token.h` 单独解析，`test-log-token.c` 覆盖缺换行、CRLF、大小写前缀、非法字符和
第 1–3 次以外的尝试。虚拟盘只证明卷上的读写和拒绝逻辑，不证明 PW4 的 MMC 枚举、原厂 fsp 的
写入可见性或跳转本身；这些仍要等真机运行。

虚拟盘通过后重新打包了真机用的 `Readom PW4 File Log Test`（`file-log-device-v1/`）：
890 页载荷的 QEMU 交接复核六项全过，打包脚本已做 `sh -n`。真机点击后日志写在
`/mnt/us/readom-pw4-runtime/run.XXXXXX-N.txt`，回到原厂系统后直接读取；原厂跳转报告仍在
`readom-pw4-file-log-test/run.*/attempt-*/report.txt`。若仍没有文件，先看该报告有没有
`runtime_log_stock_volume_busy` 或 `runtime_log_arm_failed`，再看 QEMU 复核阶段能否复现。

第一次真机运行（`run.Slhafi`）停在 `runtime_log_stock_volume_busy`：标记已写好、890 页载荷和
屏幕校准已核对，但原厂 vfat 被 fsp 占用，无法 remount ro，因此没有真正跳转，也没有生成
`.txt` 日志。v2 把这一步改成记录 `runtime_log_stock_remount_skipped=<errno>` 后继续：跳转前
仍然 `sync`，挂起回调会冻结用户态；RAM 侧仍先只读挂载、验证标记和文件名，再新建日志。

第二次真机（`run.FxjtDc`）记下 `runtime_log_stock_remount_skipped=127`，随后 thaw 也失败。127 是
`busybox mount` 没有这个 applet，不是卷忙。v3 在 stock 侧依次找 `/bin/mount`、`/usr/bin/mount`、
`/sbin/mount`，把实际使用的后端写成 `stock_mount_backend`；thaw 失败降级为报告行，不再盖掉后面
的 `ram_boot_refusal` 和模块状态。

第三次真机（`run.K1CF2v`）第一次尝试记下 `ram_boot_refusal=1` 并正常返回，第二次记录
`ram_boot_requested` 后没有 `returned.txt`、只留下未搬走的 `.report.*`，记录到原厂发出了跳转请求。
但用户盘里仍没有 `.txt` 日志，屏幕上最后出现 `read-only file system`：原厂卷这次已成功 remount
ro，报告在冻结期间写不进去，所以那几行 `say` 丢失。更关键的是 RAM 侧的分区发现只接受 MMC 主
设备号 179，而 5.15.1.1 的 eMMC 在原厂 `/proc/partitions` 里是 **254**，于是它根本没找到用户
分区。v4 同时接受 179 和 254，仍用 sysfs 的 `dev` 与 `st_rdev` 绑定实际块设备；载荷重新过了
QEMU 交接复核。

第四次真机屏幕上出现两次 `attempt.sh: line 57: can't create .../.report.*: read-only file system`：
报告临时文件本身就在被冻结的用户盘上，remount ro 之后任何 `say`/`unload_probe` 都会报 EROFS。
v5 把工作报告改放到 `/tmp/readom-pw4-report.XXXXXX`，跳转前的 `result=ram_boot_requested` 仍先
发布到用户盘，最终报告由 `cleanup` 在 thaw 之后搬回。这样冻结期间不再写用户盘，`stock_mount_backend`
等行也不会丢。

第五次真机出现 `mv can't preserve ownership of .../report.txt: operation not permitted`：
从 `/tmp` 跨设备 `mv` 到 vfat 时 busybox 试图保留属主，FAT 不支持该操作。v6 改成用 `cat` 把报告
内容写到 `report.txt` 再删临时文件，不再触发 chown。

之后几次真机都稳定复现：第一次 `ram_boot_refusal=3`（USB 检查），第二次 `ram_boot_requested`
后不再返回，`stock_mount_backend=/bin/mount` 也正常，但用户盘没有 `.txt`。为把 RAM 侧失败点带
出来，v7 让 PID 1 在 `start_file_log()` 失败时把最后完成的阶段号和 errno 写回 stock 留下的
`armed.txt`，格式为 `F<stage>-<errno>`。阶段 1 是分区、2 是 loop、3 是只读挂载、4 是目录、
5 是标记、6 是输出名检查、7 是可写 remount、8 是创建文件。重新接回后读这个文件即可定位。

真机报告 `/proc/printkbuf` 不保留 RAM 内核消息，回写标记也没有出现，说明失败不一定在
`start_file_log()` 内部。v8 把文件日志失败的失败信号改成**两组**前光脉冲，每组的次数就是最后
完成的阶段号（1–8），与其他阶段的单组脉冲区分。这样即使不接串口、读不到内核日志，也能从
闪烁组数和每组次数定位。

真机看到两次闪烁，`armed.txt` 仍未回写，最接近的解释是 RAM 侧找用户分区时超时：虚拟盘里
MMC 几百毫秒就绪，真机冷启动可能更久。v9 把这段等待从 2.5 秒延长到 10 秒，其余诊断不变。

真机对两组脉冲的描述仍有歧义，v10 改成更容易数的一种：文件日志失败时先闪 N 次短亮，
隔两秒后给一次约三秒的长亮作为结束标记，N 就是最后完成的阶段号 1–8。

v10 仍未生成日志。复核打包用的原厂设备树后，发现 USDHC2 节点只声明 `falcon_blk`，而日志
内核关闭了 `CONFIG_FALCON`。已启用的原生 SDHCI 驱动无法匹配该节点。`Readom PW4 Native MMC
Log Test` 仅在文件日志的测试设备树里恢复 SoC DTS 原有的原生兼容字符串，标明板载不可移除设备，
连接原厂树已有的固定 1.8 V eMMC I/O 供电。打包及交接复核都会检查这些属性。失败时仍可用前光
标识阶段，文件写入统一经过只读挂载预检和本次标记校验。

这次真机运行（`run.dgdt7F`）第一次因交接检查失败返回原厂，第二次只留下
`ram_boot_requested`。用户重启后原厂系统和 USB 用户盘均可用；`readom-pw4-runtime/` 只有
`armed.txt`，因此还无法确定 RAM 系统执行到了哪一步。

v12 把原生 SDHCI 驱动改成模块。RAM 系统先运行 PID 1 和前光检查，再用独立子进程加载模块，
PID 1 最多等待 10 秒。测试设备树只启用板载 eMMC 的 USDHC 控制器。用户盘准备完成后，
本轮日志会保存内核早期消息以及 Binder 和 EPDC 的结果。超时依赖内核仍能调度 PID 1。

v12 真机运行 `run.5gtrIT` 的两次尝试都校验了 907 页载荷。第一次因 USB 交接检查返回原厂
（`ram_boot_refusal=3`），第二次留下 `ram_boot_requested`。重新挂载后只读到标记
`run.5gtrIT-2`，没有 RAM 日志。随后读取原厂 `/proc/printkbuf`，缓冲区可读，未找到采集脚本
匹配的 Readom 记录。报告保存在
`work/pw4-5.15.1.1/deferred-mmc-test-v12/device-run.5gtrIT/`。

直接在 QEMU 的 i.MX6UL 虚拟板启动 v12 时，先在中断控制器的板级地址差异处触发异常。
将仿真用设备树的 CPU 接口改为虚拟板地址后，GDB 在 `__clk_init()` 捕获到另一次异常。
旧时钟框架在重连孤立时钟时直接使用驱动报告的父源索引。构建后续 RAM 测试内核前应用
`pw4/ram-kernel-clock-parent.patch`，只在索引有效且父源名称可用时匹配。v13 在同一仿真设备树上
通过该阶段，GDB 命中 `rest_init()`。随后仿真停在 GPIO 初始化，i.MX6UL 虚拟板只实现前五组
GPIO。用于真机的 938 页 PW4 载荷通过六项交接复核。

v13 真机运行 `run.YPP8Hg` 第一次由 USB 检查退回，第二次留下跳转请求，未生成 RAM 日志。
仿真继续启动后，在 DDR 初始化失败的路径上发现调频驱动还会调度后台任务，随后访问失效的时钟对象。
`pw4/ram-kernel-busfreq-probe.patch` 将任务调度移到 DDR 初始化成功后。文件日志设备树还禁用了可能
一直等待中断的硬件 RNG 自检。

用临时虚拟板设备树启动到 `/init` 后，确认 ARM 加载器无法解析 v13 和 v15 两个载荷中的
`_GLOBAL_OFFSET_TABLE_`。构建 RAM 内核和全部模块时统一使用 `KCFLAGS="-fno-pic -fno-pie"`。
打包逐一核对模块的强未定义符号是否由该内核的 `vmlinux` 导出，并已确认旧模块会被拒绝。

最终 v17 通过 907 页载荷的六项交接复核。i.MX6UL 虚拟机用单独设备树跳过未模拟的外设后，运行到
`/init` 并加载 SDHCI。虚拟卡在一次 10 秒的控制器超时后才完成枚举，因此将分区等待上限改为
25 秒。用和 PW4 一致的第 10 分区位置和 FAT 偏移，虚拟盘在停止仿真后读回约 25 KB 日志，
内含内核早期消息、`stage=file_log` 和虚拟机缺少前光驱动的错误。该测试验证日志写入和同步。
另一次仿真禁用 EPDC 设备节点，在同一测试内核中加载显示模块，输出 `PW4_EPDC_MODULE_LOAD_OK`。

v17 真机运行 `run.nScnQt` 第一次由 USB 检查退回（`ram_boot_refusal=3`），第二次原厂记录
`ram_boot_requested`。重新挂载时只读到标记 `run.nScnQt-2`，两份原厂报告备份到
`work/pw4-5.15.1.1/early-boot-test-v17/device-run.nScnQt/`。仍缺少从实际交接到 RAM 用户盘
可用之间的真机记录。

`--file-results --storage-only` 生成 `Storage Only - Readom PW4`。这份诊断关闭 PXP
设备和 CPU 深度空闲态，进入 `/init` 后只进行 SDHCI 加载、用户盘校验和日志写入。829 页载荷
通过六项交接复核。i.MX6UL 仿真已从虚拟盘读回 `PASS stage=storage_complete`。
真机的原厂报告在 `readom-pw4-storage-only-test/`，RAM 日志仍写入 `readom-pw4-runtime/`。

按 `docs/design/porting-to-other-models.md` 清点，PW4 的显示契约已由 `EpdcContract.h` 的 PW4
版本覆盖（1072×1448、`FB_ROTATE_CCW`、8 bpp）；`boot/profiles/*.json` 与 `device/amazon/pw4/`
还不能照 PW3 填：PW4 用设备树启动，原厂函数集合不同，密度、分区大小和安装画面尺寸也没有
在真机上量过。真机验证还需要确认 RAM 用户态、屏幕刷新和用于完整启动的板级参数。

## 5.15.1.1 的完整移植入口

上面的 RAM 启动试验之外，5.15.1.1 的完整移植件在：

- 内核补丁与配置：[`../device/amazon/pw4/porting/kernel-5.15.1.1/`](../device/amazon/pw4/porting/kernel-5.15.1.1/)。
  37 个 5.18.1.1.1 补丁按序原样打上，前面加一个 `0000` 补回亚马逊 5.15.1.1 GPL 包漏掉的
  `mxc_epdc_fb_lab126.c` 和 `neon/`；草稿配置补上 5.15 原厂没有的 `ZSMALLOC`/`ZRAM`。
  2026-11-30 已用 5.15.1.1 源码完整编出 `zImage` 和模块。
- 交接模块的固件 profile：[`profiles/pw4-5.15.1.1.json`](profiles/pw4-5.15.1.1.json)。它和
  5.18.1.1.1 的 profile 只差原厂 build string 和三个原厂函数的哈希；哈希必须在 5.15.1.1 真机上
  采，不能从 5.18 抄。
- 采集工具：[`../tools/pw4-stock-functions-probe.sh`](../tools/pw4-stock-functions-probe.sh) 在书库里
  跑，只读，把 `kallsyms.txt` 和三个函数各两页 `/dev/mem` 写到用户盘；
  [`../tools/pw4-profile.py`](../tools/pw4-profile.py) 在电脑上按“到下一个代码符号的距离”切出
  函数体、算 SHA-256，填进 profile。
- 设备侧的门禁：`devicedata.c` 的 PW4 profile 是 `any_firmware`，5.15.1.1 和 5.18.x 用同一份
  板级/存储/归档逻辑；版本由交接模块 profile 的三个函数哈希区分。原厂升级后哈希变了，模块会
  以 E101 拒绝加载。
