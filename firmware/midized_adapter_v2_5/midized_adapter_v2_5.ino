/* ============================================================================
 * gb-zed-midized  ADAPTER  v2.5  —  USB-C MIDI ONLY  (no TRS/DIN)
 * ----------------------------------------------------------------------------
 * The USB setup is USB-C into the Mac; the DIN path is gone entirely. So this build has ONE output
 * (USB-MIDI) and ONE input (USB-MIDI), and the whole design question becomes: how do you talk to
 * the USB stack without wrecking the GB link read?
 *
 * WHAT v2.3 ACTUALLY DID WRONG (corrected — v2.4's header blamed flush(), which is wrong):
 *   MIDIUSB.cpp:  flush()    -> USB_Flush()  -> one register write. CHEAP.
 *                 sendMIDI() -> write()      -> USB_Send(), and USB_Send (USBCore.cpp:268) is
 *                 `while (len) { if (!USB_SendSpace(ep)) { if (!--timeout) return -1; delay(1); } }`
 *                 = a BLOCKING 1 ms-granularity spin with a 250 ms timeout.
 *   On AVR the library's own guard is disabled (`#define is_write_enabled(x) (1)`, MIDIUSB.h:74),
 *   so nothing stops it. And even when it does NOT block, sendMIDI still costs tens of microseconds
 *   of interrupt-locked register work. v2.3 called it once per forwarded byte, straight out of
 *   onGbByte() — i.e. inside the ~65 us inter-byte gap of a note burst. That alone is enough to
 *   miss the next bit-0 and misframe, no blocking required.
 *
 * THE RULE THIS BUILD FOLLOWS: onGbByte() NEVER touches USB. It only pushes to a ring. USB work
 * happens exclusively in housekeep(), and only when the link clock has been idle longer than
 * GAP_SAFE_US — comfortably above a burst's ~65 us inter-byte gap, far below the ~20 ms between
 * clock bytes. So a note burst is read at full attention and drains the instant it ends.
 *
 * ⚠ KNOWN LIMIT, to be measured not assumed: a 0xF8 that lands INSIDE a dense note burst is held
 * until the burst ends (up to ~24 ms for a 4-voice retrigger). Idle clocks go out ~GAP_SAFE_US
 * late, which is constant and therefore harmless. If linkcheck shows the burst-held clocks matter,
 * the next lever is shrinking the burst on the gb-zed side (drop the 0xF9 playhead byte, thin the
 * redundant note-offs), NOT doing more work here.
 *
 * gb-zed OUT format (PROTOCOL.md "GBM" v4 — STANDARD MIDI, NO running status):
 *   note-on 0x9n note vel | note-off 0x8n note 0x00 | CC 0xBn cc# val | clock 0xF8 | transport 0xFA/FB/FC
 *   | playhead 0xF9 (gb-zed-internal — dropped) | 0xFE poll filler (SYNC=BOTH — dropped).
 * INBOUND (USB-MIDI from the Mac -> gb-zed): channel messages only, ridden onto A1 during the
 *   transfers gb-zed itself clocks. Currently INERT — SYNC=BOTH is parked in the ROM at GA1.
 *
 * LEDS (L->R, pins 10..5): [0]=POWER  [1..4]=4/4 BEAT SWEEP  [5]=LINK (lit while clocks arrive).
 * BUTTON (pin3) TAP = manual START/STOP. Wiring: A0=clock A1=to-gb A2=from-gb pin4=opto pin3=btn.
 * BUILD: arduino-cli compile --fqbn arduino:avr:micro     (needs MIDIUSB)
 * ============================================================================*/
#include "MIDIUSB.h"

const uint8_t PIN_GB_CLOCK = A0, PIN_GB_DATA_OUT = A1, PIN_GB_DATA_IN = A2, PIN_OPTO_PWR = 4, PIN_BTN = 3;
#define BTN_DOWN HIGH
const uint8_t ledPins[6] = { 10, 9, 8, 7, 6, 5 };
#define LED_POWER 0
#define LED_LINK  5
const uint16_t LINK_HOLD_MS = 500;

#define IDLE_TO_US  120000UL     // wait-for-bit-0 timeout (gb idle) -> let the loop cycle
#define BIT_TO_US     2000UL     // per-edge timeout inside a byte -> abort a corrupt/partial byte
#define GAP_SAFE_US    250UL     // link quiet this long = a REAL gap, safe to spend time on USB.
                                 // A burst's inter-byte gap is ~65us; the gap between clock bytes
                                 // is ~20ms. 250 sits cleanly between the two.
#define RESYNC_US     3000UL     // >=3ms quiet = a true idle -> resync the channel-message parser

