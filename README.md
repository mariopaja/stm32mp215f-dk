# Zephyr on STM32MP215F-DK (Cortex-A35 + Cortex-M33)

Run Zephyr on both cores of the STM32MP215F-DK, without Linux, OP-TEE or U-Boot:

```
Boot ROM → TF-A BL2 (DDR, clocks) ─┬─ starts Cortex-M33 → Zephyr (DDR 0x80100000)
                                   └─ BL31 → Cortex-A35 → Zephyr, AArch64 (DDR 0x84000000)
```

TF-A is ST's v2.14-stm32mp with four patches (see [Boot firmware](#rebuilding-the-firmware)).
It comes prebuilt in `firmware/prebuilt/`, so only the Zephyr apps need building.

## Setup

```bash
west init -m https://github.com/mariopaja/stm32mp215f-dk mp215-ws
cd mp215-ws && west update
west zephyr-export && pip install -r zephyr/scripts/requirements.txt
```

Also needed: the Zephyr SDK and STM32CubeProgrammer (on WSL, the Windows install is used:
the USB device re-enumerates during loading, faster than `usbipd` can re-attach it).

## First time with a board

The STM32MP215F-DK has no internal flash: it boots from the microSD card. Nothing on the
board needs to be programmed beforehand, and any existing card content (e.g. an OpenSTLinux
image) is overwritten by the first flash.

1. **Card**: put a microSD card (any size, 64 MB used) into the board's slot. A blank card is fine.
2. **Cables**:
   - USB-C **CN10**: power (5 V, 1.5 A minimum, 3 A recommended) and USB download for
     CubeProgrammer (DFU)
   - ST-LINK-V3MINIE (connector **CN5**), USB to the PC: console as a virtual COM port
     (115200 8N1). Per the user manual (UM3571), the TF-A/A35 console (USART2) is on the
     **VCPA35** connector (CN2) and the M33 console (UART4) on **VCPM33** (CN1)
3. **Switches**: all four boot switches to 0 (USB boot), then press reset.
4. **Check the connection**: `STM32_Programmer_CLI -l usb` lists a device `STM32MP21xx` in DFU mode.
5. **Build and flash** (see below): `west mp215-flash`. It ends with `Flashing service completed successfully`.
6. **Boot from the card**: BOOT0 = 1, others 0, press reset. The console shows the TF-A banner,
   then the A35 Zephyr output. The board now boots this way on every power-up.

After that, every update is: switches 0000, reset, `west mp215-flash`, BOOT0 = 1, reset.
For quick tests without touching the card use `west mp215-run` instead.

### On WSL

USB devices reach WSL through `usbipd`:

- attach the **ST-LINK** to WSL for the console: `usbipd attach --wsl --busid <id>` (admin PowerShell)
- leave the **DFU device** (`STM32 Bootloader`, `0483:df11`) on the Windows side: the commands run
  the Windows CubeProgrammer, because the device reconnects several times during loading, faster
  than `usbipd` can re-attach it. Install STM32CubeProgrammer on Windows (default path), or set
  `MP215_CUBEPROG` to its `STM32_Programmer_CLI.exe`.

### Without USB-C download

`west mp215-sdimg` writes a card image; write it with Balena Etcher or
`dd if=build/mp215-sdcard.img of=/dev/sdX bs=1M conv=fsync` from a card reader, then boot with BOOT0 = 1.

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

Boot switches (SW2 = BOOT0/BOOT1, SW1 = BOOT2/BOOT3):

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

Consoles: TF-A and A35 on USART2 (VCPA35, CN2); M33 on UART4 (VCPM33, CN1).

## Ethernet (Cortex-A35)

ETH1 (RJ45, 100 Mbit/s RMII, LAN8742A PHY) works with Zephyr's networking stack on the A35:

```bash
west build -b stm32mp215f_dk/stm32mp215fxx/a35 zephyr/samples/net/dhcpv4_client -d build_eth
west build -b stm32mp215f_dk/stm32mp215fxx/m33 zephyr/samples/hello_world -d build_m33
west mp215-run --a35 build_eth --m33 build_m33
```

The board gets an address by DHCP and answers ping. Without OP-TEE, the patched TF-A does the
setup Ethernet needs: PHY 3.3 V rail on, PLL6 and the 50 MHz RMII clock, GPIOs and DMA bus
masters handed to the normal world.

## A35 ↔ M33 communication (RPMsg)

`apps/rpmsg_ping`: OpenAMP RPMsg between the cores, over the IPCC1 mailbox and shared DDR
(`0x81200000`, 64 KB, non-cacheable on the A35). The A35 is the host, the M33 the remote; they
pass a counter back and forth up to 99.

```bash
west build --sysbuild -b stm32mp215f_dk/stm32mp215fxx/a35 mp215-zephyr/apps/rpmsg_ping
west mp215-run
```

The A35 console shows `Master core received a message: 1, 3, 5 ...`; the M33 side prints on
its console (VCPM33).

## Network for the M33 (Ethernet bridge)

