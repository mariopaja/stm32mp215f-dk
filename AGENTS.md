# AGENTS.md

Guide for AI coding agents and contributors working on this repository: Zephyr on the
STM32MP215F-DK, Cortex-A35 (AArch64) + Cortex-M33, booted by TF-A without OP-TEE/U-Boot/Linux.
`README.md` is the user guide; this file covers how to work on the code.

## Repositories

| What | Where | Notes |
|---|---|---|
| This repo (west manifest + Zephyr module) | `mariopaja/stm32mp215f-dk` | apps, west commands, prebuilt firmware |
| Zephyr with the A35 support | `mariopaja/zephyr`, branch `stm32mp215f-dk/a35` | pinned by `west.yml`: SoC `soc/st/stm32/stm32mp2x/a35/`, DTS `dts/arm64/st/mp2/`, board `boards/st/stm32mp215f_dk/*a35*` |
| TF-A | `mariopaja/arm-trusted-firmware`, branch `zephyr-m33-load-v2.14` | same commits as `firmware/patches/tf-a/` |

Board and SoC changes belong in the Zephyr fork; drivers that are not upstream yet, apps,
scripts and firmware belong here.

## Setup and build

```bash
west init -m https://github.com/mariopaja/stm32mp215f-dk mp215-ws
cd mp215-ws && west update
west build --sysbuild -b stm32mp215f_dk/stm32mp215fxx/a35 mp215-zephyr/apps/hello
```

- Board targets: `stm32mp215f_dk/stm32mp215fxx/a35` and `stm32mp215f_dk/stm32mp215fxx/m33`.
- Apps under `apps/` have `a35/` and `m33/` subfolders; the top-level `CMakeLists.txt` +
  `sysbuild.cmake` build both. Each subfolder also builds on its own.
- Every load needs both images: BL2 fails if the M33 slot of the FIP is empty.

## Running on hardware

Commands (`scripts/mp215.py`): `west mp215-run` (RAM boot over USB), `west mp215-flash` (write
the SD card over USB), `west mp215-sdimg` (card image). They take images from `-d <build dir>`
(sysbuild) or `--a35/--m33 <build dir or zephyr.bin>`.

- Boot switches: SW2 = BOOT0/BOOT1, SW1 = BOOT2/BOOT3. 0000 = USB download, BOOT0=1 = SD card.
- **A human must press reset** before every USB load: the ST-LINK cannot reset the board once TF-A
  runs, and the ROM's USB mode after a software reset is unreliable. Ask, don't loop.
- Consoles, 115200 8N1: TF-A + A35 on USART2 (ST-LINK VCP, `/dev/ttyACM0` on WSL), M33 on UART4
  (VCPM33). Only one reader per serial port, or output gets garbled.
- WSL: keep the DFU device (`0483:df11`) on Windows; the commands run the Windows CubeProgrammer
  because `usbipd` re-attaches too slowly for the USB re-enumerations. Attach only the ST-LINK.
- `west mp215-run` reports an error after partition 0x03 (CubeProgrammer waits for U-Boot): normal.
- Ask the board owner before writing the SD card; it erases the card.

## Boot firmware

`firmware/prebuilt/` is what the commands use; rebuild it only when changing TF-A:
`firmware/build_firmware.sh` (fetches pinned ST sources, applies `patches/tf-a/*`, builds TF-A,
OP-TEE and U-Boot; needs `bison flex libssl-dev`). New TF-A change: commit on the TF-A fork
branch, `git format-patch` into `firmware/patches/tf-a/`, rerun the script, test on the board,
commit the patches and `prebuilt/` together.

Without OP-TEE, TF-A BL2 must prepare the normal world (`STM32MP_M33_FW=1`). Symptoms when a
step is missing, all silent:

| Missing | Symptom |
|---|---|
| RISAF DDR window / NS mapping in BL2 | A35 jumps to empty memory, no output |
| GPIO bank release (`GPIOx_SECCFGR`) | pin config writes ignored, registers read 0 |
| bus master release (RIMU) + CID0 in DDR windows | DMA reads zeros (Ethernet TX timeouts, RBU) |
| PMIC `v3v3` (GPO1) on | Ethernet PHY unpowered, MDIO reads 0x0000 |
| PLL6 / flexgen 54-55 | Ethernet MAC software reset times out |
| IPCC1 C1/C2 SEC/PRIV/CID cleared | mailbox writes ignored |
| STGEN (flexgen 33) on HSE | A35 time runs about 1% off: STGEN stays on the HSI RC oscillator |

When a peripheral "does nothing" on the A35, check these firewall/security registers first,
then compare with what OP-TEE configures in `core/arch/arm/dts/stm32mp215f-dk-ca35tdcid-*.dtsi`.

Build traps:
- Zephyr SDK GCC adds `-Tpicolibc.ld` when it drives the link: build TF-A with
  `LD=<prefix>ld.bfd ENABLE_LTO=0`.
- TF-A does not rebuild when only make flags change: use a separate `BUILD_BASE` per variant.
- `fiptool`/`sgdisk`/`sfdisk` are not needed: `firmware/tools/pack_fip.py` and `write_gpt.py`.

## AArch64 notes

- ST's Cube HAL for the CA35 targets AArch32: `soc/.../a35/core_ca.h`, `cmsis_core.h`,
  `irq_ctrl.h` in the Zephyr fork are stand-ins. Add missing intrinsics there.
- The HAL stores DMA addresses in `uint32_t`: DMA memory must stay below 4 GiB (asserted for
  Ethernet). ADC and UART-DMA LL helpers truncate pointers and are not fixed yet.
- Shared memory between the cores: a `zephyr,memory-region` node with `zephyr,memory-attr = <0>`
  is mapped non-cacheable on the A35; the M33 runs without data cache.
- The M33 starts before the A35 (BL2 releases it first): code on the M33 must not trust shared
  state left in DDR by a previous run.

## Memory map

| DDR range | Use |
|---|---|
| `0x80100000` / `0x80a00000` | M33 code / data |
| `0x81200000`, 64 KB | IPC shared memory (apps' overlays) |
| `0x81fc0000`–`0x84000000` | secure (BL31 context, OP-TEE area) |
| `0x84000000`, 32 MB | A35 Zephyr |
| `0x87000000` | TF-A USB download buffer: keep outside the non-secure windows |

## Conventions

- Commits: signed off (`-s`), no AI co-author trailers, small and self-contained; Zephyr commits
  follow Zephyr style (`area: subarea: summary`) and pass `scripts/ci/check_compliance.py`.
- New files: `Copyright (c) <year> Mario Paja` + `SPDX-License-Identifier: Apache-2.0`.
- Changes to shared Zephyr code (e.g. STM32 Ethernet/EXTI drivers) must keep other STM32 boards
  building; check a few (`nucleo_h743zi`, `stm32mp135f_dk`, `nucleo_h563zi`).
- Report hardware results honestly: what ran on the board vs. what only built.
