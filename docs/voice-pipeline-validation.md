# 语音链路升级执行验证记录

更新时间：2026-12-27

本记录保留 feature 初次实现时的测试历史。rebase 到最新 main 后，沿用 main 已实现
的 Bailian ASR、部署与 QEMU P0 fixture 回归；公共编码器改为与线上一致的高 nibble
优先，`X-VB-Sample-Count` 改为向后兼容扩展。新增网关测试通过现有 `transcribe()`
adapter 测试 PCM，不替换真实 ASR 实现。下列“stub only”描述是原阶段边界，不能用来
判断 main 后续已交付功能；合并后的验证结果见分支整合记录。

## 基线

- 执行时 HEAD：`5627fb2`（测试期间工作树脏；该提交号仅是基线，不代表本次改动已提交）。
- 工作树：开始前已有 SDK、VPS、XR872 QEMU/port、硬件与文档的大量未提交改动；本轮仅定点编辑语音相关文件，没有清理或暂存其他内容。
- 环境：WSL Ubuntu 22.04，GCC 11.4.0，Python 3.10.12。Windows Python 3.13 也用于部分语法检查。
- 本任务书新增，但未执行前的基线：`make -C sdk/common CC=gcc AR=ar test` 四项通过。
- host-buddy 基线：`make -C products/host-buddy CC=gcc test` 失败；已有 `port/*.o` 触发 GNU ld/BFD relocation assertion，且日志包含 `log10` 未解析。未清理他人构建物后重试，故该失败不归因本轮改动。

## 本轮实际交付与结果

| 项目 | 结果 | 说明 |
|---|---|---|
| ADPCM P0 格式 | 已写入协议文档 | 连续 IMA/DVI ADPCM、初始 predictor/index、high nibble first (aligned with main during rebase)、整数位移重构、odd padding、sample count 与 duration 关系 |
| 公共 ADPCM | 本地回归通过 | `vb_adpcm` 固定状态实例、跨调用保留 nibble、末尾 finish 与严格解码长度 |
| 公共音频上传契约 | 已定义并接入 session mock | `uint32_t` body 长度，offset reader、完成回调、cancel；source 生命周期写入头文件；尚无实际 lwIP transport |
| 公共语音流水线 | 本地回归通过（合成 PCM） | `vb_vad` 做 10 ms PCM16 阈值/启动/静音端点/最大帧数控制；`vb_pipe` 保留 onset、裁掉尾静音并流式 ADPCM 编码。无 AEC 接入，VAD 阈值待儿童语音样本调优 |
| voice_result | 本地 C 解析通过 | session_id、seq、transcript、answer 有固定容量；完整 JSON 最大 5000 字节；C/Python 共读 fixture |
| VPS 音频入口 | 本地 HTTP stub 通过 | `/v1/audio` 校验鉴权、格式/profile/rate/channel、长度、时长和样本数；ADPCM 解码后调用 deterministic stub ASR + 现有 model adapter |
| 共享向量 | C/Python 共读 | `tests/fixtures/voice-p0/ima_vector.txt` 与 `voice_result.json`；仅合成数据 |
| 100 轮回归 | SDK session 101 轮音频上传 mock 与 Gateway HTTP 100 轮均通过 | 验证 seq/session_id；cancel 后迟到响应不改变状态；不等同 QEMU 100 轮或内存统计 |

## 验证命令

```sh
wsl.exe bash -lc 'cd /mnt/e/code/aec/voice-buddy && make -C sdk/common CC=gcc AR=ar test'
```

结果：6 项 SDK 测试通过（framework、ringbuf、cloud protocol、session 101 轮音频上传 + cancel 后新轮中旧响应忽略、ADPCM golden vector、VAD/pipe 8 秒与 overflow abort）。

```sh
wsl.exe bash -lc 'cd /mnt/e/code/aec/voice-buddy && python3 -m unittest discover -s products/linux-buddy/vps-gateway -p "test_*.py" -v'
```

