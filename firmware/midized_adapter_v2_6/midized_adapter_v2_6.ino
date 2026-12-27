/* ============================================================================
 * gb-zed-midized  ADAPTER  v2.6  —  USB-C MIDI, BOTH DIRECTIONS, ONE FIRMWARE
 * ----------------------------------------------------------------------------
 * v2.5 fixed MIDI OUT (hardware-confirmed for notes and sync) but could
 * only ever be a READER, so LINK = IN had nothing driving the link clock. v2.6 adds the master role
 * back and switches between them automatically.
 *
 * WHY IT CANNOT JUST GUESS THE DIRECTION:
 *   For OUT, gb-zed drives the link clock. For IN, the ADAPTER must drive it (gb-zed is the slave).
 *   On the wire a gb-zed sitting STOPPED in OUT and one sitting idle in IN are indistinguishable —
 *   both silent, clock line pulled high. A timeout heuristic therefore cannot tell them apart, and
 *   guessing wrong means two devices driving the clock line against each other.
 *
 * SO gb-zed ANNOUNCES IT (ROM GA3, link_mode_set):
 *   Entering LINK = IN, gb-zed clocks ONE 0xFD out while it is still master, THEN arms as a slave.
 *     0xFD from gb-zed        -> "you take the clock"  -> we become master  (gbMaster = false)
 *     ANY other byte from gb-zed -> only a master can send it -> gb-zed is master (gbMaster = true)
 *   Self-healing: we release the clock line between our own bytes and keep listening, so gb-zed can
 *   always take it back simply by clocking something. The BUTTON is the manual override for the one
 *   case the announce cannot cover — adapter plugged in after the mode was already set.
 *
 * ROLE TABLE
 *   gbMaster = true   gb-zed drives the clock. We read. Inbound USB realtime is DROPPED (in SYNC=BOTH
 *                     gb-zed is the tempo master; feeding it a clock makes it chase its own echo).
 *                     Inbound channel messages RIDE onto A1 during gb-zed's own transfers.
 *   gbMaster = false  We drive the clock. Inbound realtime goes out IMMEDIATELY (that is the sync),
 *                     notes/CC are paced behind it at BYTE_GAP_US.
 *
 * THE ONE RULE THAT MADE OUT WORK, STILL IN FORCE: nothing but the read may happen inside the GB link
 * byte window. onGbByte() never touches the USB stack — it only pushes to a ring; USB work happens in
 * housekeep() and only after GAP_SAFE_US of link quiet. (MIDIUSB's sendMIDI() -> USB_Send() is a
 * blocking delay(1) spin with a 250 ms timeout, and even when it does not block it costs tens of
 * microseconds of interrupt-locked work — either is enough to misframe the reader mid-burst.)
 *
 * LEDS (L->R, pins 10..5): [0]=POWER  [1..4]=4/4 BEAT SWEEP  [5]=LINK (lit while clocks flow).
 * BUTTON (pin3): TAP = start/stop when reading · HOLD >0.5s = force the direction over.
 * Wiring: A0=clock(PF7) A1=to-gb(PF6) A2=from-gb(PF5) pin4=opto pin3=btn.
 * BUILD: arduino-cli compile --fqbn arduino:avr:micro     (needs MIDIUSB)
 * ============================================================================*/
#include "MIDIUSB.h"

const uint8_t PIN_BTN = 3, PIN_OPTO_PWR = 4;
#define BTN_DOWN HIGH
const uint8_t ledPins[6] = { 10, 9, 8, 7, 6, 5 };
#define LED_POWER 0
#define LED_LINK  5
const uint16_t LINK_HOLD_MS = 500;

#define IDLE_TO_US  120000UL     // wait-for-bit-0 timeout (gb idle) -> let the loop cycle
#define BIT_TO_US     2000UL     // per-edge timeout inside a byte -> abort a corrupt/partial byte
#define GAP_SAFE_US    250UL     // link quiet this long = a REAL gap, safe to touch the USB stack.
                                 // A burst's inter-byte gap is ~65us; clock bytes are ~20ms apart.