/* A1 = data TO gb-zed = PF6 on an Arduino Micro (A0=PF7, A1=PF6, A2=PF5). Direct port writes:
   ~125ns vs ~4us for digitalWrite, inside a 61us half-phase. The reader's own reads stay
   digitalRead — that loop is the one known-good thing here and this build does not touch it. */
#define SI_HIGH()  (PORTF |=  _BV(6))
#define SI_LOW()   (PORTF &= ~_BV(6))
#define SI_BIT(v)  do { if (v) SI_HIGH(); else SI_LOW(); } while (0)

/* ---------- USB-MIDI out: queue here, send ONLY from a real link gap ---------- */
volatile uint8_t ub[64][4]; volatile uint8_t ubh = 0, ubt = 0;
void usbPush(uint8_t cin, uint8_t s, uint8_t d0, uint8_t d1) {
  uint8_t nh = (uint8_t)((ubh + 1) & 63); if (nh == ubt) return;   // full -> drop, never block
  ub[ubh][0] = cin; ub[ubh][1] = s; ub[ubh][2] = d0; ub[ubh][3] = d1; ubh = nh;
}
#define usbRT(b)               usbPush(0x0F, (b), 0, 0)
#define usbChannel(s, d0, d1)  usbPush((uint8_t)((s) >> 4), (s), (d0), (d1))

/* ---------- inbound ring (USB-MIDI in -> ridden onto gb-zed's SI) ---------- */
volatile uint8_t rxb[64], rxh = 0, rxt = 0;
uint8_t inStatus = 0, inData = 0;
void rxPush(uint8_t b) { uint8_t nh = (uint8_t)((rxh + 1) & 63); if (nh == rxt) return; rxb[rxh] = b; rxh = nh; }
bool rxEmpty(void) { return rxh == rxt; }
uint8_t rxPeek(void) { return rxb[rxt]; }
void rxDrop(void)  { rxt = (uint8_t)((rxt + 1) & 63); }

void inByte(uint8_t b) {
  if (b >= 0xF8) return;                 // REALTIME: gb-zed is the tempo AND transport master, so an
                                         // external clock must never reach it. 0xFF is our idle level.
  if (b >= 0xF0) { inStatus = 0; return; }
  if (b >= 0x80) {                       // CHANNEL STATUS — notes + CC only.
    uint8_t t = (uint8_t)(b & 0xF0);     // gb-zed's parser hard-codes TWO data bytes, so a
                                         // one-data-byte message (0xCn program change, 0xDn
                                         // pressure) would mis-pair the whole stream from there on.
    if (t != 0x80 && t != 0x90 && t != 0xB0) { inStatus = 0; return; }
    inStatus = b; inData = 0; return;    // not pushed yet — re-emitted per pair below
  }
  if (!inStatus) return;
  /* RE-EXPAND running status: push the status before every data pair. Costs 50% more inbound slots,
     but the ride is lossy at the margins and running status turns ONE lost byte into a permanently
     offset stream, where re-expansion bounds the damage to a single message. */
  if (!inData) rxPush(inStatus);
  rxPush(b);
  inData = (uint8_t)(inData ? 0 : 1);
}

/* ---------- state ---------- */
bool running = false; uint32_t clockCnt = 0;
bool linkOn = false; uint32_t lastClkMs = 0, btnPollAt = 0;
uint8_t pStatus = 0, pData[2], pCnt = 0, pNeed = 0;      // channel-message parser (gb-zed -> USB)
bool siLoaded = false;                                   // A1 holds bit 7 of rxPeek() (ride armed)

void showBeat(void) {
  uint8_t beat = (uint8_t)((clockCnt / 24u) & 3u);
  for (uint8_t i = 1; i <= 4; i++) digitalWrite(ledPins[i], (i == (uint8_t)(1 + beat)) ? HIGH : LOW);
}
void beatsOff(void) { for (uint8_t i = 1; i <= 4; i++) digitalWrite(ledPins[i], LOW); }

bool btnPrev = false;
void pollButton(void) {
  bool down = (digitalRead(PIN_BTN) == BTN_DOWN);
  if (!down && btnPrev) {
    running = !running;
    if (running) { clockCnt = 0; usbRT(0xFA); } else { usbRT(0xFC); beatsOff(); }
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
    MidiUSB.sendMIDI(ev); MidiUSB.flush();                                        // queue drains fast
    ubt = (uint8_t)((ubt + 1) & 63);
    return;
  }
  { midiEventPacket_t in = MidiUSB.read();     // non-blocking; header 0 = nothing waiting
    if (in.header) { inByte(in.byte1); inByte(in.byte2); inByte(in.byte3); } }
}

