# Zephyr on STM32MP215F-DK (Cortex-A35 + Cortex-M33)

Run Zephyr on both cores of the STM32MP215F-DK, without Linux, OP-TEE or U-Boot:

```
Boot ROM → TF-A BL2 (DDR, clocks) ─┬─ starts Cortex-M33 → Zephyr (DDR 0x80100000)
                                   └─ BL31 → Cortex-A35 → Zephyr, AArch64 (DDR 0x84000000)
```

TF-A is ST's v2.14-stm32mp with two patches (`firmware/patches/tf-a`): BL2 loads the M33
image from the FIP `scp-fw` slot and starts it, opens the Zephyr DDR windows to the normal
world (normally OP-TEE's job), and leaves the IWDG watchdog stopped.

## Setup

```bash
west init -m https://github.com/morping/stm32mp215f-dk mp215-ws
cd mp215-ws && west update
west zephyr-export && pip install -r zephyr/scripts/requirements.txt
```

Also needed: the Zephyr SDK and STM32CubeProgrammer (on WSL, the Windows install is used:
the USB device re-enumerates during loading, faster than `usbipd` can re-attach it).

## Build

One sysbuild build produces both images (`apps/hello/a35` and `apps/hello/m33`; the top level only holds the sysbuild glue):

```bash
west build --sysbuild -b stm32mp215f_dk/stm32mp215fxx/a35 mp215-zephyr/apps/hello
```

Or build the two cores separately and pass the build directories (or `zephyr.bin` files):

```bash
west build -b stm32mp215f_dk/stm32mp215fxx/a35 <a35 app> -d build_a35
west build -b stm32mp215f_dk/stm32mp215fxx/m33 <m33 app> -d build_m33
west mp215-flash --a35 build_a35 --m33 build_m33
```

## Flash and run

Boot switches (SW1 = BOOT0/BOOT1, SW2 = BOOT2/BOOT3):

| BOOT0 | BOOT1 | BOOT2 | BOOT3 | Mode |
|---|---|---|---|---|
| 0 | 0 | 0 | 0 | USB (CubeProgrammer, on the USB-C port) |
| 1 | 0 | 0 | 0 | microSD card |

| Command | What it does |
|---|---|
| `west mp215-flash` | writes the microSD card over USB-C (switches 0000, reset first), then set BOOT0=1 and reset |
| `west mp215-run` | RAM boot over USB-C for quick tests, nothing written (switches 0000, reset first) |
| `west mp215-sdimg` | writes `build/mp215-sdcard.img` to put on a card with Etcher/`dd` (BOOT0=1) |

`mp215-flash` loads a flasher (TF-A + OP-TEE + U-Boot `stm32prog`) into RAM, which writes
the card. The card itself holds only TF-A and the FIP with both Zephyr images.

Consoles: A35 and TF-A on USART2 = ST-LINK virtual COM port; M33 on UART4 (PH7/PH8) by default.

## Memory map (DDR)

| Range | Use | Access |
|---|---|---|
| `0x80000000`–`0x81400000` | M33 Zephyr (code `0x80100000`, data `0x80a00000`) | non-secure, A35 + M33 |
| `0x81fc0000`–`0x84000000` | BL31 context, (unused) OP-TEE area | secure |
| `0x84000000`–`0x86000000` | A35 Zephyr | non-secure, A35 |

## Repository

| Path | Content |
|---|---|
| `west.yml` | pins Zephyr (with STM32MP215 Cortex-A35 support) and hal_stm32 |
| `apps/hello` | example: `a35/` and `m33/` apps, built together by sysbuild or each on its own |
| `scripts/` | the `west mp215-*` commands |
| `firmware/prebuilt` | boot firmware used by the commands (`SHA256SUMS`) |
| `firmware/build_firmware.sh` | rebuilds `prebuilt/` from pinned ST sources + patches |
| `firmware/tools` | FIP packer and GPT writer (no `fiptool`/`sgdisk` needed) |

## Rebuilding the firmware

Only needed to change the boot firmware. Sources (all from github.com/STMicroelectronics):

| Component | Branch | Commit | License |
|---|---|---|---|
| arm-trusted-firmware | v2.14-stm32mp | `2b8feb9eee64` + `firmware/patches/tf-a` | BSD-3-Clause |
| optee_os (flasher only) | 4.8.0-stm32mp | `e7f999a40ee2` | BSD-2-Clause |
| u-boot (flasher only) | v2026.04-stm32mp | `89a83818f9c0`, unmodified | GPL-2.0+ |
| DDR PHY firmware | from TF-A tree | | ST license |

```bash
sudo apt install bison flex libssl-dev   # U-Boot host tools
mp215-zephyr/firmware/build_firmware.sh  # sources go to ../firmware-src
```

## Limitations

- IWDG is not running; a product should have Zephyr feed it instead.
- No inter-core communication set up yet (IPCC/OpenAMP).
- The Cube ADC and UART-DMA LL helpers truncate pointers on AArch64; fix before using those on the A35.

## License

Apache-2.0 (see `LICENSE`), except `firmware/prebuilt`, `firmware/patches` and the files under
`firmware/prebuilt/uuid`, which keep the licenses of the projects they come from (table above).
