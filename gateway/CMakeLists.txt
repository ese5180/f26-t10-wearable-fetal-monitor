# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.28.0)

# Wi-Fi credentials and nRF Cloud project key (git-ignored, see private.conf.example)
if(EXISTS ${CMAKE_CURRENT_LIST_DIR}/private.conf)
  list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/private.conf)
endif()

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(gateway)

# src/ble, src/uplink, src/xiao: see src/main.c and README.md
FILE(GLOB_RECURSE app_sources src/*.c)
target_sources(app PRIVATE ${app_sources})

# Fetal heart rate wire format shared with the XIAO (src/ble/fhr_client.c)
target_sources(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/fhr_wire/fhr_wire.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/fhr_wire)

# Certificate handshake shared with the XIAO (src/ble/secure_pairing.c)
if(CONFIG_GATEWAY_SECURE_PAIRING)
  target_sources(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/sonic_auth/sonic_auth.c)
  target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/sonic_auth)
endif()

# smp_rx_req() for the SMP-over-GATT client transport (src/ble/smp_bt_client.c)
target_include_directories(app PRIVATE ${ZEPHYR_BASE}/subsys/mgmt/mcumgr/transport/include)
# MCUboot image header definitions, used by the MCUmgr image client headers
target_link_libraries(app PRIVATE MCUBOOT_BOOTUTIL)

# Memfault platform config (memfault_platform_config.h)
zephyr_include_directories(memfault_config)

# nRF70 firmware patch, stored on the external mx25r64 instead of in the app
# image (saves ~86 KB of internal flash). Same hex as NCS generates for
# SB_CONFIG_WIFI_PATCHES_EXT_FLASH_STORE: the patch placed at its partition,
# addressed in the QSPI memory-mapped range so the programmer writes it to
# external flash. Flashed by sysbuild.cmake. The driver checks its SHA-256 at boot.
if(CONFIG_NRF_WIFI_PATCHES_EXT_FLASH_STORE)
  dt_nodelabel(nrf70_patch_part NODELABEL nrf70_fw_partition REQUIRED)
  dt_reg_addr(nrf70_patch_addr PATH ${nrf70_patch_part})
  dt_nodelabel(qspi_node NODELABEL qspi REQUIRED)
  dt_reg_addr(qspi_mm_addr PATH ${qspi_node} NAME qspi_mm)

  set(nrf70_patch_bin ${ZEPHYR_NRFXLIB_MODULE_DIR}/nrf_wifi/bin/ncs/default/nrf70.bin)
  add_custom_command(
    OUTPUT ${CMAKE_BINARY_DIR}/nrf70.hex
    COMMAND ${PYTHON_EXECUTABLE} -c
      "import sys, intelhex; intelhex.bin2hex(sys.argv[1], sys.argv[2], int(sys.argv[3], 16) + int(sys.argv[4], 16))"
      ${nrf70_patch_bin} ${CMAKE_BINARY_DIR}/nrf70.hex ${nrf70_patch_addr} ${qspi_mm_addr}
    DEPENDS ${nrf70_patch_bin}
    VERBATIM
  )
  add_custom_target(nrf70_patch_hex ALL DEPENDS ${CMAKE_BINARY_DIR}/nrf70.hex)
endif()

# memfault_metrics_heartbeat_config.def
zephyr_include_directories(${CMAKE_CURRENT_SOURCE_DIR})
