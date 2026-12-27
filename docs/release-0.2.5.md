# Nokia DCT3 ESP32 service tool 0.2.5

27 December 2026 · Changes since [0.2.4](release-0.2.4.md)

Wake a phone from the charging screen over FBUS. After a settings reset, keep the handset powered while it saves, then check the result against a known-good backup.

| Wake from charging | After a settings reset |
| --- | --- |
| [![Phone menu with Wake from charging (FBUS) selected](images/wake-detail.png)](images/wake.png) | [![Reset reported, persistence not verified, with a Release power button](images/release-detail.png)](images/release.png) |
| Choose **Phone → Wake from charging (FBUS)**. The tool sends Power once the phone confirms charging mode. | The phone can still be writing to flash when it replies. Wait for saving to finish before releasing the relay. |

*Windows desktop with simulated sessions. Select either image for the full window.*

Download the [Windows desktop and CLI](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.5/dct3-flasher-win64.zip),
[Linux desktop and CLI](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.5/dct3-flasher-linux-x86_64.tar.gz),
[ESP32 images](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.5/dct3-esp32.zip)
or [source](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.5/dct3-source.tar.gz).
Check the archive against [SHA256SUMS](https://github.com/djr-747/nokia-dct3-esp32-service-tool/releases/download/v0.2.5/SHA256SUMS)
and read `START-HERE.txt` in the desktop package.

## Before upgrading

**Update the ESP32 firmware** for the FBUS timing fix and automatic bus cleanup after a lost host connection. Use the matching desktop or CLI build. Updating the ESP32 replaces its application and saved data. Disconnect the phone and charger first. See the [bridge installation guide](ESP32.txt).

**Check unattended service jobs.** If an identity write includes a UI reset, relay modes now wait for you to release power. Use `--no-reset` to skip the reset or `--verify-only` to check the identity without writing.

## Wake from the charging screen

Start with the phone off, a charged battery fitted and the charger relay connected. Choose **Battery + relay** or **Dual relay**. The tool waits for the startup beacon, checks for charging mode and sends the Power key over FBUS. A second beacon confirms the restart. No handset firmware patch is needed.

```sh
dct3 service --port /dev/ttyUSB0 --wake --power battery-relay
```

**Battery + relay** releases the charger after restart. **Dual relay** keeps both supplies connected until you choose **Stop** or press **Ctrl+C**.

## When to release power

MBUS and FBUS now wait for the phone’s response to a UI settings reset. FBUS sends the sequenced request while extended commands are enabled.

| What you see | What it means |
| --- | --- |
| **Reset sent** | The station accepted the request. Keep power connected. |
| **Reset reported** | The phone answered `65/00`. Saving may continue. Wait for the phone to finish before choosing **Release charger** or **Release power**, or pressing **Ctrl+C** in the CLI. |
| **Unconfirmed** | The reply timed out or the connection failed. Check the handset and relay before reconnecting, backing up or trying another write. |
| **Rejected** | The handset refused the request. The tool shows the rejection and does not retry the write. |

The 45-second limit applies to the reply. There is no confirmed handset signal for the last flash write. If the host connection is lost, the ESP32’s independent cutoff still applies, normally 26 seconds after the last bus transaction. The updated firmware releases the UART when that cutoff fires.

## Check what the phone saved

A fresh two-pass backup checks for one complete, live Store A and reads field `0701` on supported layouts. The Library flags incomplete captures for review. You can recover files from them, but the tool skips them when choosing a Base automatically.

Use **Compare snapshots** or compare the fresh backup with a known-good image from the same handset and firmware. The comparison follows the field even if the phone moved it to a different flash location.

```sh
dct3 image diff --model 3410 known-good.fls backup/after-reset/A.fls
```

A match verifies those eight stored bytes. Other preferences may still differ. [How storage readback works](native.md#ui-settings-reset-and-storage-readback)

## Nokia 5510 music DSP

[**retrohack.eu**](https://retrohack.eu/gsm/nokia-5510-dsp-repair-tool/) identified a receive error where the ESP32 could read `0x90` as `0x10` and contributed the UART clock fix. Standard FBUS and 5510 DSP mode now use the APB clock at 115200 baud. MBUS keeps its existing settings.

Press **F8**, choose **5510 music DSP** and select **Start**. The ESP32 swaps TX and RX and leaves the charger relay off. Power the DSP separately and connect the [external service tool](wine.md#nokia-5510-music-dsp) to the client port.

[![Serial passthrough with 5510 music DSP selected](images/passthrough-5510.png)](images/passthrough-5510.png)

## What we verified

- **Physical handset.** The charging-screen sequence worked on an 8210 running 8290 v5.22. Other firmware versions still need confirmation.
- **Emulator.** The 3410 v5.46 and 3395 v4.03 A both continued programming flash after the reset reply. All four MBUS and FBUS runs retained the expected `0701` value and registered on the simulated network after a cold boot.
- **Host and bridge.** 4,041 native checks passed. Linux and Windows under Wine covered delayed replies, disconnects, timeouts and backup handling. The station, family and reader firmware builds passed. Tests checked the clock selection on both FBUS pin layouts.

**Still to test**

- Check the updated ESP32 with a physical 5510 and the DSP utility.
- Measure reset timing on physical handsets.
- Exercise the USB driver and virtual COM ports on native Windows.
