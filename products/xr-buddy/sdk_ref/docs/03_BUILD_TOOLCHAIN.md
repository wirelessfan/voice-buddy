# SDK 来源、工具链与构建顺序

完整说明见 `D:/bw/voice-buddy/docs/xr872-sdk-gcc10-inheritance.md`，此处为速查。

## SDK 与工具链

- SDK 镜像：`https://gitee.com/matrix_python/xr872-vb.git`，导入版本 `16624d54180928ce0cad083345273caee232ece3`；上游 `xradio-skylark-sdk`。
- 本机 SDK 路径：`D:/bw/xr872-vb`（`.config`：`__CONFIG_CHIP_TYPE=xr872`、`__CONFIG_HOSC_TYPE=24`）。
- 工具链：xpack `arm-none-eabi-gcc 10.3.1`（`voice-buddy/tools/xpack-arm-none-eabi-gcc-10.3.1-xr872-min.zip`，SHA-256 `A06934A7C45D13F8914BD62DBF35D6AAF3340EEDECE4E257D9AFE17FA30F9D12`），解压 `bin` 作 `CC_DIR`。
- 不要用 Ubuntu 22.04 apt 的 `gcc-arm-none-eabi`（newlib 3.3.0 与 `__CONFIG_LIBC_REDEFINE_GCC_INT32_TYPE` 冲突）。

## 构建顺序

```bash
export SDK_DIR=/d/bw/xr872-vb
export CC_DIR=/d/bw/xpack-arm-none-eabi-gcc-10.3.1-xr872-min/bin

make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH="$SDK_DIR" CC_DIR="$CC_DIR" \
  SDK_LIB_JOBS=8 sdk-libs-clean sdk-libs
make -C products/xr-buddy/qemu/fw/gcc ROOT_PATH="$SDK_DIR" CC_DIR="$CC_DIR" -j8 all
```

`fw/gcc/Makefile` 默认 `export XR872_GCC10_COMPAT ?= y`（放宽 GCC 10 对旧代码的已知诊断，不关全局 `-Werror`），并接受 `VB_NET_PORT`（默认 18080）与 `VB_NET_DEVICE_TOKEN`。

直接编 SDK 示例需显式 `XR872_GCC10_COMPAT=y`：
```text
make -C E:\path\to\xr872-vb\project\demo\hello_demo\gcc ROOT_PATH=E:\path\to\xr872-vb CC_DIR=E:\path\to\xpack-arm-none-eabi-gcc-10.3.1-xr872-min\bin XR872_GCC10_COMPAT=y -j1 lib
```

## 验证边界

- 已实测：`sdk-libs` + `all` rc=0，链接出 `vb_qemu.axf`（Windows / WSL Linux 均通过），text 116860 / data 1540 / bss 176292（指 SDK 库构建统计；ELF 实测见 `memmap/MEMORY_MAP.md`）。
- 完整真板固件链接依赖 `xr872-vb` 的 `rom_symbol.ld` 与 `lib/` 预编译库；纯上游 SDK 只能验证库编译。
- 生成的 `.o` / `.d` / `.map` / `.axf` / `.config` 属工作区文件，不提交；Windows 的 `.d` 含绝对路径不能直接拿到 Linux 复用。
