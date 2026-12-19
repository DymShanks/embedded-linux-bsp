# Embedded Linux BSP for QEMU virt

[![Boot](https://github.com/DymShanks/embedded-linux-bsp/actions/workflows/boot.yml/badge.svg)](https://github.com/DymShanks/embedded-linux-bsp/actions/workflows/boot.yml)

Boot ARM64 and RISC-V Linux through U-Boot, load three external modules and
verify device behavior from userspace. Each test starts a fresh two-CPU guest
with 512 MiB of RAM. No physical board, host module loading or KVM required.

## Run

Use Debian 13 on x86-64 with a checkout path free of spaces. Only host package
installation needs administrator privileges.

```sh
sudo apt-get update
sudo apt-get install --no-install-recommends $(cat host-packages)
make matrix
```

For one guest, use `make test BOARD=arm64` or `make test BOARD=riscv64`.
The first build downloads Debian packages. Later runs use the local cache.
Read `build/<board>/serial.log` for the full boot and test transcript. CI also
uploads the UART logs for each architecture.

## Boot path

| Target | Firmware | UART | IRQ controller |
| --- | --- | --- | --- |
| ARM64 Cortex-A57 | U-Boot | ttyAMA0 | GIC |
| RV64 | OpenSBI → U-Boot | ttyS0 | PLIC |

`prepare.sh` verifies SHA-256 before extracting each package. The additional
snapshot ID in `packages.lock` locates archived packages if a mirror drops a
version. Kernel images and headers use Debian Linux 6.12.117. The build
checks the required kernel options and compiles the modules with Kbuild
`W=1` and warnings as errors. Host tools come from the host distribution.

`boot.py` dumps QEMU's hardware description, merges [board.dtso](board.dtso)
and places the DTB, Image and BusyBox initramfs in RAM. It drives U-Boot's
`booti` command over the serial console. Linux starts [init](init) as PID 1.

## What the tests establish

| Path | Test oracle |
| --- | --- |
| [PCI interrupt](drivers/pulse.c) | Two processes each suppress one interrupt and expect ETIMEDOUT, then issue 32 successful requests. One more request after unbind and rebind brings the observed IRQ count to 65. |
| [I²C and SPI clients](drivers/therm.c) | Read the same hwmon ABI through a two-message I²C transaction and a full-duplex SPI transfer. Compare signed big-endian quarter-degrees with independently computed millidegrees. |
| [Bus fixtures](drivers/fixture.c) | Each DT node supplies an output GPIO. Transactions require power enabled. Values outside the signed 16-bit range must return EINVAL without changing the sample. Inject EIO and verify the next read succeeds. |
| Driver lifetime | Register controllers before clients, unload, reverse probe order and check both sensors return. Attempt provider removal while in use, then release clients and unload cleanly. |

[check.c](check.c) runs inside the guest. It sweeps raw values from −32767
in steps of 257, then checks 32767 and zero. Writing −32768 to the fixture
selects the error path. The resulting SPI `-5` messages are expected.
A passing run requires every PASS marker, the correct architecture and
power-down. A kernel panic, oops, detected kernel warning or timeout fails CI.

## Scope

This is a virtual board integration project. The [QEMU EDU device](https://www.qemu.org/docs/master/specs/edu.html)
provides PCI MMIO and a shared interrupt. The I²C and SPI controllers and
temperature sensors are software fixtures behind Linux subsystem APIs.
Transfer timing, electrical behavior, pin multiplexing and physical board
bring-up remain untested. The guest runs unsigned lab modules. It uses a
packaged kernel and a generated initramfs. It does not build a distribution
or provide a secure deployment image.

The module source is licensed under GPL-2.0-only. Fetched packages retain
their upstream licenses.
