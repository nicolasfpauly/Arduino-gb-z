# ArduinoBoy for GB-Z · Changelog

[Download v2.6](https://github.com/nicolasfpauly/Arduino-gb-z/releases/tag/v2.6) · [Setup and pin assignments](README.md)

Dates refer to development and test sessions. Earlier experiments are recorded here so you can follow the design without installing obsolete sketches.

## v2.6 · One firmware for MIDI IN and OUT

**31 July 2026 · OP-XY results recorded 1 August**

Switch the clock source on the Game Boy without reflashing the adapter. In **OUT**, GB-Z sends clock and notes. In **IN**, an external sequencer can control tempo, transport and notes. In **BOTH**, GB-Z keeps its own tempo and accepts notes and CCs.

- GB-Z sends a handover byte when entering IN. A long button press provides a manual override if the adapter missed the switch.
- The adapter handles transport separately from clock ticks. A Start or Stop message can now survive the next clock tick.
- USB packet lengths are decoded before forwarding data. Clock ticks are counted, and the adapter leaves time for the Game Boy to receive the next byte.

The original GB0 and OP-XY session confirmed clock and notes in both directions. That result included fixes in the Game Boy ROM as well as the adapter. This build uses USB MIDI only.

## v2.5 · Reliable USB output

**31 July 2026**

A dense run of notes could interrupt the Link reader because sending a USB packet could block. The reader began queuing data and waiting for 250 microseconds of Link inactivity before servicing USB. Notes and sync worked on the original USB rig. External clock input still required a different sketch.

## v2.4 · First combined adapter

**31 July 2026**

Combined output and input handling in one experimental sketch. Testing exposed missed bytes when USB work ran during Link transfers. The subsequent investigation traced the delay to the send operation itself.

## Dedicated input sketches · Clock or keyboard

**28–29 June 2026**

- **Clock IN** let GB-Z follow an external TRS clock and transport.
- **MIDI IN** added notes and controllers, with voice selection by MIDI channel. Heavy note traffic could still cause drops with the vMP ROM.

## v2.1–v2.3 · Reading the Link reliably

**28–29 June 2026**

| Version | Change |
| --- | --- |
| v2.3 | A continuous reader captured bursts of notes, velocity and CCs for TRS and USB. |
| v2.2 | Restored USB MIDI clock and transport alongside TRS. |
| v2.1 | Used the quiet gap between transfers to regain byte alignment. Reliable input made direct clock forwarding practical. |

## v1–v2.0 · Clock experiments

**28 June 2026**

The first sketches used Timer1 to regenerate MIDI clock from the adapter's crystal. v1.1–v1.3 explored how quickly to follow tempo changes and how to cope with missing ticks. v1.4 isolated clock traffic on TRS. v2.0 counted clock pulses to correct long-term drift. The tests led to the Link reader changes in v2.1.
