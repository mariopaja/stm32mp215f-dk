# Copyright (c) 2026 Mario Paja
# SPDX-License-Identifier: Apache-2.0

# Sysbuild entry point: this image is a35/ (config and sources taken from
# there), sysbuild.cmake adds m33/. Each of them also builds on its own.
cmake_minimum_required(VERSION 3.20.0)
set(APPLICATION_CONFIG_DIR ${CMAKE_CURRENT_LIST_DIR}/a35)
find_package(Zephyr REQUIRED HINTS $ENV{ZEPHYR_BASE})
project(hello)
target_sources(app PRIVATE a35/src/main.c)
