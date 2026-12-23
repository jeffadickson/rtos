# Eclipse ThreadX MIT runtime libraries integrated via NexRT zero-heap compatibility shims.
# On firmware builds all options default OFF so existing nano/flight footprints stay unchanged.
# On host builds all 5 libraries are built unconditionally so CTest covers the full suite.

set(NXR_TX_COMPAT_DIR "${CMAKE_SOURCE_DIR}/middleware/threadx_compat")
set(NXR_TX_VENDOR_DIR "${CMAKE_SOURCE_DIR}/third_party/eclipse-threadx")

set(_nxr_build_tx_compat OFF)
set(_nxr_build_nx_crypto OFF)
set(_nxr_build_filex OFF)
set(_nxr_build_usbx OFF)
set(_nxr_build_netxduo OFF)
set(_nxr_build_netxduo_bsd OFF)
set(_nxr_build_posix OFF)
set(_nxr_build_posix_fs OFF)

if(NOT RTOS_BUILD_FIRMWARE)
  set(_nxr_build_tx_compat ON)
  set(_nxr_build_nx_crypto ON)
  set(_nxr_build_filex ON)
  set(_nxr_build_usbx ON)
  set(_nxr_build_netxduo ON)
  set(_nxr_build_netxduo_bsd ON)
  set(_nxr_build_posix_fs ON)
else()
  if(RTOS_THREADX_COMPAT OR RTOS_NETXDUO OR RTOS_NETXDUO_BSD)
    set(_nxr_build_tx_compat ON)
  endif()
  if(RTOS_NX_CRYPTO OR RTOS_NETXDUO OR RTOS_NETXDUO_BSD)
    set(_nxr_build_nx_crypto ON)
  endif()
  if(RTOS_FILEX)
    set(_nxr_build_filex ON)
  endif()
  if(RTOS_USBX)
    set(_nxr_build_usbx ON)
  endif()
  if(RTOS_NETXDUO OR RTOS_NETXDUO_BSD)
    set(_nxr_build_netxduo ON)
  endif()
  if(RTOS_NETXDUO_BSD)
    set(_nxr_build_netxduo_bsd ON)
  endif()
  if(RTOS_POSIX_PTHREADS)
    if(NOT RTOS_SYNC)
      message(FATAL_ERROR "RTOS_POSIX_PTHREADS requires RTOS_SYNC")
    endif()
    set(_nxr_build_posix ON)
    if(RTOS_FILEX)
      set(_nxr_build_posix_fs ON)
    endif()
  endif()
endif()

# Shared zero-heap xorshift32 PRNG (avoids duplicate symbols when tx_compat + nx_crypto link together).
if(_nxr_build_tx_compat OR _nxr_build_nx_crypto)
  add_library(nexrt_tx_rand STATIC "${NXR_TX_COMPAT_DIR}/src/nx_nexrt_rand.c")
  target_compile_options(nexrt_tx_rand PRIVATE $<$<COMPILE_LANGUAGE:C>:-std=c11> -Os -ffunction-sections -fdata-sections)
endif()

# 1. Zero-heap azrtos::threadx compatibility shim + OpenOCD/J-Link viewer globals + TraceX writer
if(_nxr_build_tx_compat)
  add_library(nexrt_tx_compat STATIC "${NXR_TX_COMPAT_DIR}/src/tx_pools.c")
  if(RTOS_BUILD_FIRMWARE)
    target_sources(nexrt_tx_compat PRIVATE "${NXR_TX_COMPAT_DIR}/src/tx_nexrt_firmware.cpp")
    set(_nxr_tx_drv "")
    if(RTOS_TARGET_ID MATCHES "^imxrt1180-")
      set(_nxr_tx_drv "${CMAKE_SOURCE_DIR}/drivers/imxrt1180")
    elseif(RTOS_TARGET_ID STREQUAL "hercules-rm57l")
      set(_nxr_tx_drv "${CMAKE_SOURCE_DIR}/drivers/hercules")
    elseif(RTOS_TARGET_ID STREQUAL "frdm-mcxn947")
      set(_nxr_tx_drv "${CMAKE_SOURCE_DIR}/drivers/mcxn947")
    elseif(RTOS_TARGET_ID STREQUAL "am243x-r5f")
      set(_nxr_tx_drv "${CMAKE_SOURCE_DIR}/drivers/am243x")
    elseif(RTOS_TARGET_ID STREQUAL "esp32-p4-rv32")
      set(_nxr_tx_drv "${CMAKE_SOURCE_DIR}/drivers/esp32p4")
    elseif(RTOS_TARGET_ID STREQUAL "esp32-s3-lx7")
      set(_nxr_tx_drv "${CMAKE_SOURCE_DIR}/drivers/esp32s3")
    elseif(RTOS_TARGET_ID STREQUAL "pico2-w-rp2350")
      set(_nxr_tx_drv "${CMAKE_SOURCE_DIR}/drivers/pico2w")
    endif()
    target_include_directories(nexrt_tx_compat PRIVATE "${CMAKE_SOURCE_DIR}/ports/${RTOS_TARGET_ID}" ${_nxr_tx_drv})
    target_compile_definitions(nexrt_tx_compat PUBLIC RTOS_BUILD_FIRMWARE=1)
    target_compile_options(nexrt_tx_compat PRIVATE -Os -ffunction-sections -fdata-sections)
  else()
    target_sources(nexrt_tx_compat PRIVATE "${NXR_TX_COMPAT_DIR}/src/tx_host_pthread.cpp")
    target_compile_definitions(nexrt_tx_compat PUBLIC RTOS_BUILD_FIRMWARE=0)
    target_link_libraries(nexrt_tx_compat PUBLIC pthread)
  endif()
  target_include_directories(nexrt_tx_compat PUBLIC "${NXR_TX_COMPAT_DIR}/inc")
  target_link_libraries(nexrt_tx_compat PUBLIC rtos_options nexrt_tx_rand)
  target_compile_options(nexrt_tx_compat PRIVATE $<$<COMPILE_LANGUAGE:C>:-std=c11 -Wno-unused-parameter>)
  add_library(azrtos::threadx ALIAS nexrt_tx_compat)