#define RESYNC_US     3000UL     // >=3ms quiet = a true idle -> resync the channel-message parser
#define HALF_BIT_US        6     // our clock's half-period when WE master (~12us/bit, ~100us/byte)
#define GB_CLK_RECOVER_US 3500UL // v2.6e — recovery after a CLOCK byte specifically (see serviceToGb).
                                 // Budget: 180 BPM = one clock per 13.9ms, so 3.5ms still leaves ~10ms
                                 // per clock period for notes. Raise if notes still drop; lower if
                                 // dense playing feels sluggish.
#define GB_GAP_US       1200UL   // v2.6d — min spacing before EVERY byte we push into gb-zed, clock and
                                 // transport included. gb-zed is a SLAVE: after each byte its port is
                                 // DISARMED until its ISR re-arms, and that ISR cannot start until the
                                 // previous one finishes — and a clock byte's ISR runs four
                                 // seq_subtick()s. v2.6c paced only NOTES (400us) and fired clock with
                                 // no gap at all, so a clock landing behind a note byte hit an unarmed
                                 // port and was SILENTLY DROPPED. Every dropped 0xF8 is 4 subticks
                                 // gb-zed never advances => it runs steadily SLOW, as previously
                                 // measured, and only once
                                 // notes-IN started working and gave the clock something to collide
                                 // with. Budget check: 180 BPM = 72 clocks/s = one per 13.9ms, so 1.2ms
                                 // is comfortable. TUNE HERE if tempo still slips (up) or notes feel
                                 // sluggish (down).
#define HOLD_MS          500     // button hold = force the direction over

/* Direct port I/O. Arduino Micro: A0 = PF7 (clock), A1 = PF6 (to gb), A2 = PF5 (from gb).
   PINF/DDRF/PORTF are all below 0x20 so a bit write is a single 2-cycle SBI/CBI (125ns) — vs ~4us
   for digitalWrite, inside a 61us half-phase. */
#define CLK_HI_P   (PINF & _BV(7))
#define GB_DIN_HI  (PINF & _BV(5))
#define SI_HIGH()  (PORTF |=  _BV(6))
#define SI_LOW()   (PORTF &= ~_BV(6))
#define SI_BIT(v)  do { if (v) SI_HIGH(); else SI_LOW(); } while (0)
#define CLK_DRIVE_HI() do { PORTF |=  _BV(7); DDRF |= _BV(7); } while (0)   /* drive, starting high */
#define CLK_LO()       (PORTF &= ~_BV(7))
#define CLK_HI()       (PORTF |=  _BV(7))
#define CLK_RELEASE()  do { DDRF &= ~_BV(7); PORTF |= _BV(7); } while (0)   /* back to input + pullup */

/* ---------- USB-MIDI out: queue here, send ONLY from a real link gap ---------- */
volatile uint8_t ub[64][4]; volatile uint8_t ubh = 0, ubt = 0;
void usbPush(uint8_t cin, uint8_t s, uint8_t d0, uint8_t d1) {
  uint8_t nh = (uint8_t)((ubh + 1) & 63); if (nh == ubt) return;   // full -> drop, never block
  ub[ubh][0] = cin; ub[ubh][1] = s; ub[ubh][2] = d0; ub[ubh][3] = d1; ubh = nh;
}
#define usbRT(b)               usbPush(0x0F, (b), 0, 0)
#define usbChannel(s, d0, d1)  usbPush((uint8_t)((s) >> 4), (s), (d0), (d1))

/* ---------- inbound ring (USB-MIDI in -> gb-zed) ---------- */
volatile uint8_t rxb[64], rxh = 0, rxt = 0;
uint8_t inStatus = 0, inData = 0;
/* v2.6a: clock and transport get SEPARATE slots. They shared one, and since clock is 24 per quarter
   note while a 0xFA/0xFC is a single one-shot, the very next 0xF8 overwrote the transport byte before
   serviceToGb() could send it — the OP-XY transport had no effect.
   Clock is fine to drop-and-replace (a stale tick is worse than a missed one); transport never is. */
