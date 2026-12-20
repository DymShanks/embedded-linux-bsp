# SPDX-License-Identifier: GPL-2.0-only
"""Build a guest initramfs, merge the board overlay and drive U-Boot over UART."""
import gzip
import os
from pathlib import Path
import re
import selectors
import shutil
import subprocess as sp
import sys
import time

board = sys.argv[1]
debug = "--debug" in sys.argv
arm = board == "arm64"
cpu = "aarch64" if arm else "riscv64"
out = Path("build", board)
lib = out / "usr/lib"
fs = out / "fs"
if fs.exists():
    shutil.rmtree(fs)
for name in ("bin", "proc", "sys", "dev"):
    (fs / name).mkdir(parents=True, exist_ok=True)
shutil.copy(out / "usr/bin/busybox", fs / "bin")
shutil.copy("init", fs)
shutil.copy(out / "check", fs)
modules = out / ("debug-modules" if debug else "modules")
for name in ("pulse.ko", "therm.ko", "fixture.ko"):
    shutil.copy(modules / name, fs)
files = sorted(str(p.relative_to(fs)) for p in fs.rglob("*"))
archive = sp.check_output(["cpio", "-o", "-H", "newc", "--owner=0:0", "--quiet"],
                          input="".join(f"{p}\n" for p in files).encode(), cwd=fs)
ramdisk = out / "initrd.gz"
ramdisk.write_bytes(gzip.compress(archive, compresslevel=1, mtime=0))
image = out / "linux/arch/arm64/boot/Image" if debug else next((out / "boot").glob("vmlinu*"))
base = 0x40000000 if arm else 0x80000000
kernel, rd, dt = base + 0x8000000, base + 0x10000000, base + 0x6000000
qemu = [f"qemu-system-{cpu}", "-m", "1024M" if debug else "512M", "-smp", "2", "-nographic",
        "-nic", "none", "-no-reboot", "-device", "edu"]
if os.getenv("QEMU_DATA"):
    qemu.extend(["-L", os.environ["QEMU_DATA"]])
if arm:
    qemu.extend(["-cpu", "cortex-a57", "-bios", lib / "u-boot/qemu_arm64/u-boot.bin"])
else:
    qemu.extend(["-bios", lib / "riscv64-linux-gnu/opensbi/generic/fw_dynamic.bin",
                 "-kernel", lib / "u-boot/qemu-riscv64_smode/u-boot.bin"])
sp.run(qemu + ["-M", f"virt,dumpdtb={out}/base.dtb"], check=True)
headers = next((out / "usr/src").glob("linux-headers-*-common")) / "include"
overlay = sp.check_output(["cpp", "-nostdinc", "-undef", "-P", "-x", "assembler-with-cpp",
                           "-I", headers, "board.dtso"])
sp.run(["dtc", "-@", "-I", "dts", "-O", "dtb", "-o", out / "lab.dtbo"],
       input=overlay, check=True)
sp.run(["fdtoverlay", "-i", out / "base.dtb", "-o", out / "lab.dtb", out / "lab.dtbo"], check=True)
qemu.extend(["-M", "virt"])
for addr, path in [(kernel, image), (rd, ramdisk), (dt, out / "lab.dtb")]:
    qemu.extend(["-device", f"loader,file={path},addr={addr:#x},force-raw=on"])

console = "ttyAMA0" if arm else "ttyS0"
level = 8 if debug else 5
commands = [(b"Hit any key", ""),
            (b"=> ", f"setenv bootargs console={console} panic=1 panic_on_warn=1 loglevel={level}"),
            (b"=> ", f"booti {kernel:x} {rd:x}:{ramdisk.stat().st_size:x} {dt:x}")]
log = bytearray()
with sp.Popen(qemu, stdin=sp.PIPE, stdout=sp.PIPE, stderr=sp.STDOUT) as vm:
    try:
        poll = selectors.DefaultSelector()
        poll.register(vm.stdout, selectors.EVENT_READ)
        end = time.monotonic() + 180
        cursor = 0
        while time.monotonic() < end and poll.select(max(0, end - time.monotonic())):
            data = os.read(vm.stdout.fileno(), 4096)
            if not data:
                break
            sys.stdout.buffer.write(data)
            sys.stdout.flush()
            log.extend(data)
            if commands and commands[0][0] in log[cursor:]:
                cursor = len(log)
                vm.stdin.write(commands.pop(0)[1].encode() + b"\r")
                vm.stdin.flush()
        if vm.wait(timeout=2):
            sys.exit("QEMU failed")
    finally:
        vm.kill()
        (out / "serial.log").write_bytes(log)
required = ["PASS late", "PASS power", "PASS interrupt", "PASS i2c", "PASS spi", "PASS reprobe",
            f"PASS board {cpu}", "reboot: Power down"]
if debug:
    if b"not ok " in log or not re.search(rb"ok [0-9]+ (?:- )?fixture_i2c_test", log):
        sys.exit("KUnit failure")
if commands or any(marker.encode() not in log for marker in required) or any(
        bad in log for bad in (b"Kernel panic", b"Oops:", b"BUG:", b"WARNING: CPU",
                               b"KASAN:", b"UBSAN:", b"KCSAN:", b"Call Trace:",
                               b"Call trace:", b"possible circular locking",
                               b"possible recursive locking", b"DEBUG_LOCKS_WARN_ON")):
    sys.exit("Boot validation failed")
