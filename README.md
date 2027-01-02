# IntelBTUnified

**A single kext for Intel Bluetooth on Hackintosh.** It replaces `IntelBluetoothFirmware` + `IntelBTPatcher` + `BlueToolFixup`
(a Lilu plugin plus the firmware-loading driver in the same bundle). macOS 12 (Monterey) or later only, Intel/x86_64, OpenCore.

**English** · [Español](README.es.md)

## Status

| | |
|---|---|
| Tested | **Intel AX210** (USB `8087:0032`), macOS 26.7 (Tahoe), Core i7‑6700T, OpenCore, Lilu 1.7.3. Loads the firmware, connects and plays A2DP audio (classic Bluetooth headphones). |
| Untested | The other chips in `devices.txt`, macOS 12 – 25, and BLE devices (the random-address patch only matters for BLE). The revalidation protection (see below) has not been seen acting yet: it only triggers after many hours of uptime. Pairing of new BLE HID devices (mice, keyboards) is not covered (see the note under ForbiddenItlwm). `-btlfxa2dpcheck` (AirPods) is untested: testers wanted. |
| Known issue | After a wake from sleep, Bluetooth can stop working until it is turned off and on again; an app that turns it off during sleep, such as Bluesnooze, avoids it (see [Bluetooth after sleep](#bluetooth-after-sleep)). Cause not established. |
| Unconfirmed | The kernel log lines from the patches (`ibtp`, `btlfx`): the `dmesg` buffer had already lost them when it was checked. |

Use at your own risk: this is unsigned kernel code. Keep the original kexts around so you can roll back.

## Supported chips

The list comes from [`devices.txt`](devices.txt), the single source of truth (it generates the driver table and the `Info.plist` personalities).
Product IDs with vendor `0x8087`: `0025` `0026` `0029` `0032` `0033` `0035` `0036` `0038` `07dc` `0a2a` `0a2b` `0aa7` `0aaa`.
An ID that is not in the table is rejected instead of being silently treated as Gen2. To add a chip: one line in `devices.txt`
(plus its firmware in `fw/` if needed) and rebuild. In practice only the Gen3 path (AX210) has been exercised.

## Firmware

`fw/` holds the files the driver uploads to the chip. Since 1.3.0 (first in 1.3.0b1) the AX210's `ibt-0041-0041.sfi` comes from
[linux-firmware](https://gitlab.com/kernel-firmware/linux-firmware) (`BT_Solar_REL82251_23.50.26393.82251`, built 2026-09-23,
commit `52745e5d9b2b`). Up to 1.2.0 it was the October 2023 build that came with IntelBluetoothFirmware. Since 1.3.4b1, the AX200's
`ibt-20-*` files also come from linux-firmware (`BT_CyclonePeak_A0_REL53636`, built 2024-08-13; before, a December 2019 build, see
[#6](https://github.com/laguillo/IntelBTUnified/issues/6)); they have not been tested here. The other files are the ones
IntelBluetoothFirmware ships (last updated there in February 2024).

The chip keeps its firmware across a restart, so a new firmware only loads after a full shutdown. To see which one is running:

```sh
system_profiler SPBluetoothDataType | grep "Firmware Version"
```

On an AX210 it shows `v12619` with 1.3.0's firmware and `v13719` with the previous one (the number is not a date).

## Installation (OpenCore)

1. Download the zip from [Releases](../../releases) (or build it, see below): `…-AX210-AX211.zip` contains only the AX210/AX211 firmware
   (≈1.6 MB); `…-full.zip` contains every firmware (≈11 MB). **AX211 with 1.3.1 or older: use the full zip.** The AX210 zip of those
   releases only has the AX210's `ibt-0041-0041`, not the `ibt-0040-0041` / `ibt-1040-0041` files an AX211 asks for.
2. Copy `IntelBTUnified.kext` to `EFI/OC/Kexts/`.
3. In `config.plist` → `Kernel → Add`: **remove `IntelBluetoothFirmware`, `IntelBTPatcher` and `BlueToolFixup`** and add this one **after Lilu**.
   Loading them together would apply the patches twice.
4. In `NVRAM → Add → 7C436110-AB2A-4BBB-A880-FE41995C9F82` add `bluetoothExternalDongleFailed` (Data, `00`) and
   `bluetoothInternalControllerInfo` (Data, `0000000000000000000000000000`), and list both names under `NVRAM → Delete` for the
   same GUID (OpenCore only overwrites variables listed there). BlueToolFixup's
   [README](https://github.com/acidanthera/BrcmPatchRAM#bluetoolfixupkext) asks for them for Intel Bluetooth; if you used
   BlueToolFixup you probably have them already. This kext does not set them. On macOS 14 and older, `-btlfxnvramcheck` can replace
   them (BlueToolFixup's README calls it much less efficient); from macOS 15 the kext ignores that boot-arg. The test machine has
   both set; Bluetooth without them has not been tested.
5. Reboot and check:
   - `ioreg -rc IntelBluetoothFirmware | grep fw_name` → `ibt-0041-0041.sfi` on an AX210 (`(already running)` if the chip kept its
     firmware across a reboot without a power cycle; that is normal, but a new firmware then only loads after a full shutdown,
     see [Firmware](#firmware)).
   - `system_profiler SPBluetoothDataType` → `State: On`.
   - `ioreg -c IntelBTUnified -r` → the Lilu plugin is active (`VersionInfo`).

### Boot-args

| Argument | Effect |
|---|---|
| `-ibtoff` | Disables the plugin (patches). `-ibtcompatoff` and `-btlfxoff` also work. |
| `-ibtupatchoff` | Disables only the IntelBTPatcher part (the HCI hook that sends the random BLE address). Needed with ForbiddenItlwm's `BTLEAdvFixup` (see below). |
| `-ibtubluetooloff` | Disables only the BlueToolFixup part (the `BlueTool`/`bluetoothd` patches and the pagein eviction). Third-party Bluetooth does not work on macOS 12+ without those patches, so use it only for diagnosis or when another kext applies them. |
| `-ibtdbg` | Debug logging (`-ibtcompatdbg`, `-btlfxdbg`). |
| `-ibtbeta` | Allows macOS newer than the declared maximum (`-ibtcompatbeta`, `-btlfxbeta`). |
| `-btlfxboardid` | Patches the board-id in `BlueTool`/`bluetoothd` (macOS 14+). |
| `-btlfxallowanyaddr` | Skips the "same address as the internal module" check (macOS 12.4+). |
| `-btlfxnvramcheck` | Skips the internal-controller NVRAM check, instead of setting the NVRAM variables of step 4 (macOS 14 or earlier; ignored from macOS 15). |
| `-btlfxa2dpcheck` | From 1.3.1, off by default. Patches `bluetoothd` so Apple headphones (AirPods, Beats…) that connect without sound can start A2DP ([#462](https://github.com/OpenIntelWireless/IntelBluetoothFirmware/issues/462)). Experimental, see below. |
| `-ibtnoevict` | Does not evict patched pages before a pagein (see below). Only for diagnosis: brings back the `bluetoothd` crash loop. |
| `-ibtnorevalidate` | Does not validate patched pages with their original bytes (see below). Only for diagnosis: leaves `bluetoothd` exposed to the "Code Signature Invalid" kills described below. |

### With ForbiddenItlwm (AirDrop)

[ForbiddenItlwm](https://github.com/retropineaple/ForbiddenItlwm)'s `BTLEAdvFixup.kext` hooks the same function as the IntelBTPatcher
part (`IOUSBHostDevice::deviceRequest`), and Lilu panics if two plugins hook the same function. To use both:

- Add `-ibtupatchoff`: `BTLEAdvFixup` takes over that part's job. Add ForbiddenItlwm's own flags too: from ForbiddenItlwm 0.7.0 only
  `-btleadv`, because its `-itlawdl…` set is on by default; older releases need the whole set (see its
  [BOOT-FLAGS](https://github.com/retropineaple/ForbiddenItlwm/blob/main/docs/BOOT-FLAGS.md)).
- In `Kernel → Add`, put `IntelBTUnified.kext` before `BTLEAdvFixup.kext`. `BTLEAdvFixup` must load after the BlueToolFixup patches,
  which this kext applies.
- After rebooting, `ioreg -l -w0 -d1 | grep '"BTLEAdvHookRouted'` must show `1`.
- AirDrop also needs the Mac joined to a Wi-Fi network (one of ForbiddenItlwm's known issues); Ethernet can stay the main connection.
  On this Mac, with only Ethernet connected, the iPad showed up but every send failed (`resolveFailure` in `sharingd`'s log).
- Before updating macOS, boot once without `-btleadv`. If the update still fails, also disable `BTLEAdvFixup` and add
  `-ibtubluetooloff` for the update (ForbiddenItlwm's guide asks the same of `BlueToolFixup`).
- Use `BTLEAdvFixup` 0.9.13 (ForbiddenItlwm v0.7.0-beta.4), 0.9.12 (v0.7.0-beta.3) or 0.9.11 (v0.7.0-beta.2). From 0.9.13, turning
  Bluetooth off and on no longer makes `bluetoothd` restart itself
  ([ForbiddenItlwm #153](https://github.com/retropineaple/ForbiddenItlwm/issues/153)). 0.9.9 (v0.7.0-beta.1) can panic at boot when
  another Lilu plugin hooks `_apfs_vnop_verify` (`-btleadvnoapfs` avoids it at the cost of its APFS fix; 0.9.11 fixes it,
  [ForbiddenItlwm #121](https://github.com/retropineaple/ForbiddenItlwm/issues/121)), and 0.9.8 can panic at boot without the
  boot-arg `keepsyms=1`. From 0.9.8 it also has the revalidation protection for `bluetoothd` (see below). Its hook wraps this kext's
  (it loads later in `Kernel → Add`) and hands the original bytes back before calling ours. The two protections have run together on
  this Mac since 2026-12-04 (0.9.11, 0.9.12, then 0.9.13) with no validation failures; neither has had to act yet (`Revalidations` 0),
  because the machine is shut down every day.

Tested on an Intel AX210 with macOS 26.7.3 (Tahoe), boot-args `debug=0x100 keepsyms=1 msgbuf=1048576 -ibtupatchoff -btleadv`:
1.3.1 since 2026-12-14 with ForbiddenItlwm 0.7.0-beta.4 and BTLEAdvFixup 0.9.13, without its two new flags (untested here:
`-btlfxa2dpcheck` needs Apple headphones, and the pattern of `-btlfxallowanyaddr` does not occur in 26.7.3's `bluetoothd`). Before
that: 1.3.0 with the same pair and with 0.7.0-beta.3 and 0.9.12; 1.3.0b1 (the same code as 1.3.0, in daily use from 2026-12-03) with
0.7.0-beta.2 and 0.9.11; 1.2.0 and 1.3.0b1 with 0.7.0-beta.1 and 0.9.4. It boots without a panic and `bluetoothd` stays up.
`BTLEAdvFixup`'s hooks are active, `awdl0` is up and ForbiddenItlwm's AirDrop scheduler is on. This kext's counters are published
(`Evictions` 2 within the first minutes) and an A2DP headset connects. With 1.3.0b1, AirDrop with an iPad works both ways (a 1.2 MB
PDF each way, over AWDL). 1.1.0 was tested the same way with ForbiddenItlwm 0.6.0-beta.4
(and its `-itlawdl…` set). Another user reports 1.1.0 working on an AX210
([#2](https://github.com/laguillo/IntelBTUnified/pull/2#issuecomment-7117792255)). Long-term stability is not confirmed yet: each kext
works around the APFS crash loop described below in its own way (this one evicts pages before a pagein, `BTLEAdvFixup` hooks
`apfs_vnop_verify`), and both are active at once. Since v0.7.0-beta.3, ForbiddenItlwm's install guide says this kext (1.1.0 or later,
with `-ibtupatchoff`, before `BTLEAdvFixup`) can replace `IntelBluetoothFirmware` and `BlueToolFixup`
([ForbiddenItlwm #139](https://github.com/retropineaple/ForbiddenItlwm/issues/139)).

Note on BLE pairing: ForbiddenItlwm's `INSTALL.md` says IntelBTPatcher/IntelBTUnified carries the fix for pairing new BLE mice and
keyboards on Tahoe. **This kext does not have it** (neither does upstream's IntelBTPatcher 2.5.0). With `BTLEAdvFixup` + `-ibtupatchoff`
`BTLEAdvFixup` provides that fix; without `BTLEAdvFixup`, a new BLE mouse or keyboard may not finish pairing on Tahoe
([OpenIntelWireless/IntelBluetoothFirmware#514](https://github.com/OpenIntelWireless/IntelBluetoothFirmware/issues/514)).

### Bluetooth after sleep

On the test machine, since 2026-12-02, Bluetooth often stops working after a wake from sleep: `bluetoothd` keeps running, but every
command it sends to the controller fails (`status=1205` in its log), and devices do not connect or show as connected but play nothing.
It still happens with ForbiddenItlwm 0.7.0-beta.4 and `BTLEAdvFixup` 0.9.13 (2026-12-14: one of two wakes).

- At wake the controller drops off USB and comes back (`hardware connection lost` in the kernel log), and this kext's driver loads
  its firmware again in about 1.3 s. That part looked the same on a good and a bad wake. The difference is inside `bluetoothd`: on a
  bad wake it does not reattach to the USB transport and keeps sending commands to the device that went away. Another AX210 user
  reports the same pattern ([ForbiddenItlwm #138](https://github.com/retropineaple/ForbiddenItlwm/issues/138)).
- **Fix:** turn Bluetooth off and on again (Control Center). Turning it off makes the stuck `bluetoothd` crash (`SIGBUS` on its stack
  guard) and launchd starts a new one, which works until the next sleep. That crash report is a side effect, not the APFS crash loop
  described below.
- **Workaround:** an app that turns Bluetooth off before sleep and on after wake, such as [Bluesnooze](https://github.com/odlp/bluesnooze).
  With Bluetooth off during sleep, `bluetoothd` sets up the USB transport afresh at wake. With `BTLEAdvFixup` 0.9.13 two wakes in a row
  were clean (no `bluetoothd` restart, no errors, the headset back 5–7 s after the wake); only two wakes so far. With older
  `BTLEAdvFixup` it also worked, through a `bluetoothd` restart (reason 654) each time Bluetooth was turned on.
- It also happened with 1.2.0 and its older firmware, so it is not the 1.3.0 firmware, and it did not happen from 2026-11-27 to
  12-01, with 1.1.0 and ForbiddenItlwm 0.6.0-beta.4. The cause is not established. ForbiddenItlwm lists Bluetooth trouble after a
  wake among its known issues ([#133](https://github.com/retropineaple/ForbiddenItlwm/issues/133),
  [#138](https://github.com/retropineaple/ForbiddenItlwm/issues/138)). If you see it without ForbiddenItlwm, please open an issue.

### AirPods: connected but no sound (testers wanted)

Apple headphones with W1/H1/H2 chips (AirPods, AirPods Pro, Beats…) can connect to a third-party controller but play no sound: Intel
controllers fail Apple's `HCI_Read_Clock` check, so `bluetoothd` aborts the A2DP bring-up in its Fast-Connect reconnect path
([IntelBluetoothFirmware#462](https://github.com/OpenIntelWireless/IntelBluetoothFirmware/issues/462)). With `-btlfxa2dpcheck`, the
kext patches that check in `bluetoothd` so it takes the success path. It is ported from upstream BlueToolFixup
([commit 9fa6e54d85](https://github.com/acidanthera/BrcmPatchRAM/commit/9fa6e54d85), not in any BrcmPatchRAM release yet) and has the
same name, so a config written for upstream works unchanged. There are two patterns: macOS 14 and later, and macOS 12/13.

It is **untested on hardware here**: the test machine only has a headset that is not affected. To try it, add `-btlfxa2dpcheck` to the
boot-args, reboot and reconnect the headphones. To check that it applied, run `sudo dmesg | grep -i a2dp` (see
[Reading the kernel logs](#reading-the-kernel-logs)): you should see a line saying the workaround is enabled and one like
`btlfx: patched /usr/sbin/bluetoothd: fast-connect A2DP gate (macOS 14+)` (or `(macOS 12/13)`). If the pattern does not match your
macOS build, the "patched" line does not appear.

With the BlueToolFixup-FixA2DP fork, `-btlfxallowanyaddr` made the iPhone's hotspot unusable on one machine, and `-btlfxa2dpcheck` on
its own kept AirPods working and the hotspot joined
([ForbiddenItlwm#158](https://github.com/retropineaple/ForbiddenItlwm/issues/158)). Try `-btlfxa2dpcheck` without `-btlfxallowanyaddr`
unless you actually need the latter.

To report the result, open an issue at <https://github.com/laguillo/IntelBTUnified/issues> with the macOS version and build
(`sw_vers`), the headphone model, whether the `dmesg` line appears and whether sound works.

### Reading the kernel logs

The kext's messages do not show up in `log show`; only in `sudo dmesg`. The default buffer (128 KB) fills up quickly (with ForbiddenItlwm,
in about 10 s); enlarge it with `sudo sysctl kern.msgbuf=1048576`, which lasts until the next boot (on macOS 26.7.3 the boot-arg
`msgbuf` has no effect). Look for `ibt`, `ibtp`, `btlfx` and `IntelFirmware`. The `start (IntelBTPatcher=1 BlueToolFixup=1)` line
shows which parts are enabled. You should see `ibtp: routed __ZN15IOUSBHostDevice13deviceRequest…` (unless `-ibtupatchoff`)
and `btlfx: patched /usr/sbin/bluetoothd: …` lines (unless `-ibtubluetooloff`).

The protections also keep counters on the plugin's registry service, so you can check them without `sudo dmesg`:

```sh
ioreg -rc IntelBTUnified | grep -E '"(PatchedPages|Evictions|Revalidations|RevalidationFailures)"'
```

`PatchedPages` is the number of patched pages recorded; `Evictions`, pages evicted before a pagein; `Revalidations`, pages validated again
with the patches in place and checked against their original bytes; `RevalidationFailures`, those that still failed validation.
They are updated when they change, so they may not appear until the first event.

## Building

You only need the **Command Line Tools** (no Xcode), `git`, `python3` and `make`.

```sh
make deps                          # clone MacKernelSDK and Lilu (commits pinned in the Makefile) into deps/
make FW="ibt-0041-*"               # AX210 firmware only → build/IntelBTUnified.kext
make FW="ibt-0040-0041.* ibt-1040-0041.*"   # AX211 firmware only
make clean; make                   # every firmware
make DEBUG=1                       # with DBGLOG
make dist                          # builds dist/IntelBTUnified-<version>-{AX210-AX211,full}.zip
```

Run `make clean` when you change `FW`. To pick another firmware, `FW` takes space-separated glob patterns
(`ls fw/` lists the files; the `ibt-XXXX-YYYY` name comes from the log: `Found device firmware …`).

## What changed from the originals

- **HCI patch (IntelBTPatcher):** it only acts on HCI commands from the Intel controllers in `devices.txt` (it used to inspect requests
  from *any* USB device); the random BLE address is generated per boot (it was a constant shared by every machine); lengths are
  validated (underflow in `wLength - 3`); atomic state; no descriptor leak; macOS ≤ 11 support removed. The extra HCI command (random
  address) now waits at most 1 s even if the original request had no timeout.
- **`bluetoothd`/`BlueTool` patches (BlueToolFixup):** the same ones, and each logs a line the first time it is applied, so a pattern that
  stops matching after a macOS update shows up instead of failing silently.
- **`bluetoothd` crash loop (Bluetooth turning itself on and off):** the patches are written into the file's page cache, and
  `bluetoothd`/`BlueTool` are compressed on the sealed system volume in 64 KB chunks whose hash APFS checks on every pagein. With a
  patched page still resident and a neighbour in the same chunk evicted, the pagein fails (`compressed data hash mismatch`),
  `bluetoothd` dies with `SIGBUS` and launchd restarts it over and over. Upstream BlueToolFixup has the same problem. The kext now
  hooks `vnode_pagein` and evicts the patched pages of the chunk first; they are re-read and re-patched when next used.
- **`bluetoothd` "Code Signature Invalid" (new, not reproduced here):** macOS can validate again the signature of a `bluetoothd` page that is
  still resident with the patches applied; the bytes do not match the signature and macOS kills `bluetoothd` with "Code Signature Invalid"
  (Invalid Page), over and over. It happens after many hours of uptime. ForbiddenItlwm found it
  ([#62](https://github.com/retropineaple/ForbiddenItlwm/issues/62)): in one user's reports, 5 of 20 deaths were on BlueToolFixup pages,
  the same patches this kext applies; `BTLEAdvFixup` fixed it in 0.9.8. The kext now keeps the original bytes of every patched page of
  `BlueTool`/`bluetoothd`; if a recorded page is validated with exactly the patched bytes, it is validated with its original bytes and
  patched again afterwards. It is a different problem from the APFS `SIGBUS` loop above (which is fixed by evicting pages before the
  pagein) and the two protections complement each other. `-ibtnorevalidate` disables only this one.
- **Firmware driver:** a leaked `IOMemoryDescriptor` on every successful bulk write; `start()` error paths (PMstop, closing the device,
  the wrong `stop(this)` call); a leaked reference on `fw_name`; chip generation now taken from `devices.txt`; the uncompressed firmware size is
  stored when packaging instead of assuming 4×; its own `_start`/`_stop` removed, which overrode the ones from `libkmod`.
- **Packaging:** a single bundle and a generated `Info.plist`; reproducible builds without Xcode.

## Layout

```
devices.txt             chip table (single source of truth)
src/IntelBTUnified.cpp  Lilu plugin: HCI patch + bluetoothd/BlueTool patches
src/driver/             IOKit driver and Intel protocol (Gen1/2/3), derived from IntelBluetoothFirmware
fw/                     .sfi/.ddc firmware (Linux linux-firmware, license in licenses/)
scripts/                generators for Devices.h, Info.plist, FwBinary.cpp and kmod_info
Makefile                build with clang + MacKernelSDK + Lilu headers
```

## Credits and license

- [IntelBluetoothFirmware / IntelBTPatcher](https://github.com/OpenIntelWireless/IntelBluetoothFirmware) — zxystd and OpenIntelWireless (GPL‑3.0).
- [BlueToolFixup](https://github.com/acidanthera/BrcmPatchRAM) — Dhinak G and acidanthera.
- [Lilu](https://github.com/acidanthera/Lilu) and [MacKernelSDK](https://github.com/acidanthera/MacKernelSDK) — acidanthera.
- Intel firmware: redistributable under [`licenses/iwlwifi-firmware.txt`](licenses/iwlwifi-firmware.txt); the AX210 and AX200 files from
  linux-firmware under [`licenses/LICENCE.ibt_firmware`](licenses/LICENCE.ibt_firmware), with the same terms.

This project is distributed under **GPL‑3.0‑only** ([`LICENSE`](LICENSE)), inherited from the original projects.
Each source file keeps its original authorship header.
