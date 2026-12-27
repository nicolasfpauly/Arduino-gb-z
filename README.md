# GB-Z · ArduinoBoy USB MIDI OUT v2.5

Use GB-Z on a Game Boy to send notes, MIDI clock and transport to a Mac over USB. The Game Boy sets the tempo. This firmware is USB-only. It does not drive a DIN output or act as an external sync master for the Game Boy.

[Open the Arduino sketch](firmware/midized_adapter_v2_5/midized_adapter_v2_5.ino)

## Hardware

The target is an ATmega32U4 adapter with the Arduino Micro profile. Check your board before uploading. ArduinoBoy variants differ in their clock and data connections.

| Adapter pin | Function |
| --- | --- |
| A0 | Game Boy link clock |
| A1 | Data to Game Boy |
| A2 | Data from Game Boy |
| D3 | Start/stop button, active high |
| D4 | Optocoupler power |
| D10 to D5 | Power, four beat indicators and link status |

## Build

Open the sketch in Arduino IDE, select Arduino Micro, install MIDIUSB and choose Verify. Alternatively, from the repository root, use Arduino CLI.

```sh
arduino-cli core install arduino:avr@1.8.8
arduino-cli lib install MIDIUSB@1.0.5
arduino-cli compile --fqbn arduino:avr:micro firmware/midized_adapter_v2_5
```

The build was checked with Arduino CLI 1.5.1. It uses 6,964 bytes of flash and 798 bytes of static RAM. Compiling does not change the adapter. Back up the current firmware and confirm the board and bootloader before uploading a replacement.

## Use

1. Connect the adapter to the Game Boy Link port and the Mac via a USB data cable.
2. In GB-Z choose MIDI OUT and use internal tempo. Enable note output for the tracks you want to play.
3. Select the adapter as a MIDI input in your DAW. Enable external MIDI clock reception if the DAW should follow GB-Z. Avoid routing the clock back to the adapter.
4. Start a pattern on GB-Z. Check note events and clock separately, then check transport and dense passages. The button can send manual Start and Stop.

To identify the installed version, open the serial monitor at 115200 baud and check the startup banner for v2.5.

## Why this version

A USB send can block while the adapter is reading a burst of link bytes. Version 2.5 queues the data and services USB after 250 microseconds of link inactivity. Clock events can still be delayed during a dense burst.

The original hardware test notes confirm notes and sync over USB. This publication was compile-tested only. It includes no Game Boy ROM. A personal setup comment was edited for publication.

Sketch SHA-256

```text
29a1261d5c2e27c1ff313a04f73476128eb337a85690a66fecafcfb609a3ee8f
```