结果：7 项测试通过，包括本地 HTTP 8/16 kHz 音频接口、授权/样本数拒绝、共享 ADPCM/voice_result fixture 和 100 轮顺序回归。

```powershell
python -m py_compile products/linux-buddy/vps-gateway/voice_gateway.py products/linux-buddy/vps-gateway/test_voice_gateway.py
```

Python 3.13 语法检查通过。

```sh
gcc -std=c99 -Wall -Wextra -Werror -Isdk/common/include -Iproducts/xr-buddy/port \\
  -fsyntax-only products/xr-buddy/port/xr872_port.c
```

XR872 公共适配桥 C 语法检查通过；这不是 XR872 SDK/guest 构建验证。

## 尚未通过 / 阻塞

- **S1 部分完成**：已有 `vb_vad` / `vb_pipe` 合成 PCM 用例与端点裁尾；当前 pipe 实例固定缓冲约 9.6 KiB。没有真实 audio/AEC 接入、传输超时/错误状态机、host 分配统计或完整 pipe→session 自动联动。
- **S2 部分完成**：仅 deterministic stub ASR；无真实 ASR provider、provider 超时/错误完整矩阵、去重缓存/付费调用幂等策略与部署联调。不得报告真实 ASR 已接通。
- **S3 未完成**：当前 QEMU qtest_net 仍手写文本 HTTP；CI 仍运行便携包预编译 AXF。尚未把源码 ADPCM、公共 session、音频 HTTP source 接入 guest；无源码构建和 guest voice_result 证据。
- **S4 未开始**：没有 TTS 下行、播放或按键打断；无真板验证。
- 真实 VPS 凭证、真实 ASR endpoint、XR872 SDK/ROM 与真板音频/功耗验证尚未使用或提供。

## 结论

本轮完成协议和基础上传契约、ADPCM、voice_result/session audio mock 与 VPS 本地音频 stub HTTP 的可复现部分；S0 仍因真实 transport/source 与独立外部参考核对未完全冻结，S1–S3 仍需后续实现。以上任何本地 stub 结果都不代表真实 ASR 或 XR872 QEMU 全链路通过。

## 与最新 main 整合后的验证

整合基线：`4726bdb`。保留 main 已有真实 Bailian adapter、指标、部署与完整 QEMU
P0 fixture 回归，同时引入公共 C 流水线和 `NETWORK_ONLY=y` 的 HW/QEMU 网络后端。
样本数头是向后兼容扩展，所有编码均采用线上已冻结的高半字节优先格式。

- `make -C sdk/common CC=gcc AR=ar test`：6 项通过。
- `make -C products/xr-buddy/tests test`：共享 Wi‑Fi port 测试通过。
- `python -m unittest discover -s products/xr-buddy/tests -p 'test_*.py' -v`：4 项通过。
- `python3 -m unittest discover -s products/linux-buddy/vps-gateway/tests -v`：main 原有 37 项通过。
- `python3 -m unittest discover -s products/linux-buddy/vps-gateway -p 'test_*.py' -v`：新增契约 7 项通过。
- 实际 C ADPCM encoder 与独立 Python `audioop.lin2adpcm` 对比：2/1000/16000 个合成样本逐字节一致，覆盖奇数 chunk 边界；5 样本向量验证末尾低 nibble padding。
- HW 和 QEMU network app 均交叉编译链接通过；默认完整 QEMU qtest 的 Makefile dry run 通过。
- 新编译 QEMU network app 经 DHCP、共享 lwIP socket 直连 gateway health endpoint，QMP 断线/恢复后由公共状态机重连并再次 HTTP probe 成功。日志为本机 `work/network-direct/rebase-recovery.log`。

本次合并验证未再次调用付费 ASR/模型，未重新执行完整 peripheral/audio qtest 或真板 RF 测试；这些与公共语音 pipe/session guest 集成应分别验收。
