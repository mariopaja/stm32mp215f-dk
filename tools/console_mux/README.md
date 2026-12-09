# Console mux: both consoles on one USB port

A [Seeed XIAO ESP32S3](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/) reads the
A35 and M33 consoles and sends them to the PC on one USB serial port. Each line is tagged with
the core it came from and a timestamp from one clock, so you see what happened in which order
across the two cores:

```
[   0.912 A35] NOTICE:  BL2: Booting BL31
[   1.311 M33] *** Booting Zephyr OS build ...
[   1.902 A35] Master core received a message: 1
[   1.903 M33] Remote core received a message: 0
```

`Ctrl-T` switches to the A35 only, then the M33 only, then both again. With one core shown, its
output passes through unchanged, as a terminal on that UART alone would show it.

## Wiring

All signals are 3.3 V. Connect the grounds, not the 3.3 V rails.

| Core | Board signal | XIAO pin |
|---|---|---|
| TF-A + A35 (USART2) | PA4 TX | D0 (RX) |
| | PA8 RX | D1 (TX) |
| M33 (UART4) | PH7 TX | D8 (RX) |
| | PH8 RX | D9 (TX) |
| | GND | GND |

- **Typing** needs D1 and D9, and nothing else may drive PA8 and PH8. The ST-LINK console
  drives them too: while it is connected, wire only the board TX lines (PA4, PH7) and only read.
- A 1 kΩ resistor in series with D1 and D9 is good practice, not required. D1 and D9 idle at
  3.3 V: with the XIAO on and the board off, they feed a few mA into the board's unpowered
  3.3 V through the STM32's input protection. Without the resistors, power the board first and
  unplug the XIAO first.
- D6 is not used on purpose: the ESP32-S3 boot ROM prints on it at every reset.

The consoles reach the ST-LINK through the VCPA35 (CN2) and VCPM33 (CN1) headers. UM3571 does
not give their pinout: check the board silkscreen or schematic before you tap them there.

## Build and flash

`west.yml` already includes `hal_espressif`. Run `west update` once if `modules/hal/espressif`
is missing.

```bash
west build -b xiao_esp32s3/esp32s3/procpu mp215-zephyr/tools/console_mux -d build_mux
west flash -d build_mux --esp-device /dev/ttyACM1     # the XIAO's port
```

- **WSL:** attach the XIAO (`303a:1001`) with
  `usbipd attach --wsl --busid <id> --auto-attach`. It re-enumerates when esptool resets it.
- If flashing does not start, hold the XIAO's BOOT button while you press RESET, then flash
  again.
- **From Windows:** `esptool --chip esp32s3 -p COMx write_flash 0x0 build_mux\zephyr\zephyr.bin`.

## Use

```bash
picocom /dev/ttyACM1 --logfile both-cores.log    # any terminal; the baud rate does not matter
```

| Keys | Does |
|---|---|
| typing | goes to the core shown, or with both shown to the core shown last (A35 at start) |
| `Ctrl-T` | next view: both cores, tagged (the view at start) → A35 only → M33 only → both |
| `Ctrl-G` `1` / `Ctrl-G` `2` | A35 only / M33 only: that core's output unchanged, the other's dropped; typing goes to it |
| `Ctrl-G` `m` | both cores |
| `Ctrl-G` `z` | set the timestamps back to zero, e.g. right before you press the board's reset |
| `Ctrl-G` `s` | status: view, and bytes received from and typed to each core; 0 bytes in means check the wiring |
| `Ctrl-G` `Ctrl-G` / `Ctrl-G` `Ctrl-T` | send that key to the core typing goes to |
| `Ctrl-G` + anything else | show this help |

VS Code's terminal keeps `Ctrl-G` for itself (Go to Recent Directory) and passes `Ctrl-T` on. To
use the `Ctrl-G` keys there, add a keyboard shortcut (Preferences: Open Keyboard Shortcuts (JSON)):

```json
{ "key": "ctrl+g", "command": "workbench.action.terminal.sendSequence",
  "args": { "text": "\u0007" }, "when": "terminalFocus" }
```

- The XIAO keeps running when the board resets, so it catches TF-A from its first byte.
- While no terminal is open, the mux keeps up to 8 KB of output. When that is full it drops it
  and starts over, so a terminal opened later starts with recent output, never stale.
- With both cores shown, the mux drops CR characters and ends every line itself, so Zephyr
  shell line editing can look off. For a shell, show that core only (`Ctrl-T`).
- The apps in this repo have no shell. Add `CONFIG_SHELL=y` to a core's `prj.conf` to type
  commands to it. Its `printk()` output can land in the middle of what you type.
