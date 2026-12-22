# Vendored Eclipse ThreadX Runtime Libraries (MIT License)

Exact upstream commits vendored without modification (runtime C/H sources and `LICENSE.txt` only):

| Component | Repository | Commit SHA | Subdirectories |
| --- | --- | --- | --- |
| FileX | https://github.com/eclipse-threadx/filex | `6f6caab57ea531fa7ebdc28e0e98f461e12e1056` | `common/inc`, `common/src` |
| USBX | https://github.com/eclipse-threadx/usbx | `d947676a22b9e0aa569bab818e592b1b75a685d3` | `common/core`, `common/usbx_device_classes` |
| NetX Duo | https://github.com/eclipse-threadx/netxduo | `c690f59f9a5195c465153e90ef56b865337a8a62` | `common`, `crypto_libraries`, `nx_secure`, `tsn`, `addons/{BSD,dhcp,dns,mqtt,ptp,sntp}` |

All components are licensed under the MIT License (see each component's `LICENSE.txt`).
Custom NexRT integration shims, port headers, and zero-heap C++ wrappers live in `middleware/threadx_compat/` and `include/rtos_*.hpp`.