`apps/eth_bridge`: the M33 gets its own MAC and IP address on the LAN. A small Ethernet driver
(`drivers/ethernet/eth_shm.c`, compatible `zephyr,shm-ethernet`) links the cores: one ring of
1536-byte frame slots per direction in shared DDR, IPCC1 as doorbell. On the A35, Zephyr's
Ethernet bridge joins that link with the RJ45 port.

```bash
west build --sysbuild -b stm32mp215f_dk/stm32mp215fxx/a35 mp215-zephyr/apps/eth_bridge
west mp215-run
```

Both cores get their own DHCP address (the A35 on the bridge interface) and answer ping.
The A35 DHCP needs a Zephyr bridge fix (IPv4 broadcast without ARP), on the Zephyr branch.

## Memory map (DDR)

| Range | Use | Access |
|---|---|---|
| `0x80000000`–`0x81400000` | M33 Zephyr (code `0x80100000`, data `0x80a00000`), IPC shared memory `0x81200000` | non-secure, A35 + M33 + DMA |
| `0x81fc0000`–`0x84000000` | BL31 context, (unused) OP-TEE area | secure |
| `0x84000000`–`0x86000000` | A35 Zephyr | non-secure, A35 |

## Repository

| Path | Content |
|---|---|
| `AGENTS.md` / `CLAUDE.md` | guide for contributors and AI coding agents |
| `west.yml` | pins Zephyr (with STM32MP215 Cortex-A35 support) and hal_stm32 |
| `apps/eth_bridge` | example: LAN access for the M33 through the A35 |
| `drivers/ethernet` | `zephyr,shm-ethernet`: Ethernet between cores over shared memory |
| `apps/rpmsg_ping` | example: RPMsg between the A35 and the M33 |
| `apps/hello` | example: `a35/` and `m33/` apps, built together by sysbuild or each on its own |
| `scripts/` | the `west mp215-*` commands |
| `firmware/prebuilt` | boot firmware used by the commands (`SHA256SUMS`) |
| `firmware/build_firmware.sh` | rebuilds `prebuilt/` from pinned ST sources + patches |
| `firmware/tools` | FIP packer and GPT writer (no `fiptool`/`sgdisk` needed) |

## Rebuilding the firmware

`firmware/prebuilt/` holds everything the commands load besides Zephyr: TF-A for SD and USB
boot, the DDR firmware, and the USB flasher (TF-A + OP-TEE + U-Boot `stm32prog`). Rebuild it
only to change the boot firmware.

The TF-A patches (`firmware/patches/tf-a`, also as branch
[`zephyr-m33-load-v2.14`](https://github.com/mariopaja/arm-trusted-firmware/tree/zephyr-m33-load-v2.14)),
all active with the build flag `STM32MP_M33_FW=1`:

| Patch | What BL2 does |
|---|---|
| 0001 | loads the M33 Zephyr image from the FIP `scp-fw` slot to DDR and starts the M33 |
| 0002 | own image ID for it; opens the Zephyr DDR windows to the normal world (RISAF + non-secure mapping while loading); leaves the IWDG watchdog stopped |
| 0003 | the rest OP-TEE normally does: PLL6/Ethernet clocks, GPIO banks and DMA bus masters to the normal world, 3.3 V rail (PMIC GPO1) on |
| 0004 | IPCC1 mailbox to the normal world |

Sources (all from github.com/STMicroelectronics):

| Component | Branch | Commit | License |
|---|---|---|---|
| arm-trusted-firmware | v2.14-stm32mp | `2b8feb9eee64` + `firmware/patches/tf-a` (same commits as branch [`zephyr-m33-load-v2.14`](https://github.com/mariopaja/arm-trusted-firmware/tree/zephyr-m33-load-v2.14)) | BSD-3-Clause |
| optee_os (flasher only) | 4.8.0-stm32mp | `e7f999a40ee2` | BSD-2-Clause |
| u-boot (flasher only) | v2026.04-stm32mp | `89a83818f9c0`, unmodified | GPL-2.0+ |
| DDR PHY firmware | from TF-A tree | | ST license |

```bash
sudo apt install bison flex libssl-dev   # U-Boot host tools
mp215-zephyr/firmware/build_firmware.sh  # sources go to ../firmware-src, output to prebuilt/
```

To build TF-A by hand (e.g. while changing it), from the fork branch above; this is the SD-card
variant, the script shows the USB and flasher variants:

```bash
make CROSS_COMPILE=<aarch64 bare-metal prefix> PLAT=stm32mp2 STM32MP_LPDDR4_TYPE=1 \
     DTB_FILE_NAME=stm32mp215f-dk.dtb SPD=none STM32MP_SDMMC=1 STM32MP_M33_FW=1 all
```

With the Zephyr SDK compiler also pass `LD=<prefix>ld.bfd ENABLE_LTO=0` (its GCC adds a default
linker script). Copy the results into `firmware/prebuilt/sd/` as `build_firmware.sh` does.

## Limitations

- IWDG is not running; a product should have Zephyr feed it instead.
- The Cube ADC and UART-DMA LL helpers truncate pointers on AArch64; fix before using those on the A35.

## License

Apache-2.0 (see `LICENSE`), except `firmware/prebuilt`, `firmware/patches` and the files under
`firmware/prebuilt/uuid`, which keep the licenses of the projects they come from (table above).
