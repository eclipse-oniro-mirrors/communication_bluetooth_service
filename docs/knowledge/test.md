# 单元测试

## 一、当前测试目标

| 目标 | 目录 | 用例数 | 说明 |
| --- | --- | ---: | --- |
| `test:stack_unittest` | `test/unittest/stack` | 45 | 协议栈纯逻辑，默认 TDD |
| `test:vendor_unittest` | `test/unittest/vendor` | 5 | vendor interface |
| `test:btif_unittest` | `test/unittest/btif` | 49 | BTIF 设备管理/扫描/配对等（聚合目标） |

`bundle.json` 只注册以上三个测试目标。

`test:btif_unittest` 是聚合目标，共 49 例：其中 `btif_unit_test` 单目标 46 例，`btif_task_scheduler_lifecycle_test` 3 例。

stack 测试已按依赖拆分：

```text
btfw_stack_unit_test
  纯逻辑，默认 TDD
  stack_gap_le_5_1_event_parse_test.cpp
  stack_iso_data_plane_test.cpp
  stack_smp_tool_test.cpp

btfw_stack_device_test
  控制器交互，手动目标
  stack_att_52_test.cpp
  stack_gap_le_*_test.cpp

btfw_stack_peer_test
  双机 peer，手动目标
  stack_att_52_test.cpp
  stack_gap_le_5_2_test.cpp
  stack_gap_le_interact_test.cpp
```

`btfw_stack_device_test` 和 `btfw_stack_peer_test` 不在 `test:stack_unittest` 中，也不进入默认 TDD 清单。

交互用例需要真实控制器；部分用例会停止 `bluetooth_service` 并修改 SELinux，不适合普通 TDD 批跑。

## 二、TDD 运行范围

TDD 只运行 stack 纯逻辑目标：

```bash
./btfw_stack_unit_test --gtest_color=no \
  --gtest_filter=StackGapLe51EventParseTest.*:StackGapLe52IsoDataPlaneTest.*:StackSmpToolTest.*
```

对应 45 个用例；不要将 device/peer 目标加入 TDD。

建议的 TDD 模块：

```text
btfw_stack_unit_test      只跑上述纯逻辑筛选
btfw_vendor_unit_test     5
btif_task_scheduler_lifecycle_test  3
btif_unit_test            47
```

## 三、新增用例

在 `test/unittest/stack/BUILD.gn` 的 `btfw_stack_unit_test` 中注册源文件，并确认：

```gn
deps = [ "$STACK_DIR:btstack" ]
```

纯逻辑用例不得依赖真实控制器、HCI 设备或 SELinux 状态。

需要真实控制器或双机的用例应先拆分独立目标，再单独运行；不要把交互用例混入 TDD 默认模块。

## 四、编译

从 OpenHarmony 源码根目录执行：

```bash
./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:stack_unittest

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:vendor_unittest

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:btif_unittest
```

产物输出：

```text
out/<product>/tests/unittest/bluetooth_service/bluetooth_service/
```

## 五、运行前检查

```bash
hdc shell "getenforce"
hdc shell "pidof bluetooth_service"
```

交互测试结束后确认：

```text
SELinux：Enforcing
bluetooth_service：运行中
```

如果测试被提前终止，恢复逻辑可能没有执行，需要手动恢复 SELinux 并重启服务。
