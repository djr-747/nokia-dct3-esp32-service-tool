# ESP32 service cable pin map

The bench cable connects the ESP32 directly to the phone. It worked on the tested handsets at 3.3 V, outside the 8210’s published input limit. Use level translation. The package includes `service-wiring.svg`. The **ESP32 wiring** section in the source README explains the proposed circuit and its limits.

| ESP32 | Cable / device | Signal role |
|---|---|---|
| GND | Black, phone GND and relay logic GND | Common return |
| GPIO25 | Red MBUS | Open-drain flash clock. Sinks or releases the line. |
| GPIO27 | Joined to GPIO25 and red MBUS | Input that samples the clock node |
| GPIO18 | White, phone FBUS_RX | Open-drain with internal pull-up for flashing. Push-pull TX for FBUS service. RX in 5510 DSP mode. |
| GPIO19 | Blue, phone FBUS_TX | Input for phone acknowledgements and data. Push-pull TX in 5510 DSP mode. |
| GPIO21 | Relay control | Active high. Switches the charger. In Dual relay, the same control also switches a separate battery contact. |
| GPIO22 | Unconnected | Reserved. No separate battery control signal is used. |

The cable colours describe this harness only. Older notes and sketches assigned white and blue the other way around. Check continuity and handset signal direction before connecting a different cable.

## Nokia 5510 music DSP

Choose **5510 music DSP** in Serial passthrough only with the 5510 music
service connection. This reverses the two ESP32 UART directions in firmware.
Leave the cable in its normal orientation. A second swap in the cable cancels
the first. Check that the interface allows GPIO19 to drive the phone and GPIO18
to receive. A fixed-direction level translator wired for ordinary FBUS cannot
do this. The same push-pull level precautions below apply to GPIO19 in this mode.
Stop passthrough before changing connections.

## Logic levels

The Nokia 8210 NSM-3 service-connector table specifies 2.85 V as the upper level for MBUS, FBUS_RX and FBUS_TX. It gives 2.0 V as the lower bound for a logic high and 0.5–0.8 V as the upper bound for a logic low. The classic 3.3 V ESP32 specifies a high input at 0.75 × VDD (2.475 V at 3.3 V) and a typical internal pull-up of 45 kΩ.

In flash mode the firmware leaves GPIO18 open-drain and enables its internal pull-up after the phone's ACK. That allows the released line to rise toward 3.3 V. It worked on the tested phones, but the voltage can exceed the 8210's 2.85 V input limit. A phone-side high of 2.0 V can also fall below the ESP32's guaranteed input-high threshold. Digital GPIO traces do not measure peak voltage, ringing or rise time.

FBUS service mode drives GPIO18 as a push-pull UART output. Its high level can reach 3.3 V. Use level translation designed for this mode. The 2.7 kΩ / 10 kΩ divider in the README is a proposed measurement experiment for GPIO18 in open-drain flash mode only. It cannot clamp the driven FBUS level. It gives about 2.60 V from a 3.3 V source, or about 2.63 V with the ESP32's typical internal pull-up enabled. It has not been tested with the PUP timing. It can feed an unpowered phone and does not fix the FBUS_TX input threshold or MBUS readback. Do not treat it as a complete interface.

For a permanent cable, use a power-off-safe level translator between the ESP32's 3.3 V domain and a measured, switched phone-side domain. The phone-side high must stay at or below 2.85 V. The ESP-to-phone path must preserve open-drain operation. The phone-to-ESP path needs a specified input-high threshold no higher than 2.0 V. Choose translator and pull-up parts from their datasheets, then measure the assembled cable at the phone connector.

## Power switching

Use an active-high relay board for automatic retries. Connect the charger return continuously. Put COM2 and NO2 in series with the low-voltage positive lead only. The common signal ground bypasses a relay in the return lead. Select **Battery + relay** with a charged battery fitted or **Relay only** with the battery removed. Both run the flash and I²C loaders. Use the battery for continuous MBUS and FBUS service. Check relay contact closure and charger polarity before connecting the handset. GPIO21 reports only the logic state.

In **Dual relay**, the bench has separate battery and charger contacts controlled together. GPIO21 high connects both supplies. GPIO21 low disconnects both. The software cannot sense the contact positions. Select this setup only when the bench is wired that way. The two supplies must remain electrically separate.

For manual starts, disconnect the charger and power the phone from a charged battery independently of the relay. Select **Battery + button**. For the flash loader, switch off and press the button briefly at `ARMED`. At `WAIT`, switch off or reseat the battery. For MBUS or FBUS, switch the phone on normally before starting service.

Never put charger voltage on a service pin. The relay controls phone power. The NOR programming supply follows the board circuit. The 6150 needs its UI assembly in place for that supply. External VPP for the 3210 is unsupported.

## References

- [Nokia 8210 NSM-3 system module, service connector table](https://electronicsandbooks.com/edt/manual/Hardware/N/Nokia/Phone/8210/03SYS%20%5B54%5D.pdf#page=10)
- [Espressif ESP32 Series datasheet, DC characteristics](https://documentation.espressif.com/ESP32_datasheet_en.pdf#page=52).
