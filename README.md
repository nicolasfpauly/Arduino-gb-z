# ArduinoBoy for GB-Z · v2.6

[Download v2.6](https://github.com/nicolasfpauly/Arduino-gb-z/releases/tag/v2.6) · [Version history](CHANGELOG.md)

Send notes and clock from the Game Boy to an OP-XY or DAW, or let an external device play and synchronise GB-Z. One sketch handles both directions over USB MIDI.

**[Open the v2.6 Arduino sketch](firmware/midized_adapter_v2_6/midized_adapter_v2_6.ino)** · ATmega32U4 · Arduino Micro profile · USB MIDI only

## Choose who sets the tempo

IN and OUT are named from the Game Boy's point of view. Connect the Game Boy Link cable and the adapter's USB port before choosing a mode. Use a USB MIDI host that can route messages between the adapter and your instrument or DAW.

| Goal | MASTER → SYNC | MIDI SETTINGS | Clock source |
| --- | --- | --- | --- |
| Play an external synth from GB-Z | OUT | NOTE / OUT = ON | GB-Z |
| Follow external clock and transport only | IN | NOTE / IN = OFF | External sequencer |
| Play GB-Z in time with an external sequencer | IN | NOTE / IN = ON | External sequencer |
| Play GB-Z from a keyboard at GB-Z's own tempo | BOTH | NOTE / IN = ON | GB-Z |

On GM114, select **SYNC** on the **MASTER** page and hold **A** while pressing **↑ / ↓** to choose OFF, OUT, IN or BOTH. Changing the clock source stops playback. After a restart, select SYNC and the NOTE switches again.

Open **MIDI SETTINGS** with **A**. Pick a voice or NOTE with **↑ / ↓**, select the IN or OUT column with **← / →**, then use **A + ↑ / ↓** to change the value. Press **B** or **SELECT** to return. IN and OUT channels are independent.

| Voice | P1 · Pulse 1 | P2 · Pulse 2 | WV · Wave | NS · Noise |
| --- | --- | --- | --- | --- |
| Default MIDI channel | 1 | 2 | 3 | 4 |

## MIDI OUT · GB-Z drives the rig

1. Set **SYNC = OUT** and **NOTE / OUT = ON**. For clock only, leave NOTE / OUT off.
2. Route the adapter's USB MIDI output to the receiving instrument. In a DAW, select the adapter as a MIDI input. Match the instrument's receive channel to the voice's OUT channel.
3. Enable external clock and transport reception on the OP-XY or DAW. Disable clock transmission back to the adapter.
4. Start a pattern on GB-Z. Check that the receiver follows Start, tempo changes and Stop. To test notes separately, play P1 on channel 1.

GB-Z sends 24 clock pulses per quarter note. MIDI carries control messages. Monitor audio separately.

## MIDI IN · external sequencer drives GB-Z

1. Stop the external sequencer. Route its MIDI output to the adapter and enable MIDI clock and transport transmission.
2. With the adapter connected, set **SYNC = IN** on GB-Z. Press Play on the external sequencer so it sends a fresh Start message. Clock ticks alone do not start playback.
3. To play a voice, set **NOTE / IN = ON**. Set **WV / IN = 3**, turn up the Wave voice and send MIDI note 60 on channel 3. For melodic voices, use notes 36–83.
4. Change the external tempo, then stop the sequencer. GB-Z should follow both changes.

## BOTH · external keyboard, internal tempo

Set **SYNC = BOTH** and **NOTE / IN = ON**. Route the keyboard to the adapter. For a MiniLab 3, try channel 3 with WV / IN set to 3. Play the keyboard and start GB-Z locally. GB-Z sends its own clock and ignores incoming clock. Incoming CC messages work independently of the NOTE / IN switch. Avoid echoing outgoing notes back into the input.

## Troubleshooting

- **No response after plugging in late?** Stop playback, select OFF and reselect the intended mode. On entering IN, compatible GB-Z builds send a one-byte handover signal (`0xFD`) so the adapter takes over the Link clock. This mechanism was introduced in GA3 and is present in GM114.
- **Clock works but notes are silent?** Check the NOTE switch, channel, voice volume and note range. Try one voice before routing all four.
- **Transport stays stopped?** Send Start from the clock source. Check that only one device sends clock.
- **Button and LEDs.** A short tap sends USB Start or Stop. Holding for at least half a second and releasing manually toggles the adapter's clock role. Use this only to recover a missed handover. The LEDs show power, four beats and link clock activity.

## Board and build

Check the adapter's wiring first. The sketch uses direct AVR port access for the Link signals.

| Pin | Function |
| --- | --- |
| A0 / PF7 | Link clock |
| A1 / PF6 | Data to Game Boy |
| A2 / PF5 | Data from Game Boy |
| D3 | Active-high button |
| D4 | Optocoupler power |
| D10 to D5 | Power, four beat indicators and link activity |

In Arduino IDE, open the sketch, select **Arduino Micro**, install **MIDIUSB** and choose **Verify**. Or compile from the repository root with Arduino CLI.

```sh
arduino-cli core install arduino:avr@1.8.8
arduino-cli lib install MIDIUSB@1.0.5
arduino-cli compile --fqbn arduino:avr:micro firmware/midized_adapter_v2_6
```

Compilation does not flash the board. Arduino CLI 1.5.1 reported 7,732 bytes of program storage and 808 bytes of static RAM.

## Verification

The original 1 August 2026 test notes report successful notes and clock in both directions with the OP-XY, GB-Z GB0 and adapter v2.6. The settings above follow the GM114 handbook. This publication was compile-tested only. No fresh hardware test was performed.

Sketch SHA-256 after editing personal comments for publication

```text
d853f1d22fa87475b33ceee9556aceb76df1f8ab2d85ec196c1da3a04b2e6b36
```
