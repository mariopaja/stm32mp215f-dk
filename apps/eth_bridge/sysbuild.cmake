# Copyright (c) 2026 Mario Paja
# SPDX-License-Identifier: Apache-2.0

# The main image is the Cortex-A35 bridge (a35/); add the Cortex-M33 side
ExternalZephyrProject_Add(
  APPLICATION eth_bridge_m33
  SOURCE_DIR ${APP_DIR}/m33
  BOARD stm32mp215f_dk/stm32mp215fxx/m33
)
