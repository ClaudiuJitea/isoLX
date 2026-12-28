<p align="center">
  <img src="docs/images/banner.png" alt="isoLX: bootable USB drives from ISO and disk images, natively on Linux" width="100%">
</p>

<p align="center">
  <a href="https://github.com/ClaudiuJitea/isoLX/releases/latest"><img src="https://img.shields.io/github/v/release/ClaudiuJitea/isoLX?color=e95420&label=release" alt="Latest release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/badge/license-GPL--3.0--or--later-blue" alt="License: GPL-3.0-or-later"></a>
  <img src="https://img.shields.io/badge/platform-Linux-333" alt="Platform: Linux">
  <img src="https://img.shields.io/badge/Qt-6-41cd52" alt="Qt 6">
</p>

**isoLX** creates bootable USB drives and SD cards from ISO and disk images on Linux. It is a
native Qt6 port of [Rufus](https://github.com/pbatard/rufus): the same single-window
workflow, and the same decisions about partition schemes, file systems and boot loaders,
built on Linux tools (sysfs, udev, polkit) instead of Win32 APIs.

## Highlights

- **ISO and DD modes**: file-copy for UEFI/BIOS media, raw writes for ISOHybrid and disk images
- **Disk images**: raw `.img`/`.iso`, compressed `.gz` `.xz` `.zst` `.bz2` `.zip`, VHD and VHDX
- **Partitioning**: MBR, GPT or super floppy; BIOS, UEFI or both; UEFI:NTFS for files over 4 GB
- **File systems**: FAT, FAT32 (any size), NTFS, exFAT, UDF, ext2/3/4
- **Boot loaders**: Syslinux 4/6, GRUB2, Grub4DOS, ReactOS, FreeDOS (with keyboard and codepage)
- **Windows media**: splits `install.wim` over 4 GB for FAT32; optional TPM/Secure Boot/RAM
  bypass, local account, regional settings, privacy and BitLocker options
- **Windows To Go** (experimental): a Windows that runs from the drive, for UEFI and BIOS computers
- **Linux live media**: persistent partitions for Ubuntu (`casper-rw`) and Debian (`persistence`),
  plus automatic label and boot config fix-ups
- **Verification**: optional read-back of the whole drive after writing; image checksums are
  compared with a pasted one or a `SHA256SUMS` file; incomplete downloads are detected
- **Tools**: bad block check with fake drive detection, saving a drive to a VHDX, VHD or raw image
- **Fits the desktop**: light and dark appearance that follow the system, notifications, dock
  progress, no suspend while writing, one window for the images you open
- **Safe by design**: the GUI never runs as root; only whole USB/SD disks that are not system
  disks can be written
- **38 languages**, including right-to-left scripts, with Rufus's translations (the strings that
  only isoLX has are partly translated, and corrections are welcome: `res/loc/isolx.loc`)

## Screenshots

<table>
  <tr>
    <td align="center"><img src="docs/images/main-window.png" alt="Main window, dark" width="380"><br><sub>Dark appearance</sub></td>
    <td align="center"><img src="docs/images/main-window-light.png" alt="Main window, light" width="380"><br><sub>Light appearance</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/advanced-options.png" alt="Advanced drive and format options" width="380"><br><sub>Advanced options</sub></td>
    <td align="center"><img src="docs/images/translated-ui.png" alt="French user interface" width="380"><br><sub>Translated interface (French)</sub></td>
  </tr>
  <tr>
    <td align="center"><img src="docs/images/checksums.png" alt="Checksums compared with a SHA256SUMS file" width="380"><br><sub>Checksums</sub></td>
    <td align="center"><img src="docs/images/about.png" alt="About dialog" width="380"><br><sub>About</sub></td>
  </tr>
</table>

## Install

