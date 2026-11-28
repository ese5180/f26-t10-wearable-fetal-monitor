# SPDX-License-Identifier: Apache-2.0

cmake_minimum_required(VERSION 3.28.0)

# nRF Cloud project key (git-ignored, see private.conf.example)
if(EXISTS ${CMAKE_CURRENT_LIST_DIR}/private.conf)
  list(APPEND EXTRA_CONF_FILE ${CMAKE_CURRENT_LIST_DIR}/private.conf)
endif()

find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(peripheral_hr)

FILE(GLOB app_sources src/*.c)
target_sources(app PRIVATE
  ${app_sources}
  )

zephyr_library_include_directories(${ZEPHYR_BASE}/samples/bluetooth)

# Fetal heart rate wire format shared with the gateway (src/fhr.c)
target_sources(app PRIVATE
  ${CMAKE_CURRENT_SOURCE_DIR}/../common/fhr_wire/fhr_wire.c
  ${CMAKE_CURRENT_SOURCE_DIR}/../common/fhr_wire/fhr_ledger.c)
target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/fhr_wire)

# Certificate handshake shared with the gateway (src/secure_pairing.c)
if(CONFIG_WEARABLE_SECURE_PAIRING)
  target_sources(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/sonic_auth/sonic_auth.c)
  target_include_directories(app PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../common/sonic_auth)
endif()

# From NCS peripheral_mds: Memfault metrics, trace reasons and platform config
zephyr_include_directories(memfault_config)
