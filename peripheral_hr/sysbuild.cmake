# Copyright (c) 2023 Nordic Semiconductor ASA
# SPDX-License-Identifier: Apache-2.0

if(SB_CONFIG_NET_CORE_IMAGE_HCI_IPC)
  # For builds in the nrf5340, we build the netcore image with the controller

  set(NET_APP hci_ipc)
  set(NET_APP_SRC_DIR ${ZEPHYR_BASE}/samples/bluetooth/${NET_APP})

  ExternalZephyrProject_Add(
    APPLICATION ${NET_APP}
    SOURCE_DIR  ${NET_APP_SRC_DIR}
    BOARD       ${SB_CONFIG_NET_CORE_BOARD}
  )

  set(${NET_APP}_EXTRA_CONF_FILE
   ${ZEPHYR_BASE}/samples/bluetooth/peripheral_hr/overlay-bt_ll_sw_split.conf
   CACHE INTERNAL ""
  )

  native_simulator_set_child_images(${DEFAULT_IMAGE} ${NET_APP})
endif()

native_simulator_set_final_executable(${DEFAULT_IMAGE})

# XIAO BLE: build/merged.uf2 holds MCUboot plus the signed app, for copying to
# the board's UF2 drive (double-tap reset). Zephyr's own UF2 output only covers
# a single image, so the two hex files are merged first; same scripts and
# family ID as Zephyr's CONFIG_BUILD_OUTPUT_UF2.
if(SB_CONFIG_BOOTLOADER_MCUBOOT AND "${BOARD}" STREQUAL "xiao_ble")
  set(mcuboot_hex ${CMAKE_BINARY_DIR}/mcuboot/zephyr/zephyr.hex)
  set(app_signed_hex ${CMAKE_BINARY_DIR}/${DEFAULT_IMAGE}/zephyr/zephyr.signed.hex)

  add_custom_command(
    OUTPUT ${CMAKE_BINARY_DIR}/merged.hex ${CMAKE_BINARY_DIR}/merged.uf2
    COMMAND ${PYTHON_EXECUTABLE} ${ZEPHYR_BASE}/scripts/build/mergehex.py
            -o ${CMAKE_BINARY_DIR}/merged.hex ${mcuboot_hex} ${app_signed_hex}
    COMMAND ${PYTHON_EXECUTABLE} ${ZEPHYR_BASE}/scripts/build/uf2conv.py
            -c -f 0xADA52840 -o ${CMAKE_BINARY_DIR}/merged.uf2 ${CMAKE_BINARY_DIR}/merged.hex
    DEPENDS mcuboot ${DEFAULT_IMAGE}
    VERBATIM
  )
  add_custom_target(merged_uf2 ALL
    DEPENDS ${CMAKE_BINARY_DIR}/merged.uf2
  )
endif()