/* v2.6c: clkQ is a COUNT, not a flag. As a bool, two clocks arriving between service passes silently
   collapsed into one — and in LINK=IN gb-zed's tempo IS the incoming clock (4 subticks per 0xF8), so a
   dropped tick is literally lost tempo. Saturates at 4: beyond that we are so far behind that replaying
   more would bunch worse than it heals. */
uint8_t clkQ = 0;
uint8_t transPend = 0;
bool gbMaster = true;                                    // start as a reader; the announce flips us
void rxPush(uint8_t b) { uint8_t nh = (uint8_t)((rxh + 1) & 63); if (nh == rxt) return; rxb[rxh] = b; rxh = nh; }
bool rxEmpty(void) { return rxh == rxt; }
uint8_t rxPeek(void) { return rxb[rxt]; }
void rxDrop(void)  { rxt = (uint8_t)((rxt + 1) & 63); }

/* Payload length of a USB-MIDI packet, from its Code Index Number (the header's low nibble).
   1 = single-byte realtime/common · 2 = program change, channel pressure, 2-byte common
   3 = note on/off, poly pressure, CC, pitch bend, 3-byte common */
static uint8_t cinLen(uint8_t header) {
  switch (header & 0x0F) {
    case 0x5: case 0xF:                       return 1;
    case 0x2: case 0x6: case 0xC: case 0xD:   return 2;
    default:                                  return 3;
  }
}

void inByte(uint8_t b) {
  if (b >= 0xF8) {
    if (gbMaster) return;                // gb-zed holds the tempo — never feed it a competing clock
    if (b == 0xFD || b == 0xFE) return;  // our own back-channel / poll values, not real transport
    if (b == 0xF8) { if (clkQ < 4) clkQ++; }   // COUNT them — a dropped tick is lost tempo, not jitter
    else transPend = b;                  // 0xFA/0xFB/0xFC — its OWN slot, never clobbered by clock
    return;
  }
  if (b >= 0xF0) { inStatus = 0; return; }
  if (b >= 0x80) {                       // CHANNEL STATUS — notes + CC only. gb-zed's parser
    uint8_t t = (uint8_t)(b & 0xF0);     // hard-codes TWO data bytes, so a one-data-byte message
                                         // (0xCn program change, 0xDn pressure) would mis-pair the
                                         // whole stream from there on.
    if (t != 0x80 && t != 0x90 && t != 0xB0) { inStatus = 0; return; }
    inStatus = b; inData = 0; return;
  }
  if (!inStatus) return;
  /* RE-EXPAND running status: push the status before every data pair. Costs 50% more slots, but the
     link is lossy at the margins and running status turns ONE lost byte into a permanently offset
     stream, where re-expansion bounds the damage to a single message. */
  if (!inData) rxPush(inStatus);
  rxPush(b);
  inData = (uint8_t)(inData ? 0 : 1);
}

/* ---------- state ---------- */
bool running = false; uint32_t clockCnt = 0;
bool linkOn = false; uint32_t lastClkMs = 0, btnPollAt = 0, btnDownAt = 0, nextSendAt = 0;
uint8_t pStatus = 0, pData[2], pCnt = 0, pNeed = 0;      // channel-message parser (gb-zed -> USB)
bool siLoaded = false;                                   // A1 holds bit 7 of rxPeek() (ride armed)

void showBeat(void) {
  uint8_t beat = (uint8_t)((clockCnt / 24u) & 3u);
  for (uint8_t i = 1; i <= 4; i++) digitalWrite(ledPins[i], (i == (uint8_t)(1 + beat)) ? HIGH : LOW);
}
void beatsOff(void) { for (uint8_t i = 1; i <= 4; i++) digitalWrite(ledPins[i], LOW); }
void clockSeen(void) {
  if (!linkOn) { linkOn = true; digitalWrite(ledPins[LED_LINK], HIGH); }
  lastClkMs = millis();
  if (running) { if ((clockCnt % 24u) == 0u) showBeat(); clockCnt++; }
}