/* ---------- CONTINUOUS reader (v2.3, verbatim) + the A1 RIDE folded into its bit loop ---------- */
bool gbReadByte(uint8_t *out) {
  uint32_t t0 = micros();                                // wait for bit-0 (clock LOW)
  while (digitalRead(PIN_GB_CLOCK) == HIGH) {
    uint32_t hi = (uint32_t)(micros() - t0);
    housekeep(hi);
    /* Keep A1 loaded with the pending byte's bit 7. It MUST be on the wire before the falling edge
       that opens bit-cell 0 — by the time we can detect that edge it is far too late. */
    if (!rxEmpty()) { SI_BIT(rxPeek() & 0x80); siLoaded = true; } else { SI_HIGH(); siLoaded = false; }
    if (hi > RESYNC_US) pStatus = 0;                     // a REAL idle -> resync the parser
    if (hi > IDLE_TO_US) return false;
  }

  /* Only claim a byte if its bit 7 actually made it onto the wire above — otherwise bit-cell 0 goes
     out as the idle 1 and gb-zed receives a corrupted byte. A byte that arrived in the last few
     microseconds simply rides the NEXT transfer. On a mid-byte abort we DISCARD rather than retry
     (a retried note-on could double-trigger a voice). */
  uint8_t ride = 0; bool riding = false;
  if (siLoaded && !rxEmpty()) { ride = rxPeek(); rxDrop(); riding = true; }
  siLoaded = false;

  uint8_t b = 0;                                         // read 8 bits MSB-first, sample on rising edge
  for (uint8_t i = 0; i < 8; i++) {
    uint32_t e = micros();
    while (digitalRead(PIN_GB_CLOCK) == LOW)  { if ((uint32_t)(micros() - e) > BIT_TO_US) { SI_HIGH(); return false; } }
    b = (uint8_t)((b << 1) | (digitalRead(PIN_GB_DATA_IN) ? 1 : 0));
    if (i < 7) {
      if (riding) SI_BIT(ride & (uint8_t)(0x40 >> i));   // present bit-cell i+1 during THIS high phase
      e = micros();
      while (digitalRead(PIN_GB_CLOCK) == HIGH) { if ((uint32_t)(micros() - e) > BIT_TO_US) { SI_HIGH(); return false; } }
    }
  }
  if (!rxEmpty()) { SI_BIT(rxPeek() & 0x80); siLoaded = true; }   // chain into the next inbound byte
  else            { SI_HIGH();               siLoaded = false; }
  *out = b; return true;
}

/* ---------- one gb-zed byte -> the USB queue. NOTHING here may touch the USB stack. ---------- */
void onGbByte(uint8_t b) {
  if (b >= 0xF8) {                                  // SYSTEM REAL-TIME — inline, doesn't disturb note parse
    if (b == 0xF9) return;                          // gb-zed playhead step marker — internal, drop
    if (b == 0xFE) return;                          // SYNC=BOTH poll filler: clocked purely to open an
                                                    // inbound slot. Never forward it.
    usbRT(b);
    if (b == 0xF8) {                                // CLOCK
      if (!linkOn) { linkOn = true; digitalWrite(ledPins[LED_LINK], HIGH); }
      lastClkMs = millis();
      if (running) { if ((clockCnt % 24u) == 0u) showBeat(); clockCnt++; }
    } else if (b == 0xFA || b == 0xFB) { running = true; clockCnt = 0; }   // START / CONTINUE
    else if (b == 0xFC) { running = false; beatsOff(); }                   // STOP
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

void setup() {
  pinMode(PIN_GB_CLOCK, INPUT_PULLUP);
  pinMode(PIN_GB_DATA_OUT, OUTPUT); SI_HIGH();     // idle HIGH -> gb-zed reads 0xFF and ignores it.
                                                   // (v2.3 idled LOW = 0x00 = a running-status data
                                                   //  byte to gb-zed's parser = phantom notes.)
  pinMode(PIN_GB_DATA_IN, INPUT_PULLUP);
  pinMode(PIN_OPTO_PWR, OUTPUT); digitalWrite(PIN_OPTO_PWR, HIGH);
  pinMode(PIN_BTN, INPUT);
  for (uint8_t i = 0; i < 6; i++) { pinMode(ledPins[i], OUTPUT); digitalWrite(ledPins[i], LOW); }
  digitalWrite(ledPins[LED_POWER], HIGH);
  Serial.begin(115200);
  Serial.println(F("gb-zed-midized adapter v2.5 - USB-C MIDI only (no TRS). ready."));
}

void loop() {
  uint8_t b;
  if (gbReadByte(&b)) onGbByte(b);
}
