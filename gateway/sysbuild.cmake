# Copyright (c) 2023 Nordic Semiconductor ASA
# SPDX-License-Identifier: Apache-2.0

# The network core image (NCS ipc_radio) comes from SB_CONFIG_NETCORE_IPC_RADIO
# in sysbuild.conf; its extra configuration is in sysbuild/ipc_radio.conf.

# Flash the nRF70 firmware patch (built by CMakeLists.txt into the app's build
# directory) to its external flash partition as part of "west flash".
include(${ZEPHYR_NRF_MODULE_DIR}/sysbuild/image_flasher.cmake)
add_image_flasher(NAME nrf70_patch HEX_FILE ${CMAKE_BINARY_DIR}/${DEFAULT_IMAGE}/nrf70.hex)
