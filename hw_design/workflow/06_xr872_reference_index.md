# 06 XR872_offical 官方资料索引

路径前缀：`E:\code\aec\voice-buddy\hw_design\XR872_offical`

> **入库说明**：本目录下的 `.pdf` / `.DSN` / `.brd` / `.pcb` / `.zip` / `.xls` / `.xlsx` 等二进制资料约 182 MB，已从 Git 中排除（见根 `.gitignore`），仅保留目录中的文本与索引。开赛前由组织者通过官方渠道/本地资料包单独分发，或按本清单逐项获取后放入上述路径；赛事规则与流程不受影响。

## 第一优先级：电路设计必读

| 文件 | 用途 |
|---|---|
| `Hardware硬件类文档/芯片手册/XR872_Datasheet.pdf` | 电气特性、绝对最大额定值、封装与引脚定义 |
| `Hardware硬件类文档/芯片手册/XR872_User_Manual.pdf` | 各模块工作原理、寄存器与硬件设计约束 |
| `Hardware硬件类文档/芯片手册/XR872_PIN_Multiplexing.pdf` | 引脚复用表，做引脚分配的金标准 |
| `Hardware硬件类文档/硬件设计/XR872_Application_Guide.pdf` | 应用电路、电源、晶振、RF、音频与外围连接 |
| `Hardware硬件类文档/硬件设计/XR872_SCH&PCB_Checklist.xls` | **原理图与 PCB 检查清单，可直接作为评分项来源** |
| `Hardware硬件类文档/硬件物料清单/XR系列_外围器件选型_用户指南_V1.0.pdf` | 外围器件选型依据 |
| `Hardware硬件类文档/硬件物料清单/XR872_XR808_CRYSTAL_Support_List.zip` | 推荐晶振清单 |
| `Hardware硬件类文档/硬件物料清单/XR872_XR808_SPI_Nor_Flash_Support_List.xls` | 支持 SPI Nor Flash 清单 |

## 第二优先级：AEC / 语音前端与参考设计

| 文件 / 目录 | 用途 |
|---|---|
| `Xradio-developer/XR872AT 1MIC-2MIC打断唤醒参考原理图/` | **最贴合本项目 AEC 需求**；含 `.pdf`、`.DSN` 参考原理图和 BOM 线索 |
| `Hardware硬件类文档/硬件设计/XR872AT_1&2MIC_AEC_REF.zip` | 1MIC/2MIC AEC 参考设计压缩包 |
| `Hardware硬件类文档/硬件设计/XR872AT_Story_Toy_Aec_Ref.zip` | AEC 故事机参考设计 |
| `Hardware硬件类文档/硬件设计/XR872AT_MD01.zip` | MD01 模组参考资料 |
| `Hardware硬件类文档/硬件设计/XR872_EVB_AI_V1.1.zip`、`XR872_EVB_User_Guide.pdf` | EVB AI 开发板原理图与用户指南 |
| `Hardware硬件类文档/硬件设计/XR872_故事机方案_设计指导.pdf` | 音频与语音类产品设计指导 |
| `Xradio-developer/XR872AT核心电路参考原理图及PCB.../`、`XR872AT_MD01_模块原理图及pcbV1.0/` | 核心电路与模组参考（`.DSN`/`.brd`/`.pdf`/`.xls`） |

> **比赛边界**：以上参考设计仅可作为**学习与设计依据**。禁止把 `.DSN`/`.brd`/`.pcb`/`.xlsx` 直接复制、改名或格式转换后作为交付工程（见 `04_contest_rules.md`）。

## 第三优先级：射频、认证与测试（做扩展题或复核时用）

- `Hardware硬件类文档/硬件设计/XR872_RF_Test_SPEC.xls`、`XRADIO_RF测试开发指导.pdf`、`XRADIO_PA_User_Guide.pdf`、`XRADIO_GPADC_User_Guide.pdf`
- `Product量产指导文档/认证指南/XR872_XR808_RF认证_注意事项.pdf`、各 ESD 报告
- `Product量产指导文档/产线指南/XRADIO_产测指导.pdf`
- `Software软件类文档/基础组件开发指南/` 中的 `XRADIO_Audio_Developer_Guide-CN.pdf`、`XR872_AC107_Codec_User_Guide-CN.pdf`、`XR872_Internal_Codec_User_Guide-CN.pdf`、`XRADIO_PM_User_Guide-CN.pdf`（涉及音频链路、Codec 与电源管理时查阅）
