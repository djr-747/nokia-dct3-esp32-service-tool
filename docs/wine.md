# MBUS and FBUS under Wine

## Using the Windows flasher

The 6090 [offline file tests](eeprom.md#nokia-6090) used Wine 11.0 on
Ubuntu 26.04.1 LTS. Earlier 6110 bench tests used Wine 10.0.
Native Windows and its USB serial drivers remain untested.

The project's `dct3-gui.exe` and `dct3.exe` speak the ESP32 station
protocol directly. Select the COM port that points at the ESP32 USB
device. To check the current Wine prefix, run

```sh
ls -l "${WINEPREFIX:-$HOME/.wine}/dosdevices"/com*
```

On one test system `com33` pointed at `/dev/ttyUSB0`. The number varies.
In the desktop, enter the corresponding port, click **Check** to query
the ESP32, select the physical board and click **Identify**. A Nokia 6110
identified as `NSE-3` with flash ID `00898892` in this configuration.
Only one application can use the USB device at a time.

![Win64 desktop under Wine with the 6110 profile and a selected message](images/win64-wine.png)

The screenshot uses COM247 on an isolated test system. Drag to select
text in **Messages**, double-click a line or click a status field.
Ctrl+C copies the selection. Treat the clipboard like a log file and
remove handset identifiers before sharing it.

## Connecting older service tools

Use the Linux `dct3 bridge` command when a Windows service tool expects a
serial cable. The bridge translates bytes in both directions between a
Linux pseudo-terminal and the station's USB command protocol.

```text
Windows tool    Wine          Linux host        ESP32           Powered phone
    COM3  ──  dosdevices  ──  dct3 bridge  ──  USB/UART  ──  MBUS or FBUS
```

The USB port runs at 921600 baud, 8N1. Mapping it directly to COM3 sends
the tool's raw bytes to the station command parser. Map the service
terminal to COM3 instead.

| Tool setting | Handset UART | Connection |
| --- | --- | --- |
| MBUS | 9600 baud, 8 data bits, odd parity, 1 stop bit | GPIO25 and GPIO27 share the MBUS wire |
| FBUS | 115200 baud, 8 data bits, no parity, 1 stop bit | GPIO18 to phone RX, GPIO19 from phone TX |
| 5510 Music DSP | 115200 baud, 8 data bits, no parity, 1 stop bit | GPIO19 TX, GPIO18 RX |

All modes use a common ground. Disable software and hardware flow control.
The host selects the ESP32 UART with `--bus`. Changing the Windows baud
rate or control lines does not switch that UART or operate the relay.

**Check the [cable levels](../PINS.md#logic-levels).** In FBUS mode
GPIO18 is a push-pull output. The 5510 DSP mode drives GPIO19 instead.
A pull-up divider on the flash clock or
data lead cannot limit an actively driven high. Use level translation.

## Desktop controls

1. In the Linux desktop, choose **Phone → Serial passthrough** or **F8**.
   Select the ESP32 USB port and the handset bus. For MBUS, leave **Echo**
   on **Wire** unless the client needs another setting.
2. To make COM3 available in Wine, enter the full path to the unused
   `dosdevices/com3` link in the existing prefix. Leave the field empty for
   a native client that accepts a `/dev/pts/N` path. Another option is to
   tick **Use existing pair** and enter the bridge end of the pair.
3. Click **Start**, wait for **Running** and open the client port. The
   counters show bytes sent to and received from the handset. **Ctrl+C**
   copies the displayed port.
4. Close the client connection and press **Stop**. Wait for **Stopped**
   before starting another operation.

The native Windows desktop and CLI use a pre-existing virtual COM pair.
For example, with the station on COM3 and COM8 paired with COM9, enter COM8
as the bridge end and open COM9 in the client. The equivalent command is
`dct3 bridge --port COM3 --bus fbus --tty COM8`.

## Nokia 5510 music DSP

For a tool such as [RetroHack's 5510 DSP service tool](https://retrohack.eu/gsm/nokia-5510-dsp-repair-tool/),
choose **5510 Music DSP** or pass `--bus 5510-dsp`. The updated ESP32 firmware
swaps TX and RX, leaves the charger off and acknowledges the mode explicitly.
Check the [cable direction](../PINS.md#nokia-5510-music-dsp) before starting.
Do not swap the wires again. DSP servicing stays in the external tool.
Use an existing serial pair if its port picker cannot list a pseudo-terminal.
If the desktop reports that the bridge did not confirm the swapped mode,
update the station firmware before continuing.

![Windows passthrough dialog with the swapped 5510 TX and RX pins selected](images/passthrough-5510.png)

## Start the bridge

1. Build the Linux command with `make cli` or `make desktop`. Use an ESP32
   running this project's service firmware. Close any other application
   using its USB port.
2. For the default command below, fit a charged battery, unplug the charger
   and start the phone normally. Wait for startup. The CLI bridge defaults
   to `--power button`. For MBUS and FBUS you can instead specify
   `--power battery-relay`, `--power dual-relay` or `--power relay-only`.
   The desktop uses the main window's Power selection. Both keep the relay
   on until Stop in these modes. **5510 Music DSP** always leaves it off.
3. Select the Wine prefix used by the program and an unused port. The
   following example uses an existing prefix and COM3.

```sh
export WINEPREFIX="$HOME/.wine-nokia"
ls -l "$WINEPREFIX/dosdevices/"
./dist/cli/dct3 bridge --port /dev/ttyUSB0 --bus mbus --link "$WINEPREFIX/dosdevices/com3"
```

The prefix must already exist. Create a new one with
`WINEPREFIX="$HOME/.wine-nokia" wineboot -u` if needed. The bridge
creates one [Wine serial device link](https://fast-mirror.isrc.ac.cn/winehq/wine/docs/en/wineusr-guide.pdf#page=24)
and refuses to replace an existing entry, including a dangling symlink.
If COM3 is taken, choose a free port that the Windows program supports.

4. Wait for **Service cable ready**. In another terminal launch the
   program in the same prefix. Substitute the path to your copy.

```sh
WINEPREFIX="$HOME/.wine-nokia" wine "/path/to/service-tool.exe"
```

5. Select COM3 and MBUS in the Windows tool. Start with a read such as
   phone information. The bridge forwards traffic in both directions.
   A write command from the Windows tool reaches the handset without
   the native flasher's backup or confirmation checks. To log frames
   for debugging, set `DCT3_BRIDGE_TRACE=/path/to/trace.log` when
   starting the bridge. Each TX/RX byte is logged as hex, with the
   single-wire echo omitted from the phone-to-tool direction.
6. Close the Windows program. Press Ctrl+C in the bridge terminal. This
   closes the service UART, releases the USB port and removes the
   temporary link. To test FBUS, restart with `--bus fbus` and choose
   FBUS in the program. For a flash session, return the handset to its
   powered-off state first.

## MBUS echo

A single-wire cable normally receives its own transmission. Start with
`--echo wire`, the default. Rerun the bridge with an alternate setting
only if the program's cable test requires it.

| Option | What the Windows tool receives |
| --- | --- |
| `--echo wire` | All bytes received by the ESP32, including the handset bus echo |
| `--echo local` | An immediate local copy of the outgoing bytes, then the reply after a matching wire echo |
| `--echo off` | The reply after a matching wire echo |

Local and off modes suppress only an exact copy at the start of the
same station response. Split or late echoes can still arrive. FBUS has
separate wires and takes no echo option. The bridge leaves frame
assembly, acknowledgements, checksums and retries to the Windows tool.
It adds no protocol responses. USB packet timing differs from a direct
serial cable. Tools that require bit-level flashing or precise control
of DTR and RTS need a different interface.

## Existing serial pair

Without `--link` the bridge prints a new `/dev/pts/N` path for a native
client. A preinstalled [tty0tty](https://github.com/lcgamboa/tty0tty)
pair is another option for tools that check virtual modem lines. Give
the bridge one end and Wine the other. For example, if `/dev/tnt0` and
`/dev/tnt1` are paired, use an unused port in the chosen prefix.

```sh
export WINEPREFIX="$HOME/.wine-nokia"
ln -sT /dev/tnt1 "$WINEPREFIX/dosdevices/com3"
./dist/cli/dct3 bridge --port /dev/ttyUSB0 --bus mbus --tty /dev/tnt0
```

A link you made with `ln` persists. Remove it only if you created it
and it still points to the expected device.

```sh
link="$WINEPREFIX/dosdevices/com3"
if [ "$(readlink "$link")" = /dev/tnt1 ]; then unlink "$link"; fi
```

## Checks and limits

- **Port missing** — Confirm both terminals use the same prefix. Start
  the Windows program after the bridge. Some programs list only COM1–4.
- **No response** — Check power, common ground, the selected bus and
  the pin directions. Stop the bridge before testing `dct3 service` on
  the same port. Do not run both at once.
- **Port in use** — Check `fuser /dev/ttyUSB0` and the target of the COM
  link. A forced process termination can leave an old link. Check it
  before removing it. A pseudo-terminal number may have been reused.
- **Testing** — `make check-passthrough` runs the Linux bridge between
  private terminals. `make check-wine-bridge` tests the Windows serial
  client and Windows bridge host in a prepared `DCT3_TEST_WINEPREFIX`
  using temporary COM mappings. It exercises FBUS, MBUS and 5510 Music DSP
  against a simulated ESP32. Check the actual cable and handset separately.
