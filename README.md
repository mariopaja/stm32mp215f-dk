# Zephyr on STM32MP215F-DK

Zephyr on **both cores** of the STM32MP215F-DK, with no Linux, OP-TEE or U-Boot:

```
Boot ROM → TF-A BL2 (DDR, clocks) ─┬─→ Cortex-M33 → Zephyr           DDR 0x80100000
                                   └─→ BL31 → Cortex-A35 → Zephyr   DDR 0x84000000 (AArch64)
```

TF-A (ST's v2.14-stm32mp + five patches, see [Boot firmware](#boot-firmware)) comes prebuilt in
`firmware/prebuilt/`: you only build the Zephyr apps.

## Quick start

```bash
# 1. workspace
west init -m https://github.com/mariopaja/stm32mp215f-dk mp215-ws
cd mp215-ws && west update
west zephyr-export && pip install -r zephyr/scripts/requirements.txt

# 2. build both cores (one sysbuild build)
west build --sysbuild -b stm32mp215f_dk/stm32mp215fxx/a35 mp215-zephyr/apps/hello

# 3. boot switches 0000, press reset, then one of
west mp215-run      # run from RAM, nothing written
west mp215-flash    # write the microSD card, then BOOT0 = 1 and reset
```

First time with the board? Go through [Requirements](#requirements) and [Board setup](#board-setup) first.

## Requirements

| What | Notes |
|---|---|
| Zephyr SDK | with the `aarch64-zephyr-elf` (A35) and `arm-zephyr-eabi` (M33) toolchains |
| STM32CubeProgrammer | used by `mp215-run` and `mp215-flash` |
| microSD card | any size (64 MB used), blank is fine |

Outside WSL, the commands look for `STM32_Programmer_CLI` in this order: the `MP215_CUBEPROG`
variable, `PATH`, the Linux default install folder. Per host:

- **Linux**: install CubeProgrammer's udev rules (its `Drivers/rules` folder) so the DFU device
  works without root.
- **WSL**: the **Windows** CubeProgrammer is used (default install path, or set `MP215_CUBEPROG`
  to its `STM32_Programmer_CLI.exe`). Attach only the ST-LINK to WSL
  (`usbipd attach --wsl --busid <id>`, admin PowerShell) and leave the DFU device
  (`STM32 Bootloader`, `0483:df11`) on Windows: it reconnects several times while loading,
  faster than `usbipd` can re-attach it.
- **Windows, macOS** (untested): put `STM32_Programmer_CLI` on `PATH` or set `MP215_CUBEPROG`.

## Board setup

The board has no internal flash: it boots from the microSD card or over USB. Nothing needs to be
programmed beforehand, and the first `mp215-flash` overwrites whatever is on the card (e.g. an
OpenSTLinux image).

**Connections**

| Board port | To | For |
|---|---|---|
| USB-C **CN10** | PC | power (5 V, 1.5 A minimum, 3 A recommended) and USB download (DFU) |
| ST-LINK-V3MINIE (**CN5**) | PC | console as a virtual COM port, 115200 8N1 |

| Console | UART | ST-LINK connector (UM3571) |
|---|---|---|
| TF-A + A35 Zephyr | USART2 | **VCPA35** (CN2) |
| M33 Zephyr | UART4 | **VCPM33** (CN1) |

**Boot switches** (SW2 = BOOT0/BOOT1, SW1 = BOOT2/BOOT3)

| BOOT0 | BOOT1 | BOOT2 | BOOT3 | Boots from | Used for |
|:-:|:-:|:-:|:-:|---|---|
| 0 | 0 | 0 | 0 | USB-C port | `mp215-run`, `mp215-flash` |
| 1 | 0 | 0 | 0 | microSD card | normal boot after `mp215-flash` |

**Check**: switches 0000, press reset, then `STM32_Programmer_CLI -l usb` lists an `STM32MP21xx`
device in DFU mode.

## Build

One sysbuild build makes both images. Each app has an `a35/` and an `m33/` app; its top level
only holds the sysbuild glue.

```bash
west build --sysbuild -b stm32mp215f_dk/stm32mp215fxx/a35 mp215-zephyr/apps/hello
```

<details>
<summary>Build the two cores separately</summary>

```bash
west build -b stm32mp215f_dk/stm32mp215fxx/a35 <a35 app> -d build_a35
west build -b stm32mp215f_dk/stm32mp215fxx/m33 <m33 app> -d build_m33
west mp215-flash --a35 build_a35 --m33 build_m33
```

`--a35` and `--m33` take a build directory or a `zephyr.bin`, for all three commands.
</details>

## Load and run

| Command | Before | Result | After |
|---|---|---|---|
| `west mp215-run` | switches 0000, reset | both cores run from RAM, card untouched | (gone on reset) |
| `west mp215-flash` | switches 0000, reset | microSD written: `Flashing service completed successfully` | BOOT0 = 1, reset: boots from the card on every power-up |
| `west mp215-sdimg` | | `build/mp215-sdcard.img` | write it with a card reader, BOOT0 = 1 |

- `mp215-run` ends with a CubeProgrammer timeout error after partition `0x03`: expected, the images
  were already sent (CubeProgrammer waits for a U-Boot that never comes).
- `mp215-flash` RAM-loads a flasher (TF-A + OP-TEE + U-Boot `stm32prog`) that writes the card.
  The card then holds only TF-A and one FIP with both Zephyr images.
- `mp215-sdimg` needs no USB download: write the image with Balena Etcher or
  `dd if=build/mp215-sdcard.img of=/dev/sdX bs=1M conv=fsync`.

## Examples

| Example | Shows | You should see |
|---|---|---|
| `apps/hello` | both cores running | `Hello from stm32mp215f_dk/...`, then `[a35]`/`[m33] uptime ...` |
| `apps/rpmsg_ping` | OpenAMP RPMsg between the cores | A35: `Master core received a message: 1, 3, 5 ...` |
| `apps/eth_bridge` | LAN access for the M33 through the A35 | each core gets its own DHCP address and answers ping |
| `zephyr/samples/net/dhcpv4_client` | Ethernet on the A35 | the A35 gets a DHCP address and answers ping |

The apps build and run like `hello`:

```bash
west build --sysbuild -b stm32mp215f_dk/stm32mp215fxx/a35 mp215-zephyr/apps/<app>
west mp215-run
```

### RPMsg: `apps/rpmsg_ping`

```
A35 (host)  <── OpenAMP RPMsg ──>  M33 (remote)
   IPCC1 mailbox + shared DDR 0x81200000 (64 KB, non-cacheable on the A35)
```

The cores pass a counter back and forth up to 99. The M33 prints on its own console (VCPM33).

### Network for the M33: `apps/eth_bridge`

```
LAN ── RJ45 ── A35:  ETH1 <──> Ethernet bridge <──> IPC Ethernet
                     (bridge gets a DHCP address)        ║
                                                         ║  ICMsg over IPCC1 + 2 × 32 KiB shared DDR
                                                         ║
               M33:                                 IPC Ethernet  (own MAC, own DHCP address)
```

Zephyr's IPC Ethernet driver (`zephyr,ipc-ethernet`, upstream PR #128531) sends each frame as one
ICMsg message. On the A35, Zephyr's Ethernet bridge joins that link with the RJ45 port.

### Ethernet on the A35

ETH1 (RJ45, 100 Mbit/s RMII, LAN8742A PHY) works with Zephyr's networking stack:

```bash
west build -b stm32mp215f_dk/stm32mp215fxx/a35 zephyr/samples/net/dhcpv4_client -d build_eth
west build -b stm32mp215f_dk/stm32mp215fxx/m33 zephyr/samples/hello_world -d build_m33
west mp215-run --a35 build_eth --m33 build_m33
```

Without OP-TEE, the patched TF-A does the setup Ethernet needs: PHY 3.3 V rail on, PLL6 and the
50 MHz RMII clock, GPIOs and DMA bus masters handed to the normal world.

## Reference

### Zephyr branch

`west.yml` pins `mariopaja/zephyr` branch `stm32mp215f-dk/a35`: Zephyr main plus

- Cortex-A35 (AArch64) support for the SoC and board, including its interrupt controller
- the STM32 Ethernet driver on STM32MP2, Ethernet enabled on the A35
- IPCC1 mailbox on the A35, and the STM32 IPCC MBOX driver (upstream PR #128524)
- the IPC Ethernet driver (upstream PR #128531)
- an Ethernet bridge fix: IPv4 broadcast/multicast without ARP (needed for the A35 DHCP in `eth_bridge`)

It also pulls in only the modules the builds need:

| Module | Used by |
|---|---|
| `hal_stm32` | STM32 drivers on both cores |
| `cmsis_6` | Cortex-M33 core support |
| `open-amp`, `libmetal` | `apps/rpmsg_ping` |
| `hal_espressif` | `tools/console_mux` only: it runs on a XIAO ESP32S3, not on the STM32MP215F-DK. About 350 MB; without it everything else still builds |

### Memory map (DDR)

| Range | Use | Access |
|---|---|---|
| `0x80000000`–`0x81400000` | M33 Zephyr: code `0x80100000`, data `0x80a00000`<br>IPC shared memory: `0x81200000` | non-secure: A35, M33, DMA |
| `0x81fc0000`–`0x84000000` | BL31 context, unused OP-TEE area | secure |
| `0x84000000`–`0x86000000` | A35 Zephyr | non-secure: A35 |

### Repository layout

```
apps/
  hello/               a35/ + m33/ apps, built together by sysbuild or each on its own
  rpmsg_ping/          RPMsg between the A35 and the M33
  eth_bridge/          LAN access for the M33 through the A35
scripts/               the west mp215-* commands
tools/console_mux/     XIAO ESP32S3 app: both consoles, tagged, on one USB port
firmware/
  prebuilt/            boot firmware used by the commands (checked by SHA256SUMS)
  patches/tf-a/        the five TF-A patches
  tools/               FIP packer and GPT writer (no fiptool/sgdisk needed)
  build_firmware.sh    rebuilds prebuilt/ from pinned ST sources + patches
west.yml               pins Zephyr (with the A35 support) and the modules it needs
AGENTS.md, CLAUDE.md   guide for contributors and AI coding agents
```

### Boot firmware

`firmware/prebuilt/` holds everything the commands load besides Zephyr: TF-A for SD and USB boot,
the DDR firmware, and the USB flasher (TF-A + OP-TEE + U-Boot `stm32prog`). Rebuild it only to
change the boot firmware.

TF-A patches (`firmware/patches/tf-a`, same commits as branch
[`zephyr-m33-load-v2.14`](https://github.com/mariopaja/arm-trusted-firmware/tree/zephyr-m33-load-v2.14)),
all active with the build flag `STM32MP_M33_FW=1`:

| Patch | What BL2 does |
|---|---|
| 0001 | loads the M33 Zephyr image from the FIP `scp-fw` slot to DDR and starts the M33 |
| 0002 | own image ID for it; opens the Zephyr DDR windows to the normal world (RISAF + non-secure mapping while loading); leaves the IWDG watchdog stopped |
| 0003 | the rest OP-TEE normally does: PLL6/Ethernet clocks, GPIO banks and DMA bus masters to the normal world, 3.3 V rail (PMIC GPO1) on |
| 0004 | IPCC1 mailbox to the normal world |
| 0005 | clocks STGEN, the A35 generic timer, from the 40 MHz HSE crystal: left on the HSI RC oscillator it ran 0.93% fast |

Sources (all from github.com/STMicroelectronics):

| Component | Branch | Commit | License |
|---|---|---|---|
| arm-trusted-firmware | v2.14-stm32mp | `2b8feb9eee64` + `firmware/patches/tf-a` | BSD-3-Clause |
| optee_os (flasher only) | 4.8.0-stm32mp | `e7f999a40ee2` | BSD-2-Clause |
| u-boot (flasher only) | v2026.04-stm32mp | `89a83818f9c0`, unmodified | GPL-2.0+ |
| DDR PHY firmware | from TF-A tree | | ST license |

```bash
sudo apt install bison flex libssl-dev   # U-Boot host tools
mp215-zephyr/firmware/build_firmware.sh  # sources go to ../firmware-src, output to prebuilt/
```

<details>
<summary>Build TF-A by hand (e.g. while changing it)</summary>

From the fork branch above. This is the SD-card variant; `build_firmware.sh` shows the USB and
flasher variants.

```bash
make CROSS_COMPILE=<aarch64 bare-metal prefix> PLAT=stm32mp2 STM32MP_LPDDR4_TYPE=1 \
     DTB_FILE_NAME=stm32mp215f-dk.dtb SPD=none STM32MP_SDMMC=1 STM32MP_M33_FW=1 all
```

With the Zephyr SDK compiler also pass `LD=<prefix>ld.bfd ENABLE_LTO=0` (its GCC adds a default
linker script). Copy the results into `firmware/prebuilt/sd/` as `build_firmware.sh` does.
</details>

## Limitations

- IWDG is not running; a product should have Zephyr feed it instead.
- The Cube ADC and UART-DMA LL helpers truncate pointers on AArch64; fix before using those on the A35.

## License

Apache-2.0 (see `LICENSE`), except `firmware/prebuilt`, `firmware/patches` and the files under
`firmware/prebuilt/uuid`, which keep the licenses of the projects they come from (table above).
