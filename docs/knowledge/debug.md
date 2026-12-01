# 协议栈调试与日志定位

## 一、hilog 日志

- 协议栈使用 `services/bluetooth/common/log.h` 中的日志宏，日志域为 `0xD000102`，默认 tag 为 `"Bluetooth"`；HDI 适配日志由 `bluetooth` 仓的 HDI 库输出。
- 日志格式带文件、函数和行号，可直接按文件或函数过滤：

```bash
hilog | grep "Bluetooth"
hilog | grep "hci.c"
hilog | grep "btm_acl.c"
hilog | grep "gap_le_scan.c"
```

- 蓝牙地址不能明文输出；协议栈侧如需打印地址，使用 `bluetooth` 仓提供的匿名化宏。

## 二、HCI 与 btsnoop

- HCI 命令和事件在 `services/bluetooth/stack/src/hci/` 编解码：

```text
src/hci/cmd/        HCI 命令
src/hci/evt/        HCI 事件
src/hci/acl/        ACL 数据
src/hci/iso/        ISO 数据
```

- btsnoop 的开关和落盘路径由 `bluetooth` 仓的服务层配置后下发给协议栈，协议栈入口为：

```text
BTM_SetSnoopFilePath
BTM_EnableSnoopFileOutput
```

- 判读原则：
  - 有请求无响应：优先检查响应方或 HCI 传输；
  - 请求未发出：检查发起方状态机和 HCI 发送路径；
  - 响应带异常码：按 `stack/src/hci/` 中的错误码和 HCI 规范定位；
  - hilog 只作辅助，最终以 HCI 抓包和控制器返回为准。

## 三、协议栈常见定位点

| 现象 | 优先检查 |
| --- | --- |
| HCI 命令超时 | `src/hci/`、`src/hci/hdi_client.cpp`（动态库加载与符号绑定结果） |
| 控制器事件未处理 | `src/hci/evt/` |
| ACL 连接失败 | `src/btm/btm_acl.c`、`src/hci/acl/hci_acl.c` |
| BLE 扫描/广播异常 | `src/gap/gap_le_scan.c`、`gap_le_adv.c` |
| ATT/GATT 异常 | `src/att/att_*.c`、`src/btif/profiles/gatt/` |
| L2CAP 通道异常 | `src/l2cap/` |
| ISO/LE Audio 异常 | `src/iso/`、`src/hci/iso/hci_iso.c` |

## 四、服务侧状态

本仓不再包含 SA 1130、server/service/ipc 和 `bluetooth_service.cfg`。以下调试属于 `bluetooth` 仓：

```text
hidumper -s 1130 -a '-h'
hidumper -s 1130 -a '-br'
bluetooth_service.cfg
bt_config.xml
```

协议栈启动失败时，先确认 `bluetooth` 仓的 server 是否完成 HDI 初始化和 `btstack` 的 `get_bt_interface()` 调用，再检查本仓 HCI 日志。

## 五、测试调试

单元测试和测试目标说明见 `test.md`。交互测试需要真实控制器，部分用例需要双机环境，不建议在普通 TDD 批跑中执行。