bool btnPrev = false;
void pollButton(void) {
  bool down = (digitalRead(PIN_BTN) == BTN_DOWN);
  if (down && !btnPrev) btnDownAt = millis();
  if (!down && btnPrev) {
    if ((uint32_t)(millis() - btnDownAt) >= HOLD_MS) {   // HOLD = force the direction over
      gbMaster = !gbMaster;
      if (gbMaster) CLK_RELEASE(); else CLK_RELEASE();   // either way we idle the line released
      SI_HIGH(); siLoaded = false; clkQ = 0; transPend = 0;
    } else {                                            // TAP = manual start/stop
      running = !running;
      if (running) { clockCnt = 0; usbRT(0xFA); } else { usbRT(0xFC); beatsOff(); }
    }
  }
  btnPrev = down;
}

/* ---------- housekeeping. USB work ONLY when the link has really gone quiet. ---------- */
void housekeep(uint32_t idleUs) {
  uint32_t now = millis();
  if (linkOn && (uint32_t)(now - lastClkMs) > LINK_HOLD_MS) { digitalWrite(ledPins[LED_LINK], LOW); linkOn = false; }
  if ((uint32_t)(now - btnPollAt) >= 3) { btnPollAt = now; pollButton(); }
  if (idleUs < GAP_SAFE_US) return;      // still inside a burst — do NOT touch the USB stack
  if (ubt != ubh) {                      // one packet per pass; the idle wait spins thousands of
    midiEventPacket_t ev = { ub[ubt][0], ub[ubt][1], ub[ubt][2], ub[ubt][3] };   // times/sec so the
    MidiUSB.sendMIDI(ev); MidiUSB.flush();                                       // queue drains fast
    ubt = (uint8_t)((ubt + 1) & 63);
    return;
  }
  { midiEventPacket_t in = MidiUSB.read();     // non-blocking; header 0 = nothing waiting
    if (in.header) {
      /* v2.6b — THE notes-IN BUG. A USB-MIDI packet is ALWAYS 4 bytes, but only the first
         cinLen(CIN) payload bytes are real; the rest are padding. v2.6 fed all three in
         unconditionally, so every clock packet {0x0F,0xF8,0x00,0x00} pushed 0xF8 (fine) and then
         TWO 0x00s straight into the note parser as data bytes. With a status latched that injects a
         phantom note pair 24 times per quarter note, which trampled every real note — while sync kept
         working, because the clock flag is set before the damage. Length comes from the CIN nibble. */
      uint8_t n = cinLen(in.header);
      inByte(in.byte1);
      if (n > 1) inByte(in.byte2);
      if (n > 2) inByte(in.byte3);
    } }
}

/* ---------- WE master the clock: bit-bang one byte into gb-zed's slave port ---------- */
void sendGb(uint8_t b) {
  CLK_DRIVE_HI();
  for (uint8_t i = 0; i < 8; i++) {
    SI_BIT(b & 0x80);                      // present the bit while the clock is high
    CLK_LO(); delayMicroseconds(HALF_BIT_US);
    CLK_HI(); delayMicroseconds(HALF_BIT_US);   // gb-zed samples on the rising edge
    b = (uint8_t)(b << 1);
  }
  SI_HIGH();
  CLK_RELEASE();     // ALWAYS release between bytes — this is what lets gb-zed take the clock back
}

