# Copyright (c) 2026 Mario Paja
# SPDX-License-Identifier: Apache-2.0
"""West commands for the STM32MP215F-DK: Zephyr on Cortex-A35 + Cortex-M33.

  west mp215-flash   write the microSD card over USB-C (boot switches 0000)
  west mp215-run     RAM-boot over USB-C, nothing written (boot switches 0000)
  west mp215-sdimg   build a microSD image file to write with Etcher/dd

All take the two Zephyr images from a build directory (sysbuild, or pass
--a35/--m33) and the boot firmware from firmware/prebuilt.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

import yaml
from west.commands import WestCommand

REPO = Path(__file__).resolve().parents[1]
PREBUILT = REPO / "firmware" / "prebuilt"
sys.path.insert(0, str(REPO / "firmware" / "tools"))
import pack_fip  # noqa: E402
import write_gpt  # noqa: E402

# SD card layout (LBA), same as ST's flash layouts
FSBL1_LBA, FSBL2_LBA, FIP_LBA = 34, 546, 2082
FIP_GUID = "19D5DF83-11B0-457B-BE2C-7559C13142A5"
WIN_CUBEPROG = "/mnt/c/Program Files/STMicroelectronics/STM32Cube/STM32CubeProgrammer/bin/STM32_Programmer_CLI.exe"


def is_wsl():
    try:
        return "microsoft" in Path("/proc/version").read_text().lower()
    except OSError:
        return False


class Mp215Command(WestCommand):
    def __init__(self, name, help_text):
        super().__init__(name, help_text, __doc__)

    def do_add_parser(self, parser_adder):
        parser = parser_adder.add_parser(self.name, help=self.help, description=self.description)
        parser.add_argument("-d", "--build-dir", default="build", help="build directory (default: build)")
        parser.add_argument("--a35", help="Cortex-A35 zephyr.bin or build dir (default: from -d)")
        parser.add_argument("--m33", help="Cortex-M33 zephyr.bin or build dir (default: from -d)")
        self.add_args(parser)
        return parser

    def add_args(self, parser):
        pass

    # images -----------------------------------------------------------------

    def images(self, args):
        found = {}
        build = Path(args.build_dir)
        domains = build / "domains.yaml"
        dirs = [build]
        if domains.exists():
            dirs = [Path(d["build_dir"]) for d in yaml.safe_load(domains.read_text())["domains"]]
        for d in dirs:
            cfg = d / "zephyr" / ".config"
            if not cfg.exists():
                continue
            m = re.search(r'^CONFIG_BOARD_TARGET="stm32mp215f_dk/stm32mp215fxx/(a35|m33)"',
                          cfg.read_text(), re.M)
            if m:
                found[m.group(1)] = d / "zephyr" / "zephyr.bin"
        for core in ("a35", "m33"):
            if getattr(args, core):
                path = Path(getattr(args, core))
                found[core] = path / "zephyr" / "zephyr.bin" if path.is_dir() else path
            if core not in found or not found[core].exists():
                self.die(f"no {core.upper()} image: build both cores (sysbuild) or pass --{core}")
        self.inf(f"A35: {found['a35']}\nM33: {found['m33']}")
        return found["a35"], found["m33"]

    def pack(self, out, variant, a35, m33):
        v = PREBUILT / variant
        slots = [
            "--fw-config", v / "fw-config.dtb",
            "--soc-fw", v / "bl31.bin",
            "--soc-fw-config", v / "bl31.dtb",
            "--tos-fw", PREBUILT / "dummy_bl32.bin",
            "--hw-config", PREBUILT / "dummy_hw_config.dtb",
            "--nt-fw", a35,
            "--scp-fw", m33,
        ]
        if variant == "sd":  # over USB, the DDR firmware comes as its own FIP
            slots = ["--ddr-fw", PREBUILT / "lpddr4_pmu_train.bin"] + slots
        pack_fip.main(["pack_fip", str(PREBUILT / "uuid"), str(out)] + [str(s) for s in slots])

    # CubeProgrammer ---------------------------------------------------------

    def cubeprog(self, files, tsv_lines, ok_marker):
        """Copy files + layout to a dir CubeProgrammer can read, run it, check output."""
        if is_wsl():
            cli = os.environ.get("MP215_CUBEPROG", WIN_CUBEPROG)
            win_tmp = subprocess.run(["cmd.exe", "/c", "echo %TEMP%"], capture_output=True,
                                     text=True, cwd="/mnt/c").stdout.strip()
            work = Path(subprocess.run(["wslpath", win_tmp], capture_output=True,
                                       text=True).stdout.strip()) / "mp215"
        else:
            cli = os.environ.get("MP215_CUBEPROG") or shutil.which("STM32_Programmer_CLI") or str(
                Path.home() / "STMicroelectronics/STM32Cube/STM32CubeProgrammer/bin/STM32_Programmer_CLI")
            work = Path(tempfile.gettempdir()) / "mp215"
        work.mkdir(parents=True, exist_ok=True)
        for name, src in files.items():
            shutil.copyfile(src, work / name)
        tsv = work / "layout.tsv"
        tsv.write_text("#Opt\tId\tName\tType\tIP\tOffset\tBinary\n" +
                       "".join("\t".join(line) + "\n" for line in tsv_lines))
        tsv_arg = str(tsv)
        if is_wsl():
            tsv_arg = subprocess.run(["wslpath", "-w", str(tsv)], capture_output=True,
                                     text=True).stdout.strip()
            # lsusb (usbutils) is not installed on every WSL distro
            if shutil.which("lsusb") and subprocess.run(
                    ["lsusb"], capture_output=True, text=True).stdout.count("0483:df11"):
                self.wrn("the DFU device is attached to WSL: detach it (usbipd detach) "
                         "so the Windows CubeProgrammer can see it")
        self.inf("CubeProgrammer: boot switches must be 0000 and the board just reset")
        proc = subprocess.run([cli, "-c", "port=usb1", "-w", tsv_arg], cwd=work,
                              stdin=subprocess.DEVNULL, capture_output=True, text=True,
                              errors="replace")
        out = re.sub(r"\x1b\[[0-9;]*m|\[=*\s*\]\s*\d+%\s*", "", proc.stdout.replace("\r", ""))
        for line in out.splitlines():
            if re.search(r"Partition ID|Error|completed", line):
                self.inf("  " + line.strip())
        if ok_marker not in out:
            self.die("CubeProgrammer failed (see above)")


class Mp215Flash(Mp215Command):
    def __init__(self):
        super().__init__("mp215-flash", "write the STM32MP215F-DK microSD card over USB-C")

    def do_run(self, args, unknown):
        a35, m33 = self.images(args)
        with tempfile.TemporaryDirectory() as tmp:
            fip = Path(tmp) / "fip-sd.bin"
            self.pack(fip, "sd", a35, m33)
            files = {
                "tf-a-flasher.stm32": PREBUILT / "flasher" / "tf-a.stm32",
                "fip-ddr.bin": PREBUILT / "fip-ddr.bin",
                "fip-flasher.bin": PREBUILT / "flasher" / "fip.bin",
                "tf-a-sd.stm32": PREBUILT / "sd" / "tf-a.stm32",
                "fip-sd.bin": fip,
            }
            # flasher stack (TF-A + OP-TEE + U-Boot stm32prog) in RAM, then the card
            self.cubeprog(files, [
                ("-", "0x01", "fsbl-boot", "Binary", "none", "0x0", "tf-a-flasher.stm32"),
                ("-", "0x02", "fip-ddr", "FIP", "none", "0x0", "fip-ddr.bin"),
                ("-", "0x03", "fip-boot", "FIP", "none", "0x0", "fip-flasher.bin"),
                ("P", "0x04", "fsbla1", "Binary", "mmc0", hex(FSBL1_LBA * 512), "tf-a-sd.stm32"),
                ("P", "0x05", "fsbla2", "Binary", "mmc0", hex(FSBL2_LBA * 512), "tf-a-sd.stm32"),
                ("P", "0x06", "fip", "FIP", "mmc0", hex(FIP_LBA * 512), "fip-sd.bin"),
            ], "Flashing service completed successfully")
        self.inf("done: set boot switch BOOT0=1 (others 0) and reset to boot from the card")


class Mp215Run(Mp215Command):
    def __init__(self):
        super().__init__("mp215-run", "RAM-boot the STM32MP215F-DK over USB-C")

    def do_run(self, args, unknown):
        a35, m33 = self.images(args)
        with tempfile.TemporaryDirectory() as tmp:
            fip = Path(tmp) / "fip-usb.bin"
            self.pack(fip, "usb", a35, m33)
            files = {
                "tf-a-usb.stm32": PREBUILT / "usb" / "tf-a.stm32",
                "fip-ddr.bin": PREBUILT / "fip-ddr.bin",
                "fip-usb.bin": fip,
            }
            # CubeProgrammer then waits for U-Boot and times out: the FIP was sent, fine
            self.cubeprog(files, [
                ("-", "0x01", "fsbl-boot", "Binary", "none", "0x0", "tf-a-usb.stm32"),
                ("-", "0x02", "fip-ddr", "FIP", "none", "0x0", "fip-ddr.bin"),
                ("-", "0x03", "fip-boot", "FIP", "none", "0x0", "fip-usb.bin"),
            ], "Partition ID  : 0x03")
        self.inf("done: both cores are running from RAM")


class Mp215Sdimg(Mp215Command):
    def __init__(self):
        super().__init__("mp215-sdimg", "build a STM32MP215F-DK microSD image file")

    def add_args(self, parser):
        parser.add_argument("-o", "--output", help="image file (default: <build dir>/mp215-sdcard.img)")

    def do_run(self, args, unknown):
        a35, m33 = self.images(args)
        out = Path(args.output or Path(args.build_dir) / "mp215-sdcard.img")
        with tempfile.TemporaryDirectory() as tmp:
            fip = Path(tmp) / "fip.bin"
            self.pack(fip, "sd", a35, m33)
            tfa = (PREBUILT / "sd" / "tf-a.stm32").read_bytes()
            with open(out, "wb") as f:
                f.truncate(64 * 1024 * 1024)
                for lba, data in ((FSBL1_LBA, tfa), (FSBL2_LBA, tfa), (FIP_LBA, fip.read_bytes())):
                    f.seek(lba * 512)
                    f.write(data)
        write_gpt.main(["write_gpt", str(out), f"fsbla1:{FSBL1_LBA}:512",
                        f"fsbla2:{FSBL2_LBA}:512", f"fip:{FIP_LBA}:8192:{FIP_GUID}"])
        self.inf(f"wrote {out}: write it to the card (Etcher/dd), BOOT0=1, power on")
