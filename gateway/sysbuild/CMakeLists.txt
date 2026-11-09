# Sysbuild entry point: Zephyr's default (share/sysbuild/template), plus a
# local sysbuild module (nrf70_patch_ext/) that keeps the nRF70 Wi-Fi firmware
# patch on external flash. See nrf70_patch_ext/CMakeLists.txt for why.

list(APPEND EXTRA_ZEPHYR_MODULES ${CMAKE_CURRENT_LIST_DIR}/nrf70_patch_ext)

find_package(Sysbuild REQUIRED HINTS $ENV{ZEPHYR_BASE})

project(sysbuild LANGUAGES)
