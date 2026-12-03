# Copyright (c) 2026 Mario Paja
# SPDX-License-Identifier: Apache-2.0

# This app runs on the Cortex-A35; build the Cortex-M33 image alongside it
ExternalZephyrProject_Add(
  APPLICATION dual_hello_m33
  SOURCE_DIR ${APP_DIR}/m33
  BOARD stm32mp215f_dk/stm32mp215fxx/m33
)
