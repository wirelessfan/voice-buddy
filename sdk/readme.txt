这里是voice buddy 设备无关的部分
1. 底层统一使用 osal 做抽象层， 
2. 第一步对接freertos->osal 的接口
3. wifi 库/lwip 接口要有统一的抽象， 先以xradio 的为准， 后续统一抽象
4. voice/aec 要有统一抽象， 先以xradio为准

5. 已落地设备无关公共框架 sdk/common/（XR872 与 BK7258 双平台共性调研见 sdk/common/README.md），
   公共头文件在 sdk/common/include/，平台通过 vb_platform_register() 注入 ops，
   host 回归命令：make -C sdk/common test