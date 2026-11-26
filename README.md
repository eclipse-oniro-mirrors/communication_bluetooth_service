# communication_bluetooth_service

## 简介

本仓对应 OpenHarmony `foundation/communication/bluetooth_service`，提供蓝牙协议栈和 vendor service；HDI 适配库由 `bluetooth` 仓提供。

系统蓝牙服务（SA 1130）、server/service/ipc、profile 业务和 SA 启动配置已迁移到配对的 `bluetooth` 仓：

```text
foundation/communication/bluetooth
```

## 目录

```text
services/bluetooth/stack/          协议栈（btstack）
services/bluetooth/stack/vendor/   vendor service
services/bluetooth/common/         协议栈公共头文件
test/                              stack / vendor / btif 测试
```

HDI 适配通过 `bluetooth:bluetooth_hdi_adapter` 使用，公开 C 头文件可用于 C 和常规 C++ 构建。

## 构建

从 OpenHarmony 源码根目录执行：

```bash
./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/services/bluetooth/stack:btstack

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/services/bluetooth/stack/vendor:bt_vendor_service
```

## 测试

```bash
./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:stack_unittest

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:vendor_unittest

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:btif_unittest
```

`stack_unittest` 只包含纯逻辑用例；控制器交互和双机 peer 用例是独立手动目标，需要真实控制器或双机环境，不建议在普通 TDD 批跑中执行。
