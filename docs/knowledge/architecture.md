# 蓝牙协议栈仓架构：关键机制与流程枢纽

> 本文只记录本仓当前保留的协议栈和 vendor service。HDI 适配、系统蓝牙服务（SA 1130）、server/service/ipc、profile 业务和 SA 启动配置已迁移到 `foundation/communication/bluetooth`，不在本文范围。

## 一、关键设计机制

1. **协议栈单库**：`services/bluetooth/stack` 生成 `libbt_bluetooth.z.so`（GN target `btstack`），对外提供 `stack_interface` 的 C 接口，内部按 BTM/GAP/L2CAP/ATT/SMP/SDP/RFCOMM/AVDTP/AVCTP/HCI/ISO 分层。
2. **HCI 与 HDI**：HCI 命令/事件在 `stack/src/hci/` 统一编解码，`hdi_client.cpp` 在运行时通过 `dlopen` 加载 `libbluetooth_hdi_adapter.z.so` 并绑定 `HdiInit`/`HdiSendHciPacket`/`HdiClose`；不通过构建依赖直接连接 HDI，也不直接访问驱动。该库的公开 C 头文件可用于 C 和常规 C++ 构建，芯片扩展通过 `bluetooth` 仓的 `bt_vendor_lib.h` 和本仓 vendor service 提供。
3. **BTIF 适配层**：`stack/src/btif/` 提供 bluedroid 形状的 `get_bt_interface()` / `get_profile_interface()`，供 `bluetooth` 仓的 service 层通过 `stack_interface` 调用；`btif_sock_cleanup` 等 C 符号是 dlsym ABI，不能随意改名。
4. **状态机与任务调度**：GAP/BTM/ISO 等模块使用事件驱动状态机；异步任务通过 `btif_task_scheduler` 分发到 control/callback lane，协议栈线程与业务线程隔离。
5. **平台抽象**：`stack/platform/` 提供 alarm、thread、mutex、reactor、queue、buffer 等能力；协议栈代码不直接依赖 POSIX 线程或定时器实现。
6. **测试分层**：`btfw_stack_unit_test` 只包含无控制器依赖的纯逻辑用例；设备交互和双机 peer 用例拆分为独立 GN 目标，不进入 TDD 默认清单。

## 二、核心流程入口（速查）

| 流程 | 入口 | 关键枢纽 |
| --- | --- | --- |
| HCI 命令发送 | `stack/src/hci/cmd/hci_cmd.c` | `hci_cmd_*` + `hdi_client.cpp`（运行时加载 HDI） |
| HCI 事件处理 | `stack/src/hci/evt/hci_evt.c` | `hci_evt_*` → BTM/GAP/L2CAP/ATT/SMP 回调 |
| ACL 连接 | `stack/src/btm/btm_acl.c` | `btm_acl_*` + `hci_acl` |
| BLE 扫描/广播 | `stack/src/gap/gap_le_scan.c`、`gap_le_adv.c` | `GAPIF_LeScan*` / `GAPIF_LeAdv*` |
| GATT | `stack/src/att/att_*.c`、`stack/src/btif/profiles/gatt/` | ATT 连接/收发 + GATT client/server 适配 |
| SDP | `stack/src/sdp/` | `SDP_*` + `btif/profiles/sdp` |
| RFCOMM | `stack/src/rfcomm/` | `RFCOMM_*` + L2CAP |
| A2DP/AVRCP | `stack/src/avdtp/`、`stack/src/avctp/` | `AVDTP_*`、`AVCTP_*` + btif profile 适配 |
| ISO/LE Audio | `stack/src/iso/` | `ISOIF_*` + HCI ISO 事件 |
| Vendor 扩展 | `stack/vendor/vendor_interface.cpp` | `vendor_interface` innerapi |

## 三、新增模块/文档时的基线

- 新增协议模块时，先确认是否已有对应 `stack_interface` C 接口；跨仓调用不得直接包含 `bluetooth` 仓的 server/service 头文件。
- 新增 HCI 命令/事件时，同步更新 `hci_cmd_*`、`hci_evt_*` 和错误码处理，避免只更新单侧。
- 新增测试时，优先放入 `test/unittest/stack` 的纯逻辑目标；需要真实控制器或双机的用例放到独立目标，不要挂到 TDD 默认组。
