#!/usr/bin/env python3
# SPDX-License-Identifier: MIT
"""Flash the firmware without leaving the OS with a yanked boot volume.

Plain `arduino-cli upload` resets the Trinkey into its UF2 bootloader, whose
USB drive (TRINKEYBOOT) the OS mounts, then flashes and resets the board while
that drive is still mounted. macOS reports that as "Disk Not Ejected Properly".
This script does the same steps but unmounts the boot volume before flashing:

  1. 1200-baud "touch" on the running firmware's serial port -> bootloader
  2. wait for the bootloader's serial port and for its drive to be mounted
  3. unmount the drive (diskutil on macOS, udisksctl on Linux), retrying while
     the OS is still busy with the fresh mount, and check it stays unmounted
  4. flash with bossac over the bootloader's serial port, then reset

Unmount, not eject: the bootloader ignores the eject request and keeps
reporting its medium as present, so macOS mounts the drive again about a
second after `diskutil eject`, right while bossac is flashing.

Usage: upload.py --arduino-cli PATH --bossac PATH --bin FIRMWARE.bin [--port PORT]
"""

import argparse
import glob
import json
import os
import platform
import struct
import subprocess
import sys
import time

ADAFRUIT_VID = "0x239a"
BOOTLOADER_PIDS = {"0x0157"}
BOOT_TIMEOUT_S = 10.0
VOLUME_TIMEOUT_S = 10.0  # macOS mounts the boot drive ~1.5 s after the port appears
UNMOUNT_RETRY_S = 10.0
REMOUNT_CHECK_S = 2.0


def list_ports(arduino_cli):
    out = subprocess.run([arduino_cli, "board", "list", "--format", "json"],
                         capture_output=True, text=True, check=False).stdout
    try:
        data = json.loads(out or "{}")
    except json.JSONDecodeError:
        return []
    ports = []
    for entry in data.get("detected_ports", []):
        port = entry.get("port", {})
        props = port.get("properties", {})
        if props.get("vid", "").lower() == ADAFRUIT_VID:
            ports.append((port.get("address"), props.get("pid", "").lower()))
    return ports


