# communication_bluetooth_service

## Overview

This repository contains the OpenHarmony Bluetooth protocol stack and vendor service; the HDI adapter is provided by the `bluetooth` repository.

The system Bluetooth service (SA 1130), server/service/ipc, profile services and SA startup configuration have moved to the paired `bluetooth` repository:

```text
foundation/communication/bluetooth
```

## Layout

```text
services/bluetooth/stack/          Protocol stack (btstack)
services/bluetooth/stack/vendor/   Vendor service
services/bluetooth/common/         Shared protocol stack headers
test/                              Stack, vendor and btif tests
```

The HDI adapter is consumed through `bluetooth:bluetooth_hdi_adapter`; its public C header can be used from C and common C++ builds.

## Build

Run from the OpenHarmony source root:

```bash
./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/services/bluetooth/stack:btstack

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/services/bluetooth/stack/vendor:bt_vendor_service
```

## Test

```bash
./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:stack_unittest

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:vendor_unittest

./build.sh -p wukong100 --ccache \
  -T foundation/communication/bluetooth_service/test:btif_unittest
```

`stack_unittest` contains pure logic tests only. Controller interaction and dual-device peer tests are separate manual targets that require a real controller or peer device; they are not suitable for normal TDD batch execution.
