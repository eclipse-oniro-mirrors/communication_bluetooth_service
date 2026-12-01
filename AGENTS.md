# 蓝牙服务组件指引

## 项目定位

本仓库对应 OpenHarmony `foundation/communication/bluetooth_service`，当前保留蓝牙协议栈和 vendor service。HDI 适配、系统蓝牙服务（SA 1130）、核心业务、IPC stub 与 SA 启动配置由配对的 `bluetooth` 仓提供。

- `services/bluetooth/stack/`：协议栈（`btstack`）——btm/gap/l2cap/att/smp/sdp/rfcomm/avdtp/avctp/hci/iso。
- `services/bluetooth/stack/vendor/`：vendor service（`bt_vendor_service`）。
- `bluetooth:bluetooth_hdi_adapter`：通过 `external_deps` 使用 `bluetooth` 仓的 HDI 适配库；其公开 C 头文件可用于 C 和常规 C++ 构建。
- `services/bluetooth/common/`：协议栈公共头文件。
- `test/`：单元测试（`unittest/`）、模块测试（`moduletest/`）、fuzz 目标（`fuzztest/`）和示例应用（`example/`）。

### 本仓与 bluetooth 仓的分工

本仓实现协议栈和 vendor service。系统蓝牙服务（SA 1130）、server/service/ipc、应用接口（NAPI/ETS/C API）、IPC proxy、SA 启动配置和 HDI 适配在 `bluetooth` 仓（`foundation/communication/bluetooth`）。改动 IPC 接口时，`bluetooth` 仓的 stub 端与 proxy 端须同步。

判断改哪个目录，看**改动落在哪一层**（应用接口、服务端、业务、SA 配置、HDI → bluetooth 仓；协议栈/vendor → 本仓），不要自行假设。

### 按任务类型定位代码

| 任务类型 | 修改位置 |
| --- | --- |
| 修改 Host 开关/设备管理 | `bluetooth` 仓 `services/bluetooth/server/` + `services/bluetooth/service/` |
| 修改 IPC stub/权限校验 | `bluetooth` 仓 `services/bluetooth/ipc/` |
| 新增/修改 Profile 业务 | `bluetooth` 仓 `services/bluetooth/service/src/<profile>/` |
| 修改协议栈 | `services/bluetooth/stack/src/<协议>/`（btm/gap/l2cap/att/smp/sdp/rfcomm/avdtp/avctp/hci/iso） |
| 修改 HDI/芯片适配 | `bluetooth` 仓 `services/bluetooth/hardware/`（`bluetooth_hdi*.cpp`、`bt_vendor_lib.h`） |
| 修改协议栈编译开关 | `bluetooth.gni`（`bt_enable_coverage`）与 `services/bluetooth/stack/BUILD.gn` |
| 修改 SA 注册/启动配置 | `bluetooth` 仓 `sa_profile/1130.json`、`services/bluetooth/etc/init/` |
| 新增单元测试 | `test/unittest/<模块>/`，并注册到该目录 `BUILD.gn` 的 `group("unittest")` |

### 嵌套指引

本仓库无目录级嵌套 AGENTS.md；所有任务级指引通过本文件与 `docs/knowledge/` 场景文档提供。

## 构建和验证

构建命令从 OpenHarmony 源码根目录执行，不在本子目录执行。  
以下以 `wukong100` 为例，其余产品替换 `-p` 参数。

### 单模块编译

```bash
./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/services/bluetooth/stack:btstack

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/services/bluetooth/stack/vendor:bt_vendor_service
```

### 单元测试

```bash
./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:stack_unittest

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:vendor_unittest

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:btif_unittest
```

### 关键 gn target

| target | 位置 | 产物/说明 |
| --- | --- | --- |
| `btstack` | `services/bluetooth/stack` | libbt_bluetooth.z.so：协议栈 |
| `bt_vendor_service` | `services/bluetooth/stack/vendor` | vendor service |
| `bluetooth_hdi_adapter` | `bluetooth` 仓 `services/bluetooth/hardware` | 通过 `external_deps` 使用，已不在本仓 |

### 完成标准

任务被认为完成，当且仅当：