Download the latest build from the [Releases](https://github.com/ClaudiuJitea/isoLX/releases/latest) page.

**Debian / Ubuntu (.deb)**: built on Ubuntu 26.04, needs Qt 6.10 or newer.

```bash
sudo apt install ./isolx_1.1.0_amd64.deb
```

**AppImage**: x86_64 distributions with glibc 2.35 or newer (Ubuntu 22.04, Debian 12, Fedora 36...);
Qt is bundled.

```bash
chmod +x isoLX-1.1.0-x86_64.AppImage
./isoLX-1.1.0-x86_64.AppImage
```

isoLX runs the system's formatting tools. With the AppImage or a source build, install them yourself:

| Distribution | Packages |
|---|---|
| Debian / Ubuntu | `dosfstools exfatprogs ntfs-3g e2fsprogs pkexec` (optional: `wimtools udftools xz-utils zstd unzip`) |
| Fedora | `dosfstools exfatprogs ntfs-3g e2fsprogs polkit` (optional: `wimlib-utils udftools xz zstd unzip`) |
| Arch | `dosfstools exfatprogs ntfs-3g e2fsprogs polkit` (optional: `wimlib udftools xz zstd unzip`) |

`wimtools` is needed only for Windows images with an `install.wim` over 4 GB, with Windows
customization options, or for Windows To Go.

## Usage

1. Plug in a USB drive and select it under **Device**.
2. Click **Select** and choose an ISO or disk image (or drag it onto the window).
3. Check the suggested partition scheme, target system and file system, then click **Start**.
4. Authenticate when polkit asks: only the writing step runs with administrator rights.

```text
isolx [--iso FILE] [--device /dev/sdX] [--new-instance] [--log] [--lang fr-FR] [--verbose]
isolx --list-devices             # the drives that can be written to; works without a display
```

| Shortcut | Action |
|---|---|
| `Ctrl+O` / `Ctrl+V` | Select an image / paste an image file |
| `Ctrl+L` / `F5` | Log window / refresh devices |
| `Ctrl+,` / `F1` | Settings / about |
| `Alt+F` | List USB hard drives |
| `Alt+E` | Dual BIOS/UEFI mode |
| `Alt+A` | isoLX MBR on/off |
| `Alt+B` | Fake drive detection on/off |
| `Ctrl+Alt+Z` | Zero the whole drive on the next start |

An image that is opened while isoLX is running goes to the window that is already there, unless
that window is writing a drive. See `man isolx` for details.

**Windows To Go** is an **Image option** of Windows images. It needs a fast drive of 32 GB or more
and an NTFS file system. It is experimental: drives made from Microsoft's Windows PE start in
virtual machines (UEFI and BIOS), but a complete Windows was not tested on real hardware.

## Build from source

Requirements: CMake 3.21+, a C++17 compiler, Qt 6.2+ and Qt's SVG plugin for the icons (`cmake g++
qt6-base-dev qt6-svg-plugins` on Debian/Ubuntu; `libqt6svg6` on releases without `qt6-svg-plugins`).

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build -j"$(nproc)"
./build/isolx                    # runs from the build folder, the helper is found next to it
sudo cmake --install build       # optional: system-wide install with polkit policy, desktop file, man page
```

Packages:

```bash
packaging/deb/build-deb.sh            # -> build-deb/isolx_<version>_<arch>.deb (needs dpkg-dev)
packaging/appimage/build-appimage.sh  # -> build-appimage/isoLX-<version>-x86_64.AppImage
```

The AppImage script needs `linuxdeploy`, `linuxdeploy-plugin-qt` and `appimagetool` in the `PATH`.

### Tests

```bash
cmake -S . -B build -DISOLX_TESTS=ON && cmake --build build && ctest --test-dir build --output-on-failure
tests/vm/run.sh build            # isolx-helper as root, on an emulated USB stick (docker, qemu, /dev/kvm)
```

The first command tests the logic and the window; it needs no root and touches no drive (install
`genisoimage` and `wimtools` for all of it). The second one runs every kind of job in a virtual machine.

## How it works

```text
 isolx (GUI, your user)  ──pkexec──▶  isolx-helper (root)
   device list, image scan            re-checks the target, partitions, formats,
   rules ported from Rufus    ◀─JSON─  copies/writes, installs boot records
```

- `isolx` is the interface. It never writes to a device.
- `isolx-helper` receives a single JSON job on stdin and reports progress as JSON lines. It
  checks again that the target is a whole, non-system USB/SD disk of the expected size, and
  opens your image files with your own permissions, not root's.
- With the AppImage, polkit shows its generic "run a program as administrator" prompt,
  because the isoLX policy file only applies to an installed helper.

<details>
<summary><b>Differences from Rufus</b></summary>

- **Not available**: MS-DOS boot (needs Microsoft's `diskcopy.dll`; FreeDOS is offered), saving
  to FFU or ISO (need `dism`/`oscdimg`).
- **Windows To Go**: `wimlib-imagex` applies the image, and isoLX writes the boot configuration
  (BCD) that `bcdboot` creates on Windows.
- **WIM**: handled by the system `wimlib-imagex` tool. WIM indexes (versions, editions) are
  read by isoLX itself.
- **Windows requirement bypass**: always done through `unattend.xml`, not through offline
  registry edits of `boot.wim`.
- **Regional options**: taken from the Linux session (`$USER`, `LANG`, time zone).
- **VHD/VHDX**: read and written by isoLX. Differencing disks and VHDX files whose log needs
  replaying are refused.
- **Persistence**: ext3 partition made with `mkfs.ext3`; config files are patched while they are copied.
- **Downloads**: boot files fetched from the Rufus server must match a Rufus signature or a
  known SHA-256. They are cached in `~/.local/share/isolx/files`.
- **Updates**: the update check is off unless a version file URL is set
  (`-DISOLX_UPDATE_URL=...` or in Settings). It only opens the download page; it never
  downloads or runs anything.

</details>

## Credits

isoLX is based on [Rufus](https://rufus.ie) by Pete Batard and the Rufus contributors, and
includes code from libcdio, ms-sys, Syslinux and UEFI:NTFS. Files ported from Rufus keep
their original copyright notices. The Rufus icons are not used.

## License

[GPL-3.0-or-later](LICENSE), like Rufus.
