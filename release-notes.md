**Switch between MIDI IN and OUT without changing firmware.** GB-Z can drive the tempo, follow an external sequencer, or accept keyboard input while keeping its own clock.

| On GB-Z | Use it for |
| --- | --- |
| OUT | Send notes and clock to your DAW or OP-XY. |
| IN | Follow external transport and clock. Turn on NOTE / IN to play GB-Z. |
| BOTH | Play GB-Z from a controller while GB-Z sets the tempo. |

Compared with v2.5, this firmware adds automatic clock handover, separates transport messages from clock ticks and correctly handles short USB MIDI packets. USB MIDI only.

**Choose a file.** The INO is the editable Arduino sketch. The HEX is the compiled application without a bootloader, for a matching ATmega32U4 Arduino Micro adapter. Check the pin assignments before installation. Keep a recovery copy of your current firmware.

Compiled with Arduino CLI 1.5.1, Arduino AVR Boards 1.8.8 and MIDIUSB 1.0.5. The original GB0 and OP-XY test session confirmed notes and clock in both directions. No new hardware test was performed.

[Setup and wiring](https://github.com/nicolasfpauly/Arduino-gb-z/blob/v2.6/README.md) · [Version history](https://github.com/nicolasfpauly/Arduino-gb-z/blob/v2.6/CHANGELOG.md)
