if(CONFIG_SONIC_MCUBOOT_HUK)
  zephyr_library()
  zephyr_library_sources(load_huk.c)
endif()
