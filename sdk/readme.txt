这里是voice buddy 设备无关的部分
1. 底层统一使用 osal 做抽象层， 
2. 第一步对接freertos->osal 的接口
3. wifi 库/lwip 接口要有统一的抽象， 先以xradio 的为准， 后续统一抽象
4. voice/aec 要有统一抽象， 先以xradio为准