/* ---------- CONTINUOUS reader (v2.3, verbatim) + the A1 RIDE folded into its bit loop ---------- */
bool gbReadByte(uint8_t *out) {
  uint32_t t0 = micros();                                // wait for bit-0 (clock LOW)
  while (CLK_HI_P) {
    uint32_t hi = (uint32_t)(micros() - t0);
    housekeep(hi);
    /* Keep A1 loaded with the pending byte's bit 7 — it MUST be on the wire before the falling edge
       that opens bit-cell 0, and by the time we can detect that edge it is far too late. Only while
       gb-zed masters; when WE master, the ring feeds sendGb() instead. */
    if (gbMaster && !rxEmpty()) { SI_BIT(rxPeek() & 0x80); siLoaded = true; } else { SI_HIGH(); siLoaded = false; }
    if (hi > RESYNC_US) pStatus = 0;                     // a REAL idle -> resync the parser
    if (hi > IDLE_TO_US) return false;
  }

  /* Only claim a byte if its bit 7 actually made it onto the wire — otherwise bit-cell 0 goes out as
     the idle 1 and gb-zed receives a corrupted byte. A byte that landed in the last few microseconds
     simply rides the NEXT transfer. On a mid-byte abort we DISCARD rather than retry (a retried
     note-on could double-trigger a voice). */
  uint8_t ride = 0; bool riding = false;
  if (siLoaded && !rxEmpty()) { ride = rxPeek(); rxDrop(); riding = true; }
  siLoaded = false;

  uint8_t b = 0;                                         // read 8 bits MSB-first, sample on rising edge
  for (uint8_t i = 0; i < 8; i++) {
    uint32_t e = micros();
    while (!CLK_HI_P) { if ((uint32_t)(micros() - e) > BIT_TO_US) { SI_HIGH(); return false; } }
    b = (uint8_t)((b << 1) | (GB_DIN_HI ? 1 : 0));
    if (i < 7) {
      if (riding) SI_BIT(ride & (uint8_t)(0x40 >> i));   // present bit-cell i+1 during THIS high phase
      e = micros();
      while (CLK_HI_P) { if ((uint32_t)(micros() - e) > BIT_TO_US) { SI_HIGH(); return false; } }
    }
  }
  if (gbMaster && !rxEmpty()) { SI_BIT(rxPeek() & 0x80); siLoaded = true; }   // chain to the next byte
  else                       { SI_HIGH();               siLoaded = false; }
  *out = b; return true;
}

/* ---------- one gb-zed byte -> the USB queue. NOTHING here may touch the USB stack. ---------- */
void onGbByte(uint8_t b) {
  if (b == 0xFD) {          // THE HANDOVER ANNOUNCE (ROM GA3): gb-zed is about to become a slave.
    gbMaster = false;       // Never forwarded — 0xFD is undefined in MIDI and is ours.
    CLK_RELEASE(); SI_HIGH(); siLoaded = false; clkQ = 0; transPend = 0;
    return;
  }
  gbMaster = true;          // any other byte can only have come from a master
  if (b >= 0xF8) {                                  // SYSTEM REAL-TIME — inline, doesn't disturb note parse
    if (b == 0xF9) return;                          // gb-zed playhead step marker — internal, drop
    if (b == 0xFE) return;                          // SYNC=BOTH poll filler: clocked purely to open an
                                                    // inbound slot. Never forward it.
    usbRT(b);
    if (b == 0xF8) clockSeen();
    else if (b == 0xFA || b == 0xFB) { running = true; clockCnt = 0; }
    else if (b == 0xFC) { running = false; beatsOff(); }
    return;
  }
  if (b >= 0x80) {                                  // CHANNEL STATUS (0x80-0xEF) — start a message
    pStatus = b;
    pNeed = (((b & 0xF0) == 0xC0) || ((b & 0xF0) == 0xD0)) ? 1 : 2;
    pCnt = 0;
    return;
  }
  if (pStatus) {                                    // DATA byte
    pData[pCnt++] = b;
    if (pCnt >= pNeed) { usbChannel(pStatus, pData[0], (pNeed > 1) ? pData[1] : 0); pCnt = 0; }
  }
}