def touch_1200(port):
    """Open at 1200 baud and drop DTR: the firmware then jumps to the bootloader."""
    import fcntl
    import termios
    fd = os.open(port, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
    try:
        attrs = termios.tcgetattr(fd)
        attrs[4] = attrs[5] = termios.B1200
        attrs[2] |= termios.HUPCL
        termios.tcsetattr(fd, termios.TCSANOW, attrs)
        if hasattr(termios, "TIOCMBIC") and hasattr(termios, "TIOCM_DTR"):
            fcntl.ioctl(fd, termios.TIOCMBIC, struct.pack("I", termios.TIOCM_DTR))
    finally:
        os.close(fd)


def boot_volumes():
    roots = ["/Volumes/*"] if platform.system() == "Darwin" else ["/media/*/*", "/run/media/*/*"]
    found = []
    for pattern in roots:
        for mount in glob.glob(pattern):
            info = os.path.join(mount, "INFO_UF2.TXT")
            try:
                with open(info, encoding="ascii", errors="replace") as f:
                    if "TRRS" in f.read().upper():
                        found.append(mount)
            except OSError:
                continue
    return found


def unmount_command(mount, force):
    if platform.system() == "Darwin":
        return ["diskutil", "unmount"] + (["force"] if force else []) + [mount]
    source = subprocess.run(["findmnt", "-n", "-o", "SOURCE", mount],
                            capture_output=True, text=True, check=False).stdout.strip()
    if source:
        return ["udisksctl", "unmount", "-b", source] + (["--force"] if force else [])
    return ["umount"] + (["-l"] if force else []) + [mount]


def unmount(mount):
    """Unmount one boot volume. Right after mounting, macOS daemons (storagekitd)
    may still hold it and dissent; wait for them, and only force at the end."""
    deadline = time.time() + UNMOUNT_RETRY_S
    while True:
        force = time.time() >= deadline
        cmd = unmount_command(mount, force)
        print("Unmounting boot volume:", " ".join(cmd))
        result = subprocess.run(cmd, capture_output=True, text=True, check=False)
        if result.returncode == 0:
            break
        message = (result.stderr.strip() or result.stdout.strip()).splitlines()
        if force:
            sys.exit(f"Could not unmount {mount}: {' / '.join(message)}")
        print("  busy, retrying:", message[0] if message else "unknown error")
        time.sleep(0.5)
    end = time.time() + 5
    while os.path.exists(os.path.join(mount, "INFO_UF2.TXT")) and time.time() < end:
        time.sleep(0.1)


def unmount_boot_volumes(wait_for_mount):
    """Make sure no boot volume is mounted, and stays unmounted, before flashing."""
    deadline = time.time() + wait_for_mount
    volumes = boot_volumes()
    while not volumes and time.time() < deadline:
        time.sleep(0.2)
        volumes = boot_volumes()
    for _attempt in range(3):
        for mount in volumes:
            unmount(mount)
        # A drive that gets mounted again would vanish mid-mount at the reset.
        time.sleep(REMOUNT_CHECK_S)
        volumes = boot_volumes()
        if not volumes:
            return
        print("The boot volume was mounted again; unmounting once more.")
    sys.exit("The OS keeps mounting the boot volume; not flashing. "
             f"Unmount {', '.join(volumes)} by hand and rerun.")


def main():
    parser = argparse.ArgumentParser(description="Flash the TRRS Trinkey safely.")
    parser.add_argument("--arduino-cli", required=True)
    parser.add_argument("--bossac", required=True)
    parser.add_argument("--bin", required=True)
    parser.add_argument("--port", default="", help="serial port of the running firmware")
    args = parser.parse_args()

    ports = list_ports(args.arduino_cli)
    boot_ports = [p for p, pid in ports if pid in BOOTLOADER_PIDS]
    just_reset = not boot_ports
    if just_reset:
        app_port = args.port or next((p for p, pid in ports if pid not in BOOTLOADER_PIDS), "")
        if not app_port:
            sys.exit("No TRRS Trinkey found (pass PORT=..., or double-tap reset to enter the bootloader).")
        print(f"Resetting {app_port} into the bootloader")
        touch_1200(app_port)
        deadline = time.time() + BOOT_TIMEOUT_S
        while time.time() < deadline and not boot_ports:
            time.sleep(0.3)
            boot_ports = [p for p, pid in list_ports(args.arduino_cli) if pid in BOOTLOADER_PIDS]
        if not boot_ports:
            sys.exit("The bootloader did not appear; double-tap the reset button and retry.")
    boot_port = boot_ports[0]
    print(f"Bootloader on {boot_port}")

    # The OS mounts the boot drive a moment after the port appears. Unmount it
    # before the reset at the end of flashing, so it never vanishes while mounted.
    # A board that was already in the bootloader has had its chance to mount.
    automounts = platform.system() == "Darwin"
    unmount_boot_volumes(VOLUME_TIMEOUT_S if automounts and just_reset else 2.0)

    cmd = [args.bossac, f"--port={os.path.basename(boot_port)}", "-U", "-i",
           "--offset=0x2000", "-w", "-v", args.bin, "-R"]
    print("Flashing:", " ".join(cmd))
    result = subprocess.run(cmd, capture_output=True, text=True, check=False)
    lines = [l for l in (result.stdout + result.stderr).splitlines() if "pages)" not in l]
    print("\n".join(lines[-6:]))
    if result.returncode != 0:
        sys.exit("Flashing failed. The Trinkey stays in its bootloader with the boot volume "
                 "unmounted, so it is safe to run the upload again (or to unplug).")
    print("Done; the Trinkey is restarting with the new firmware.")


if __name__ == "__main__":
    main()