endif()

# 2. Standalone NetX Crypto (AES-GCM, SHA-256, HMAC, HKDF, ECDH, ECDSA, RSA, DRBG)
if(_nxr_build_nx_crypto)
  file(GLOB NXR_NX_CRYPTO_SRCS "${NXR_TX_VENDOR_DIR}/netxduo/crypto_libraries/src/*.c")
  add_library(nexrt_nx_crypto STATIC ${NXR_NX_CRYPTO_SRCS})
  target_include_directories(nexrt_nx_crypto PUBLIC
    "${NXR_TX_COMPAT_DIR}/ports/nx_crypto"
    "${NXR_TX_VENDOR_DIR}/netxduo/crypto_libraries/inc"
    "${CMAKE_SOURCE_DIR}/include")
  target_compile_definitions(nexrt_nx_crypto PUBLIC NX_CRYPTO_STANDALONE_ENABLE)
  target_compile_options(nexrt_nx_crypto PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-std=c11 -w>
    -Os -ffunction-sections -fdata-sections)
  target_link_libraries(nexrt_nx_crypto PUBLIC nexrt_tx_rand)
  add_library(nexrt::nx_crypto ALIAS nexrt_nx_crypto)
endif()

# 3. Standalone FileX (FAT12/16/32/exFAT + Fault-Tolerant journaling)
if(_nxr_build_filex)
  file(GLOB NXR_FILEX_SRCS "${NXR_TX_VENDOR_DIR}/filex/common/src/*.c")
  add_library(nexrt_filex STATIC
    ${NXR_FILEX_SRCS}
    "${NXR_TX_COMPAT_DIR}/src/fx_nexrt_ram_driver.cpp")
  target_include_directories(nexrt_filex PUBLIC
    "${NXR_TX_COMPAT_DIR}/ports/filex"
    "${NXR_TX_VENDOR_DIR}/filex/common/inc"
    "${CMAKE_SOURCE_DIR}/include")
  target_compile_definitions(nexrt_filex PUBLIC FX_STANDALONE_ENABLE FX_INCLUDE_USER_DEFINE_FILE)
  target_compile_options(nexrt_filex PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-std=c11 -w>
    -Os -ffunction-sections -fdata-sections)
  target_link_libraries(nexrt_filex PUBLIC rtos_options)
  add_library(nexrt::filex ALIAS nexrt_filex)
endif()

# 4. Standalone USBX Device Stack (CDC-ACM; excludes ux_dcd_sim_slave which needs _ux_system_host)
if(_nxr_build_usbx)
  file(GLOB NXR_USBX_CORE_SRCS
    "${NXR_TX_VENDOR_DIR}/usbx/common/core/src/ux_device_stack_*.c"
    "${NXR_TX_VENDOR_DIR}/usbx/common/core/src/ux_system_*.c"
    "${NXR_TX_VENDOR_DIR}/usbx/common/core/src/ux_utility_*.c")
  list(FILTER NXR_USBX_CORE_SRCS EXCLUDE REGEX "ux_utility_pci_(read|write)\\.c$")
  file(GLOB NXR_USBX_CDC_SRCS
    "${NXR_TX_VENDOR_DIR}/usbx/common/usbx_device_classes/src/ux_device_class_cdc_acm_*.c")
  add_library(nexrt_usbx STATIC
    ${NXR_USBX_CORE_SRCS}
    ${NXR_USBX_CDC_SRCS}
    "${NXR_TX_COMPAT_DIR}/src/ux_nexrt_port.cpp")
  target_include_directories(nexrt_usbx PUBLIC
    "${NXR_TX_COMPAT_DIR}/ports/usbx"
    "${NXR_TX_VENDOR_DIR}/usbx/common/core/inc"
    "${NXR_TX_VENDOR_DIR}/usbx/common/usbx_device_classes/inc"
    "${CMAKE_SOURCE_DIR}/include")
  target_compile_definitions(nexrt_usbx PUBLIC UX_STANDALONE UX_INCLUDE_USER_DEFINE_FILE UX_DEVICE_SIDE_ONLY)
  target_compile_options(nexrt_usbx PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-std=c11 -w>
    -Os -ffunction-sections -fdata-sections)
  add_library(nexrt::usbx ALIAS nexrt_usbx)