/* ---------- WE are the clock master: push USB MIDI into gb-zed's slave port ---------- */
void serviceToGb(void) {
  /* v2.6c: drain the USB endpoint HARD here. housekeep() takes one packet per call, which is right in
     reader mode (every microsecond in the byte window costs a bit) but wrong when WE own the link: MIDI
     clock and notes share one FIFO, so a clock packet sitting behind a run of note packets only reaches
     clkQ after that many loop passes — each of which may include a ~100us sendGb. Notes made the queue
     long, which is why tempo only slipped once notes-IN started working. Here the link is ours, so
     draining is free. */
  for (uint8_t k = 0; k < 16; k++) {
    midiEventPacket_t in = MidiUSB.read();
    if (!in.header) break;
    uint8_t n = cinLen(in.header);
    inByte(in.byte1);
    if (n > 1) inByte(in.byte2);
    if (n > 2) inByte(in.byte3);
  }
  housekeep(GAP_SAFE_US);                 // LEDs + button (and the outbound queue, normally empty here)
  /* ONE gate for every byte — gb-zed needs the same recovery time whatever we just sent it. */
  if ((int32_t)(micros() - nextSendAt) < 0) return;    // still digesting the previous byte
  if (transPend) {                        // TRANSPORT first — a start/stop must never wait behind a tick
    uint8_t b = transPend; transPend = 0;
    sendGb(b);
    if (b == 0xFC) { running = false; beatsOff(); } else { running = true; clockCnt = 0; }
  }
  else if (clkQ) { clkQ--; sendGb(0xF8); clockSeen();
                   /* v2.6e — a CLOCK needs a LONGER recovery than any other byte. gb-zed answers a
                      0xF8 with four seq_subtick()s, and about one clock in six lands on a step
                      boundary where those subticks trigger up to four voices — milliseconds of work.
                      Its port is re-armed first so ONE byte can wait safely in SB, but a SECOND
                      arriving before that ISR returns overwrites the first and is lost. A lost note
                      byte does not desync the parser (re-expanded status resyncs it, and a stray
                      velocity fails gb-zed's 36-83 range check) — the note just never fires. That is
                      dropped notes, with correct pitch on every note that does. */
                   nextSendAt = micros() + GB_CLK_RECOVER_US; return; }
  else if (!rxEmpty()) { sendGb(rxPeek()); rxDrop(); }    // then notes/CC
  else return;                                           // nothing sent -> do not arm the gate
  nextSendAt = micros() + GB_GAP_US;
}

void setup() {
  CLK_RELEASE();                                   // clock is an input until gb-zed hands it over
  DDRF |= _BV(6); SI_HIGH();                       // A1 output, idle HIGH -> gb-zed reads 0xFF and
                                                   // ignores it. (v2.3 idled LOW = 0x00 = a
                                                   // running-status DATA byte to gb-zed's parser.)
  DDRF &= ~_BV(5); PORTF |= _BV(5);                // A2 input + pullup
  pinMode(PIN_OPTO_PWR, OUTPUT); digitalWrite(PIN_OPTO_PWR, HIGH);
  pinMode(PIN_BTN, INPUT);
  for (uint8_t i = 0; i < 6; i++) { pinMode(ledPins[i], OUTPUT); digitalWrite(ledPins[i], LOW); }
  digitalWrite(ledPins[LED_POWER], HIGH);
  Serial.begin(115200);
  Serial.println(F("gb-zed-midized adapter v2.6 - USB-C MIDI, both directions, auto-handover. ready."));
}

void loop() {
  if (gbMaster) {
    uint8_t b;
    if (gbReadByte(&b)) onGbByte(b);
  } else {
    serviceToGb();
    /* Keep listening: we released the clock after every byte, so gb-zed can take it back at any
       moment simply by clocking something. That is the self-heal for a missed/!stale handover. */
    if (!CLK_HI_P) { uint8_t b; if (gbReadByte(&b)) onGbByte(b); }
  }
}
