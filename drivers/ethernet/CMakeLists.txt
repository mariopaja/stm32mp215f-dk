# Copyright (c) 2026 Mario Paja
# SPDX-License-Identifier: Apache-2.0

if(CONFIG_ETH_SHM)
  zephyr_library()
  zephyr_library_sources(eth_shm.c)
endif()