endif()

# 5. NetX Duo (IPv4 + IPv6 + TSN) layered over azrtos::threadx
if(_nxr_build_netxduo)
  file(GLOB NXR_NX_COMMON_SRCS "${NXR_TX_VENDOR_DIR}/netxduo/common/src/*.c")
  file(GLOB NXR_NX_TSN_SRCS "${NXR_TX_VENDOR_DIR}/netxduo/tsn/src/*.c")
  add_library(nexrt_netxduo STATIC
    ${NXR_NX_COMMON_SRCS}
    ${NXR_NX_TSN_SRCS}
    "${NXR_TX_COMPAT_DIR}/src/nx_nexrt_eth_driver.cpp")
  target_include_directories(nexrt_netxduo PUBLIC
    "${NXR_TX_COMPAT_DIR}/ports/netxduo"
    "${NXR_TX_COMPAT_DIR}/inc"
    "${NXR_TX_VENDOR_DIR}/netxduo/common/inc"
    "${NXR_TX_VENDOR_DIR}/netxduo/tsn/inc"
    "${CMAKE_SOURCE_DIR}/include")
  target_compile_definitions(nexrt_netxduo PUBLIC NX_INCLUDE_USER_DEFINE_FILE)
  target_compile_options(nexrt_netxduo PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-std=c11 -w>
    -Os -ffunction-sections -fdata-sections)
  target_link_libraries(nexrt_netxduo PUBLIC azrtos::threadx rtos_options)
  if(TARGET rtos_ethernet)
    target_link_libraries(nexrt_netxduo PUBLIC rtos_ethernet)
  endif()
  add_library(nexrt::netxduo ALIAS nexrt_netxduo)
endif()

# 6. NetX Duo BSD 4.3 sockets addon (native nx_bsd_* API, timer-driven timeouts, zero extra thread)
if(_nxr_build_netxduo_bsd)
  add_library(nexrt_netxduo_bsd STATIC "${NXR_TX_VENDOR_DIR}/netxduo/addons/BSD/nxd_bsd.c")
  target_include_directories(nexrt_netxduo_bsd PUBLIC "${NXR_TX_VENDOR_DIR}/netxduo/addons/BSD")
  target_compile_definitions(nexrt_netxduo_bsd PUBLIC NX_BSD_TIMEOUT_PROCESS_IN_TIMER NX_BSD_ENABLE_NATIVE_API)
  target_compile_options(nexrt_netxduo_bsd PRIVATE
    $<$<COMPILE_LANGUAGE:C>:-std=c11 -w>
    -Os -ffunction-sections -fdata-sections)
  target_link_libraries(nexrt_netxduo_bsd PUBLIC nexrt::netxduo)
  add_library(nexrt::netxduo_bsd ALIAS nexrt_netxduo_bsd)
endif()

# 7. Zero-heap POSIX pthreads + Pthreads+ real-time extensions (firmware static library)
set(NXR_POSIX_DIR "${CMAKE_SOURCE_DIR}/middleware/posix_pthreads")
if(_nxr_build_posix)
  add_library(nexrt_posix STATIC "${NXR_POSIX_DIR}/src/nxr_pthread.cpp")
  target_include_directories(nexrt_posix PUBLIC "${NXR_POSIX_DIR}/inc" "${NXR_POSIX_DIR}/inc/posix")
  target_link_libraries(nexrt_posix PUBLIC rtos_options)
  target_compile_options(nexrt_posix PRIVATE -Os -ffunction-sections -fdata-sections)
  add_library(nexrt::posix ALIAS nexrt_posix)
endif()

# 8. Zero-heap POSIX file descriptor wrapper over standalone FileX
if(_nxr_build_posix_fs)
  add_library(nexrt_posix_fs STATIC "${NXR_POSIX_DIR}/src/nxr_posix_fs.cpp")
  target_include_directories(nexrt_posix_fs PUBLIC "${NXR_POSIX_DIR}/inc")
  target_link_libraries(nexrt_posix_fs PUBLIC nexrt::filex rtos_options)
  target_compile_options(nexrt_posix_fs PRIVATE -Os -ffunction-sections -fdata-sections)
  add_library(nexrt::posix_fs ALIAS nexrt_posix_fs)
endif()