1. **代码改动已提交** - 按"提交规范"提交；
2. **构建通过** - 执行对应 `./build.sh -p <product> -T <gn label>` 命令或对应 gn target；
3. **相关测试通过** - 对应单元测试通过（如有）；
4. **IPC 接口改动已核对** - stub 与 bluetooth 仓 proxy 的接口码、parcel 读写一致，错误码透传正常；
5. **真机链路提供证据** - 涉及连接/传输/音频/配对等真实设备链路的改动，附验证证据（日志或截图）。

### 如果无法运行验证

明确说明无法运行的原因，列出推荐的验证步骤供人工执行，显式标记需要人工验证的部分。

### 完成报告格式

报告应包含：改动摘要（文件列表、改动点）、验证结果（构建/测试输出）、风险评估（IPC 兼容性、行为变化）、未完成事项。

## 知识索引

稳定背景知识放在 `docs/knowledge/`。改动前按场景先读：

### 场景与路径路由

| 场景 | 先读文档 |
| --- | --- |
| 协议栈架构与关键流程（HCI/GAP/L2CAP/ATT/SMP） | `docs/knowledge/architecture.md` |
| 日志定位、HCI/btsnoop 日志（hidumper） | `docs/knowledge/debug.md` |
| IPC/服务端接口改动 | `bluetooth` 仓 `frameworks/inner/ipc/interface/`（i_bluetooth_*.h） |
| 单元测试编写与运行 | `docs/knowledge/test.md` |
| 历史问题案例（缺陷模式与自查规则，改动前对照） | `docs/knowledge/key_history_issue/` |

### 开始编辑前

在修改代码前，按以下顺序确认：

1. 对照"按任务类型定位代码"确定任务类别；
2. 读取"场景与路径路由"对应的知识文档；
3. 核对"项目约束"，确认不违反红线；
4. 声明："修改 X，已阅读 Y 文档，遵循 Z 约束"。

## 问题分析与案例沉淀

每次完成问题分析（检视意见核查、缺陷定位、故障排查等）后，当问题被接纳上库时，执行以下收尾流程：

1. **总结 issue 案例**：按 `docs/knowledge/key_history_issue/` 已有案例的模板总结本次问题——教训式文件名 + frontmatter（KP 编号顺延）+ 陷阱模式 + 高风险代码区域 + 检查规则 + 正/反模式；
2. **征询固化**：向开发者确认是否需要将案例固化上库；
3. **确认后提交**：仅在开发者确认后按"提交规范"提交，未确认前不提交。

案例要求：落到"文件/类/函数"级；检查规则可执行（grep/步骤）；同类教训合并进已有案例，不重复建卡。

## 项目约束

### 架构与层次

- 本仓只保留协议栈（`stack/`）和 vendor service（`stack/vendor/`）；HDI 适配由 `bluetooth` 仓提供。
- 不要从 `stack` 反向依赖 `bluetooth` 仓的 server/service/ipc；跨仓接口只能通过 `external_deps` 和稳定的 innerapi 头文件。
- 硬件访问统一走 `bluetooth` 仓的 HDI 适配库，不要在协议栈中绕过 HDI 直连驱动。

### 编码约定

- HILOG 日志不能明文打印蓝牙地址；如需打印地址，使用 `bluetooth` 仓提供的匿名化宏。
- 错误码统一使用 `bluetooth` 仓的 `bluetooth_errorcode.h` 中的 `BtErrCode`，不要硬编码数字。
- IPC 接口码、parcel 序列化和权限项属于 `bluetooth` 仓的 server/service/ipc，不在本仓修改。

### 安全与权限边界

**Do not（禁止）：**

- 绕过已有权限检查（PermissionItem / PermissionManager）；
- 在日志中输出敏感信息（地址、设备标识等，统一走匿名化宏）；
- 执行影响真机状态的破坏性命令（清空配对数据、固件/参数刷写、强制复位芯片等）。

**Ask before（修改前必须确认）：**

- 修改 `bluetooth` 仓 `services/bluetooth/service/src/permission/` 的权限项配置；
- 涉及多用户/账户隔离的改动。

### 提交规范

使用 `git commit -s`，并新增 `Co-Authored-By: Agent` 信息。Signed-off-by 必须使用系统自带的（git config 的用户信息）。

```
# git commit 信息模板

fix(bluetooth_service): 修复 xxx 问题

xxx

Co-Authored-By: Agent
Change-Id: I3eea26405ea4c8551ea8621aeb8e8e09672c8b15
Signed-off-by: liuqian <liuxi64@h-partners.com>
```
