# XR872 SDK 继承说明

本文固定 `voice-buddy` 使用的 XR872 SDK 来源、编译器和接入边界，供后续
同事在 Windows 或 CI 中复用。

## SDK 镜像

- 继承仓库：<https://gitee.com/matrix_python/xr872-vb.git>
- 上游仓库：<https://gitee.com/wukongyishuihan/xradio-skylark-sdk.git>
- 当前导入版本：`16624d54180928ce0cad083345273caee232ece3`
- 芯片配置：`xr872`，HOSC `24 MHz`

`xr872-vb` 是独立的供应商 SDK 镜像。`voice-buddy/sdk/` 仍然只放设备无关
的公共抽象，`products/xr-buddy/` 放 XR872 平台接入和产品代码。不要把供应商
SDK 的芯片头文件或寄存器逻辑复制进公共层。

## 编译器

验证过的工具链是仓库内的
`tools/xpack-arm-none-eabi-gcc-10.3.1-xr872-min.zip`，解压后的 `bin` 目录
作为 `CC_DIR`。压缩包 SHA-256 如下：

```text
A06934A7C45D13F8914BD62DBF35D6AAF3340EEDECE4E257D9AFE17FA30F9D12
```

这是 Windows 版的精简包（xpack 10.3.1-2.1 win32-x64 的子集）。Linux / CI 使用
同版本 xpack 的完整 Linux 包，`CC_DIR` 指向解压后的 `bin`：

```text
https://github.com/xpack-dev-tools/arm-none-eabi-gcc-xpack/releases/download/v10.3.1-2.1/xpack-arm-none-eabi-gcc-10.3.1-2.1-linux-x64.tar.gz
sha256 eb4c7cb16ac1ab7d629ce807847692d5add9f13f23a3196fc545acc6f410a8cf
```

不要用 Ubuntu 22.04 自带的 `gcc-arm-none-eabi`（同为 GCC 10.3.1，但 newlib 为
3.3.0）：它与 SDK 的 `__CONFIG_LIBC_REDEFINE_GCC_INT32_TYPE` 冲突
（`/usr/include/newlib/sys/_stdint.h: conflicting types for 'int32_t'`），
`lib` 构建在 `codec/ac101.o` 处失败。已实测：xpack Linux 包在 WSL Ubuntu 22.04
上 `sdk-libs` 与 `all` 均 rc=0，产物大小与 Windows 构建一致（text 116860 /
data 1540 / bss 176292），并在 WSL 的 Linux QEMU 上通过完整的网络自检。

在 Git Bash 中准备路径：

```bash
export SDK_DIR=/e/path/to/xr872-vb
export CC_DIR=/e/path/to/xpack-arm-none-eabi-gcc-10.3.1-xr872-min/bin
printf '__CONFIG_CHIP_TYPE ?= xr872\n__CONFIG_HOSC_TYPE ?= 24\n' > "$SDK_DIR/.config"
```

Windows PowerShell 使用同一目录时，将 `E:\path\to\...`
转换成 Git Bash 可识别的 `/e/path/to/...` 形式即可。不要把本机绝对路径写进
提交文件。

## 构建顺序

先编译 SDK 库，再编译产品工程。`products/xr-buddy/qemu/fw/gcc/Makefile`
会把 GCC 10 兼容参数传递给 SDK 的递归 make：

```bash
make -C products/xr-buddy/qemu/fw/gcc \
  ROOT_PATH="$SDK_DIR" \
  CC_DIR="$CC_DIR" \
  SDK_LIB_JOBS=8 \
  sdk-libs-clean sdk-libs

make -C products/xr-buddy/qemu/fw/gcc \
  ROOT_PATH="$SDK_DIR" \
  CC_DIR="$CC_DIR" \
  -j8 all
```

如果只验证供应商 SDK，可在镜像中的一个 GCC 工程目录执行 `make lib`，并
添加 `XR872_GCC10_COMPAT=y`。这个选项只放宽 GCC 10 对旧代码产生的已知诊断，
不会关闭全局 `-Werror`。`products/xr-buddy/qemu/fw/gcc/Makefile` 默认已
`export XR872_GCC10_COMPAT ?= y`（会传给递归的 SDK make）；直接用 SDK 自己的
工程目录时需在命令行显式给出。

`fw/gcc/Makefile` 还接受 `VB_NET_PORT`（默认 18080）与 `VB_NET_DEVICE_TOKEN`，
它们决定 `qtest_net.o` 连哪个网关端口及是否带 `Authorization: Bearer`：值放在
`vb_net_config.stamp` 内容戳里，变的只是值时 `qtest_net.o` 才重编。

干净检出要点：`.d` 依赖文件带构建机的绝对路径，Windows 构建留下的 `.d` 在 Linux
上会让 make 报 `target pattern contains no '%'`；CI 用干净检出不受影响，本机在
WSL 里从 `git archive HEAD` 解出源码再编即可。

已验证的独立镜像命令是：

```text
make -C E:\\path\\to\\xr872-vb\\project\\demo\\hello_demo\\gcc ROOT_PATH=E:\\path\\to\\xr872-vb CC_DIR=E:\\path\\to\\xpack-arm-none-eabi-gcc-10.3.1-xr872-min\\bin XR872_GCC10_COMPAT=y -j1 lib
```

该命令在当前工具链上退出码为 `0`，生成的库会复制到镜像的 `lib/`。构建时
可能看到旧 SDK 的 `find/grep` shell 兼容性提示，这些提示没有阻止库生成。

## 目录职责与继承流程

1. 从 `xr872-vb` 克隆指定版本。
2. 解压 xpack 工具链并设置 `CC_DIR`。
3. 创建本地 `.config`，选择 `xr872` 和 24 MHz HOSC。
4. 执行 `sdk-libs-clean sdk-libs`，确保库和产品使用同一组配置。
5. 编译 `products/xr-buddy/qemu/fw/gcc` 或实际板级工程。
6. 运行 QEMU qtest，完成网络和固件回归后再安排真板验证。

生成的 `.o`、`.d`、`.map`、`.axf` 和 `.config` 属于工作区文件，不应提交到
SDK 镜像或 `voice-buddy`。

## 验证边界

当前结果应分两层记录：

- xpack GCC 10.3.1 可以编译 XR872 SDK 的公开源码库，也可以在本仓库的
  `products/xr-buddy/qemu/fw` 工程里完整链接出 `vb_qemu.axf`（Windows 与 Linux
  两个平台都已实测，`sdk-libs` + `all` 均 rc=0）。
- 完整固件链接依赖 `xr872-vb` 镜像中已有的 `rom_symbol.ld` 与预编译库；若换用
  不带这些资料的纯上游 SDK，只能报告库编译通过，不能宣称完整固件链接或真板
  启动通过。

SDK 镜像中的 `bin/` 无线固件和 `lib/` 预编译库是运行时依赖，后续同步上游
时应保留它们，并在提交说明中写清上游 revision。推送到镜像仓库时只提交 SDK
本身和构建说明，不提交 API key、私钥、临时日志或本机路径。
