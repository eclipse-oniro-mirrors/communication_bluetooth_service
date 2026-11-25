<!--
Copyright (c) 2026 Huawei Device Co., Ltd.
Licensed under the Apache License, Version 2.0 (the "License");
you may not use this file except in compliance with the License.
You may obtain a copy of the License at

    http://www.apache.org/licenses/LICENSE-2.0

Unless required by applicable law or agreed to in writing, software
distributed under the License is distributed on an "AS IS" BASIS,
WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
See the License for the specific language governing permissions and
limitations under the License.
-->

# bluetooth_service 测试清单

bluetooth_service 仅负责：

```text
services/bluetooth/stack        -> btstack
services/bluetooth/stack/vendor -> bt_vendor_service
```

`bundle.json` 注册 stack、vendor 和 btif 三部分测试入口。框架层与服务层测试属于 `bluetooth` 仓。

## Stack 测试

| 测试组 | GN 目标 | 用例数 | 源文件 | 输出目录 |
| --- | --- | ---: | --- | --- |
| stack 纯逻辑（默认 TDD） | `//foundation/communication/bluetooth_service/test/unittest/stack:btfw_stack_unit_test` | 45 | `stack_gap_le_5_1_event_parse_test.cpp`, `stack_iso_data_plane_test.cpp`, `stack_smp_tool_test.cpp` | `tests/unittest/bluetooth_service/bluetooth_service` |
| stack 设备交互（手动） | `//foundation/communication/bluetooth_service/test/unittest/stack:btfw_stack_device_test` | 294 | `stack_att_52_test.cpp`, `stack_gap_le_5_1_interact_test.cpp`, `stack_gap_le_5_1_test.cpp`, `stack_gap_le_5_2_test.cpp`, `stack_gap_le_5_3_test.cpp`, `stack_gap_le_5_4_test.cpp`, `stack_gap_le_6_0_interact_test.cpp`, `stack_gap_le_6_0_interact_cs_test.cpp`, `stack_gap_le_6_0_test.cpp`, `stack_gap_le_6_0_cs_test.cpp`, `stack_gap_le_test.cpp` | 同上 |
| stack 双机 peer（手动） | `//foundation/communication/bluetooth_service/test/unittest/stack:btfw_stack_peer_test` | 128 | `stack_att_52_test.cpp`, `stack_gap_le_5_2_test.cpp`, `stack_gap_le_interact_test.cpp` | 同上 |

说明：

```text
btfw_stack_unit_test 是默认 TDD 目标，只包含 45 个纯逻辑用例。
btfw_stack_device_test 需要真实控制器。
btfw_stack_peer_test 自带 main() 和 server/dbaf-server/cs-reflector 模式，
不能链接 gtest_main，只能在双机环境手动运行。

device/peer 目标不进入 bundle.json 的默认测试清单，
需要手动指定 target 或使用 device_unittest / peer_unittest 分组。
```

## Vendor 测试

| GN 目标 | 用例数 | 源文件 | 输出目录 |
| --- | ---: | --- | --- |
| `//foundation/communication/bluetooth_service/test/unittest/vendor:btfw_vendor_unit_test` | 5 | `vendor_interface_test.cpp` | `tests/unittest/bluetooth_service/bluetooth_service` |

覆盖内容：

```text
vendor 命令映射
wallet 调用方识别
真实地址 / MMI 白名单默认值
包名、Ability 和 Action 名称
未知命令类型
```

## Btif 测试

| 测试组 | GN 目标 | 用例数 | 源文件 | 输出目录 |
| --- | --- | ---: | --- | --- |
| btif | `//foundation/communication/bluetooth_service/test/unittest/btif:btif_unit_test` | 47 | `core_ble_scan_policy_test.cpp`, `btif_task_scheduler_test.cpp`, `core_callback_registry_test.cpp`, `core_device_store_test.cpp`, `core_discovery_state_machine_test.cpp`, `core_pairing_manager_test.cpp`, `core_sdp_discovery_test.cpp`, `core_util_test.cpp`, `hci_tx_gate_test.cpp` | `tests/unittest/bluetooth_service/bluetooth_service` |
| btif 生命周期 | `//foundation/communication/bluetooth_service/test/unittest/btif:btif_task_scheduler_lifecycle_test` | 3 | `btif_task_scheduler_lifecycle_test.cpp` | 同上 |
| btif socket fd 工具 | `//foundation/communication/bluetooth_service/test/unittest/btif:btif_socket_fd_util_test` | 11 | `btif_socket_fd_util_test.cpp` | 同上 |
| btif socket 接口 | `//foundation/communication/bluetooth_service/test/unittest/btif:btif_socket_test` | 7 | `btif_socket_test.cpp` | 同上 |
| btif SDP 记录 | `//foundation/communication/bluetooth_service/test/unittest/btif:btif_sdp_test` | 6 | `btif_sdp_test.cpp` | 同上 |

## Bundle 入口

```json
"test": [
  "//foundation/communication/bluetooth_service/test:stack_unittest",
  "//foundation/communication/bluetooth_service/test:vendor_unittest",
  "//foundation/communication/bluetooth_service/test:btif_unittest",
  "//foundation/communication/bluetooth_service/test:hfp_unittest"
]
```

## 构建命令

```bash
./build.sh -p wukong100 --ccache \
  --build-target foundation/communication/bluetooth_service/test:stack_unittest \
  --build-target foundation/communication/bluetooth_service/test:vendor_unittest \
  --build-target foundation/communication/bluetooth_service/test:btif_unittest
```

> 本地分支补充：`stack_btm_acl_get_role_test.cpp`（BTM_GetRole 角色查询）与
> `stack_l2cap_flushable_test.cpp`（L2CAP 自动可冲刷通道，A2DP 媒体链路）为
> 单机活栈用例，已加入 `btfw_stack_device_test`（需真实控制器，无需对端设备）。
