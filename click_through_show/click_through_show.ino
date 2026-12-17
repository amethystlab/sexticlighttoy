// This file is part of sexticlighttoy.  GPL v3 or later; see LICENSE.
//
// click_through_show: a show program for fixture 2, driven by a 4-button RF remote
// (RX480E receiver on D6..D9).
//
// The story: a spell is cast.  Purple comes up in stages, then the rainbow
// builds, one color at a time, until all are lit.  Then it moves, then every
// cone goes its own way, and at last the cones flash and blink as they change.
//
//   A  advance           (does nothing on the last step)
//   B  go back           (short fade to the steady state of the previous step)
//   C  nothing, for now
//   D  return to start   (fade to black)
//
// Standalone: copies only the little NeoPixel/cone code it needs from fixture/.

#include <Adafruit_NeoPixel.h>

////////////////////////////////////////////////////////////////////////////
//////////////////////////////// USER-SET //////////////////////////////////

#define NUM_COLORS 7            // 7 or 6.  in the 6 case DROPPED_COLOR is left out.
#define DROPPED_COLOR INDIGO    // which color disappears when NUM_COLORS == 6

#define USE_GAMMA 1             // 1: fades are perceptually even.  0: raw linear PWM.
#define GAMMA 2.6

#define BACK_FADE_SECONDS 0.25   // B: recovery fade to the previous step
#define HOME_FADE_SECONDS 1.0   // D: fade to black / start

#define REHEARSAL_SPEEDUP 1     // e.g. 10 makes every show fade 10x faster, for testing

// the last step: the finished rainbow starts moving.  each cone crossfades through
// the colors in rainbow order, so the rainbow flows out from the purple edge.
#define MOTION_SECONDS_PER_COLOR 1.0  // time for a cone to move on to the next color
#define MOTION_RAMP_SECONDS      5.0  // the motion speeds up from standstill over this long
// the shape of each crossfade between two colors.  1.0 mixes straight in light
// (PWM).  above 1 the midpoints dim (a dip between colors); below 1 they
// brighten (a bulge).  the colors themselves are unchanged.
#define MOTION_BLEND_GAMMA       2.2

// the party, one press after the motion: every cone cycles through the colors on
// its own, each at its own speed, picking a new random speed now and then.
#define PARTY_MIN_SECONDS_PER_COLOR 0.5
#define PARTY_MAX_SECONDS_PER_COLOR 0.67
#define PARTY_RESPEED_SECONDS       2.0  // about how often each cone picks a new speed

// the flashing finale, one press after the party: the cones keep cycling on their
// own, at their own speeds, but each color change becomes a sharp cut with a
// blink: a moment of black, or a white flash (on the white LEDs) that fades into
// the new color.
#define FLASH_MIN_SECONDS_PER_COLOR 1.5  // the range each cone's speed is picked from
#define FLASH_MAX_SECONDS_PER_COLOR 2.0  // (new picks come every PARTY_RESPEED_SECONDS, as in the party)
#define FLASH_IN_SECONDS        1.0  // the crossfades sharpen into cuts over this long
#define FLASH_BLINK_MS          120  // a black blink lasts this long
#define FLASH_WHITE_MS          300  // a white flash fades out over this long
#define FLASH_WHITE_PERCENT     30   // share of blinks that are white flashes, not black (0..100)
#define FLASH_EXTRA_BLINKS_PER_SECOND 0.3  // per cone, random blinks between color changes.  0 for none.

#define TIMING_LOG 0            // 1: print the show clock (and millis()) every 500 frames, to compare with a real clock
#define STACK_LOG 0             // 1: print the least free stack seen (bytes between the stack and the LED buffer) when it drops
#define SERIAL_BUTTONS 0        // 1: the letters a..d sent over serial press A..D, for testing without the remote

// the dimmest visible output: PWM value on a color's brightest channel.  fades
// skip the invisible stretch below this, so a press shows up at once.  raise it
// if the first lit level is too faint to notice.
#define MIN_LIT_PWM 15

// purple, during the opening steps.  levels are perceptual brightness, 0..1.
#define PURPLE_DIM_LEVEL   0.20 // step 1
#define PURPLE_MID_LEVEL   0.50 // step 2
                                // step 3 is full

// fade time, in seconds, to reach each opening step.
const float OPENING_FADE_SECONDS[4] = {
  0,     // step 0: black (not used; start, or D)
  1,    // step 1: dim purple
  0.1,    // step 2: brighter purple
  0.05,    // step 3: full purple
};

// the remote.  set for the RX480E: momentary, active-high.
const uint8_t BUTTON_PINS[4] = {6, 7, 8, 9};   // A, B, C, D
#define BUTTON_ACTIVE_LEVEL HIGH  // level a pin goes to when its button is pressed
#define BUTTON_LATCHING 0         // 1 if the receiver toggles: then any change is a press
// a weak RF link makes the receiver's output flicker during a press.  so a press
// counts the moment the pin goes active, and the button only counts as released
// once the pin has stayed inactive this long: shorter dropouts are ignored, not
// taken as a new press.  a deliberate second tap must come at least this long
// after the first is let go.
#define RELEASE_MS 120
#define BUTTON_LOG 0              // 1: print every raw pin change (ms, button, level), to see the flicker

//////////////////////////////// END USER-SET //////////////////////////////
////////////////////////////////////////////////////////////////////////////


enum ColorName { PURPLE, INDIGO, BLUE, GREEN, YELLOW, ORANGE, RED, ALL_COLORS };

struct PaletteEntry {
  char name[7];         // (at most 6 letters)
  uint8_t r, g, b;      // full-brightness color.  tune by eye for an even-looking rainbow.
  float fade_seconds;   // how long this color takes to fade in when it arrives
};

// the full rainbow, in order.  purple's fade_seconds is unused (see OPENING_FADE_SECONDS).
// (kept in flash, not RAM: read it with palette() and the helpers below.)
const PaletteEntry PALETTE[ALL_COLORS] PROGMEM = {
  {"purple", 160,   0, 255,   0},
  {"indigo",   0,   0, 255,  60},
  {"blue",     0,  80, 255,  60},
  {"green",    0, 255,   0,  60},
  {"yellow", 255, 200,   0,  60},
  {"orange", 255,  80,   0,  60},
  {"red",    255,   0,   0,  60},
};


// which color group each cone belongs to, by position in the rainbow
// (group 0 is purple, the last group is red).  computed by partition.py from
// fixture 2's connection graph: every group is connected, each new color touches
// the previous one, the dark cones stay connected, and the rainbow flows from the
// purple edge {0,1} across to the antipodal edge {16,17}.
#if NUM_COLORS == 7
//                                cone: 0  1  2  3  4  5  6  7  8  9 10 11 12 13 14 15 16 17 18 19
const uint8_t CONE_GROUP[20] =        {0, 0, 1, 1, 1, 2, 5, 5, 5, 4, 4, 3, 3, 2, 2, 6, 6, 6, 4, 3};
#elif NUM_COLORS == 6
const uint8_t CONE_GROUP[20] =        {0, 0, 0, 4, 1, 1, 5, 4, 4, 4, 3, 3, 2, 2, 1, 5, 5, 5, 3, 2};
#else
#error "NUM_COLORS must be 6 or 7 (the cone tables come from partition.py)"
#endif


// fixture constants, copied from fixture/defines.h
#define NEOPIXEL_PIN 12
#define NUM_CONES 20
#define NUM_PIXELS_PER_GROUP 7
#define NUM_PIXELS (NUM_CONES * NUM_PIXELS_PER_GROUP)

#define NUM_OPENING_STEPS 4                            // steps 0..3
#define FULL_PURPLE_STEP (NUM_OPENING_STEPS - 1)       // after this, one color per step
#define MOTION_STEP (NUM_OPENING_STEPS + NUM_COLORS - 1) // after one step per further color
#define PARTY_STEP (MOTION_STEP + 1)
#define FLASH_STEP (PARTY_STEP + 1)
#define LAST_STEP FLASH_STEP

Adafruit_NeoPixel pixels(NUM_PIXELS, NEOPIXEL_PIN, NEO_RGBW + NEO_KHZ800);

uint8_t active_color[NUM_COLORS];  // palette index of each group, in rainbow order

// show state.  levels are perceptual brightness per color group, 0..1.
uint8_t       g_step = 0;
float         g_level[NUM_COLORS];        // what is displayed now
float         g_fade_from[NUM_COLORS];
float         g_fade_to[NUM_COLORS];
unsigned long g_fade_start_ms[NUM_COLORS];     // each group fades on its own clock, so
unsigned long g_fade_duration_ms[NUM_COLORS];  // advancing never stretches an unfinished fade
float         g_min_lit[NUM_COLORS];      // lowest level that actually lights, per group

// rainbow motion: how far, in colors, every cone has moved along the rainbow.
// 0 (or any multiple of NUM_COLORS) is the still rainbow.
float         g_motion = 0;
float         g_motion_speed = 0;         // colors per second, ramping up in MOTION_STEP
float         g_blend_in[NUM_COLORS][3];  // each group's r,g,b in blend space: 256 * (c/255)^(1/MOTION_BLEND_GAMMA)
#define BLEND_STEPS 128                // blend-space 0..256 in this many table steps (half-size: RAM is tight)
uint8_t       g_blend_out[BLEND_STEPS + 1]; // back to PWM: 255 * (i/BLEND_STEPS)^MOTION_BLEND_GAMMA (pow() is too slow per frame)
bool          g_gliding = false;          // leaving MOTION_STEP: easing back to the still rainbow
float         g_glide_from, g_glide_to;
unsigned long g_glide_start_ms, g_glide_ms;

// a weight that eases (in and out) from where it is toward a target
struct Ease {
  float w = 0, from = 0, to = 0;
  unsigned long start_ms = 0, ms = 0;

  void go(float target, unsigned long dur_ms, unsigned long now) {
    from = w; to = target; start_ms = now; ms = dur_ms;
  }
  void set(float v) { w = from = to = v; ms = 0; }
  void update(unsigned long now) {
    if (ms == 0 || now - start_ms >= ms) { w = to; return; }
    float t = (float)(now - start_ms) / ms;
    t = t * t * (3 - 2 * t);
    w = from + t * (to - from);
  }
};

// the party: each cone's own motion (same units as g_motion), its speed, the
// speed it is easing toward, and when it next picks a new one.  g_party.w mixes
// between the shared motion (0) and each cone's own (1); it eases between them
// when the party starts or ends, so the cones converge back smoothly.
float         g_cone_motion[NUM_CONES];
float         g_cone_speed[NUM_CONES];
float         g_cone_target_speed[NUM_CONES];
uint16_t      g_cone_respeed_ms[NUM_CONES];  // low 16 bits of the clock (saves RAM; they're only seconds ahead)
static_assert(PARTY_RESPEED_SECONDS * 1.5 < 30, "PARTY_RESPEED_SECONDS is too long for the 16-bit respeed times");
Ease          g_party;

// the flash: g_flash.w sharpens each crossfade into a cut (0: crossfade, 1: cut).
// each cone remembers the color it shows, to blink when that changes.
// (kept small: RAM is tight once the NeoPixel buffer is allocated.)
enum BlinkKind : uint8_t { NO_BLINK, BLACK_BLINK, WHITE_FLASH };
Ease          g_flash;
uint8_t       g_cone_shown[NUM_CONES];       // nearest color, as a position in the rainbow
uint8_t       g_blink_kind[NUM_CONES];
uint16_t      g_blink_start_ms[NUM_CONES];   // low 16 bits of the clock: blinks are short
unsigned long g_next_extra_blink_ms;         // the next random blink, on a random cone


// the palette lives in flash
PaletteEntry palette(uint8_t color) {
  PaletteEntry p;
  memcpy_P(&p, &PALETTE[color], sizeof p);
  return p;
}
const __FlashStringHelper *colorName(uint8_t color) {
  return (const __FlashStringHelper *)PALETTE[color].name;
}


/////////////////////////////// clock ////////////////////////////////////

// millis() loses time here: pixels.show() keeps interrupts off for ~5.6 ms per
// frame, so timer0's overflow interrupts are dropped and millis() runs ~2.5x
// slow.  instead, keep time with timer1, which counts in hardware with
// interrupts off.  at /1024 it ticks every 64 us and wraps every 4.19 s; we
// read it every frame (a few ms) and accumulate, so no interrupt is needed.
// (timer1 also drives PWM on pins 9 and 10; this sketch uses neither for PWM.)

void startShowClock() {
  TCCR1A = 0;
  TCCR1B = (1 << CS12) | (1 << CS10);  // normal mode, clk/1024
  TCNT1 = 0;
}

// milliseconds since startShowClock().  call at least every 4 s.
unsigned long showMillis() {
  static uint16_t last_count = 0;
  static unsigned long ms = 0;
  static unsigned long us_left = 0;
  uint16_t count = TCNT1;
  us_left += (uint16_t)(count - last_count) * 64UL;
  last_count = count;
  ms += us_left / 1000;
  us_left %= 1000;
  return ms;
}


/////////////////////////////// color output ////////////////////////////////

// fill one cone.  note the fixture's GRBW channel order: Color(g, r, b, w).
void coneColor(uint8_t cone, uint8_t r, uint8_t g, uint8_t b, uint8_t w) {
  pixels.fill(pixels.Color(g, r, b, w), cone * NUM_PIXELS_PER_GROUP, NUM_PIXELS_PER_GROUP);
}

// perceptual level -> PWM scale.  scaling the whole RGB triple by one factor
// keeps the hue fixed during a fade (per-channel gamma would shift it).
float levelToScale(float level) {
  if (level <= 0) return 0;
  if (level >= 1) return 1;
#if USE_GAMMA
  return pow(level, GAMMA);
#else
  return level;
#endif
}

// how far this cone has moved along the rainbow: the shared motion, or in the
// party its own, mixed by g_party.w the short way round the color wheel
float coneMotion(uint8_t cone) {
  if (g_party.w <= 0) return g_motion;
  float d = g_cone_motion[cone] - g_motion;
  d -= NUM_COLORS * floor(d / NUM_COLORS + 0.5);  // wrap into -N/2..N/2
  return g_motion + g_party.w * d;
}

// where this cone is in the rainbow, 0..NUM_COLORS: its own color, moved back by
// its motion, so each color travels outward from the purple edge.
float conePos(uint8_t cone) {
  float pos = CONE_GROUP[cone] - coneMotion(cone);
  pos -= NUM_COLORS * floor(pos / NUM_COLORS);  // wrap into 0..NUM_COLORS
  return pos;
}

// build the blend tables for the moving rainbow (see MOTION_BLEND_GAMMA)
void setupBlend() {
  for (uint16_t i = 0; i <= BLEND_STEPS; ++i) {
    g_blend_out[i] = (uint8_t)(255 * pow((float)i / BLEND_STEPS, MOTION_BLEND_GAMMA) + 0.5);
  }
  for (uint8_t c = 0; c < NUM_COLORS; ++c) {
    const PaletteEntry p = palette(active_color[c]);
    const uint8_t ch[3] = {p.r, p.g, p.b};
    for (uint8_t k = 0; k < 3; ++k) {
      g_blend_in[c][k] = 256 * pow(ch[k] / 255.0, 1.0 / MOTION_BLEND_GAMMA);
    }
  }
}

// blend space (0..256) -> PWM (0..255), interpolating the table so slow
// crossfades stay smooth
float blendToPwm(float x) {
  if (x <= 0) return 0;
  if (x >= 256) return 255;
  x *= BLEND_STEPS / 256.0;
  uint16_t i = (uint16_t)x;
  float frac = x - i;
  return g_blend_out[i] + frac * (g_blend_out[i + 1] - g_blend_out[i]);
}

// how a blink under way changes a cone right now: how far it darkens the color
// (0..1), and the white-LED PWM
float blinkEffect(uint8_t cone, unsigned long now, uint8_t *white) {
  *white = 0;
  uint16_t t = (uint16_t)now - g_blink_start_ms[cone];
  if (g_blink_kind[cone] == BLACK_BLINK && t < FLASH_BLINK_MS) return 1;
  if (g_blink_kind[cone] == WHITE_FLASH && t < FLASH_WHITE_MS) {
    // white fades out as the color fades back in, so the cone never draws
    // full RGB and full white at once
    float k = levelToScale(1 - (float)t / FLASH_WHITE_MS);
    *white = 255 * k + 0.5;
    return k;
  }
  return 0;
}

void render(const float *levels, unsigned long now) {
  float scale[NUM_COLORS];
  for (uint8_t i = 0; i < NUM_COLORS; ++i) scale[i] = levelToScale(levels[i]);

  for (uint8_t cone = 0; cone < NUM_CONES; ++cone) {
    uint8_t grp = CONE_GROUP[cone];
    uint8_t white;
    float s = scale[grp] * (1 - blinkEffect(cone, now, &white));

    // between two colors, crossfade; in the flash, cut sharply halfway
    float pos = conePos(cone);
    uint8_t c0 = (uint8_t)pos;
    if (c0 >= NUM_COLORS) c0 = 0;                 // float rounding at the wrap
    uint8_t c1 = (c0 + 1) % NUM_COLORS;
    float f = pos - c0;
    if (g_flash.w > 0) f += g_flash.w * ((f >= 0.5 ? 1 : 0) - f);
    float rgb[3];
    if (f <= 0 || f >= 1) {  // exactly on a color: use it as is
      const PaletteEntry *p = &PALETTE[active_color[f <= 0 ? c0 : c1]];
      rgb[0] = pgm_read_byte(&p->r); rgb[1] = pgm_read_byte(&p->g); rgb[2] = pgm_read_byte(&p->b);
    } else {                 // between two: mix in blend space, then back to PWM
      for (uint8_t ch = 0; ch < 3; ++ch) {
        float x = g_blend_in[c0][ch] + f * (g_blend_in[c1][ch] - g_blend_in[c0][ch]);
        rgb[ch] = blendToPwm(x);
      }
    }
    coneColor(cone, rgb[0] * s + 0.5, rgb[1] * s + 0.5, rgb[2] * s + 0.5, white);
  }
  pixels.show();
}


/////////////////////////////// steps ////////////////////////////////////

// the steady-state levels at the end of a step
void stepTarget(uint8_t step, float *levels) {
  for (uint8_t i = 0; i < NUM_COLORS; ++i) levels[i] = 0;
  switch (step) {
    case 0: break;
    case 1: levels[0] = PURPLE_DIM_LEVEL; break;
    case 2: levels[0] = PURPLE_MID_LEVEL; break;
    default:  // full purple step and on: full purple, plus one more full color per step
      for (uint8_t i = 0; i <= step - FULL_PURPLE_STEP && i < NUM_COLORS; ++i) levels[i] = 1;
      break;
  }
}

// fade time when arriving at a step by advancing
unsigned long stepFadeMs(uint8_t step) {
  if (step >= MOTION_STEP) return 0;  // no brightness change; the motion ramps up instead
  float seconds = (step < NUM_OPENING_STEPS)
                    ? OPENING_FADE_SECONDS[step]
                    : pgm_read_float(&PALETTE[active_color[step - FULL_PURPLE_STEP]].fade_seconds);
  return (unsigned long)(seconds * 1000.0 / REHEARSAL_SPEEDUP);
}

// the party: give a cone a new random speed to ease toward, and a time to pick
// again.  the flash picks from its own range.
void pickPartySpeed(uint8_t c, unsigned long now) {
  float lo = PARTY_MIN_SECONDS_PER_COLOR, hi = PARTY_MAX_SECONDS_PER_COLOR;
  if (g_step == FLASH_STEP) { lo = FLASH_MIN_SECONDS_PER_COLOR; hi = FLASH_MAX_SECONDS_PER_COLOR; }
  float seconds = lo + (hi - lo) * random(1001) / 1000.0;
  g_cone_target_speed[c] = REHEARSAL_SPEEDUP / seconds;
  float wait = PARTY_RESPEED_SECONDS * random(50, 151) / 100.0;  // 0.5x .. 1.5x
  g_cone_respeed_ms[c] = (uint16_t)(now + (unsigned long)(wait * 1000 / REHEARSAL_SPEEDUP));
}

// the flash: when the next random blink comes, between the color changes
void pickExtraBlink(unsigned long now) {
  if (FLASH_EXTRA_BLINKS_PER_SECOND <= 0) return;
  float wait = random(50, 151) / 100.0  // 0.5x .. 1.5x the average
             / (FLASH_EXTRA_BLINKS_PER_SECOND * NUM_CONES);
  g_next_extra_blink_ms = now + (unsigned long)(wait * 1000 / REHEARSAL_SPEEDUP);
}

void startBlink(uint8_t c, unsigned long now) {
  g_blink_kind[c] = (random(100) < FLASH_WHITE_PERCENT) ? WHITE_FLASH : BLACK_BLINK;
  g_blink_start_ms[c] = now;
}

// begin fading from what's displayed now toward the steady state of `step`.
// with keep_unchanged (used by A), a group whose target isn't changing carries on
// with its current fade at its own pace; only groups that change start a new fade.
// without it (B, D), every group re-fades, so all arrive within fade_ms.
void goToStep(uint8_t step, unsigned long fade_ms, bool keep_unchanged) {
  g_step = step;
  float target[NUM_COLORS];
  stepTarget(step, target);
  unsigned long now = showMillis();
  for (uint8_t i = 0; i < NUM_COLORS; ++i) {
    if (keep_unchanged && target[i] == g_fade_to[i]) continue;
    g_fade_from[i] = g_level[i];
    g_fade_to[i] = target[i];
    g_fade_start_ms[i] = now;
    g_fade_duration_ms[i] = fade_ms;
  }

  if (step >= PARTY_STEP) {  // the party goes on through the flash
    if (g_party.w <= 0) {
      // set every cone off on its own from exactly where it is, at the shared
      // speed; the speeds then drift apart
      for (uint8_t c = 0; c < NUM_CONES; ++c) {
        g_cone_motion[c] = g_motion;
        g_cone_speed[c] = g_motion_speed;
        pickPartySpeed(c, now);
      }
      g_party.set(1);
    } else {
      if (g_party.to < 1) g_party.go(1, BACK_FADE_SECONDS * 1000, now);  // back in mid-convergence
      // party and flash have their own speeds: every cone eases to a new one
      for (uint8_t c = 0; c < NUM_CONES; ++c) pickPartySpeed(c, now);
    }
  } else if (g_party.w > 0 || g_party.to > 0) {
    // leaving the party: the cones converge back onto the shared motion
    g_party.go(0, fade_ms, now);
  }

  if (step == FLASH_STEP) {
    g_flash.go(1, FLASH_IN_SECONDS * 1000 / REHEARSAL_SPEEDUP, now);
    pickExtraBlink(now);
  } else if (g_flash.w > 0 || g_flash.to > 0) {
    // leaving the flash: back to crossfades; blinks under way finish
    g_flash.go(0, fade_ms, now);
  }

  if (step >= MOTION_STEP) {
    g_gliding = false;           // set off from wherever the colors are now
  } else if (g_motion != 0 || g_gliding) {
    // leaving the motion: ease the colors back to the still rainbow, the short
    // way round, over the same time as the brightness fade
    g_motion_speed = 0;
    g_gliding = true;
    g_glide_from = g_motion;
    g_glide_to = (g_motion > NUM_COLORS / 2.0) ? NUM_COLORS : 0;
    g_glide_start_ms = now;
    g_glide_ms = fade_ms;
  }

  Serial.print(F("step ")); Serial.print(step); Serial.print(F(" of ")); Serial.print(LAST_STEP);
  Serial.print(F(", fade ")); Serial.print(fade_ms / 1000.0); Serial.print(F("s"));
  if (step == FLASH_STEP) {
    Serial.print(F(", flash: the cones blink as they change"));
  } else if (step == PARTY_STEP) {
    Serial.print(F(", party: every cone on its own"));
  } else if (step == MOTION_STEP) {
    Serial.print(F(", rainbow in motion"));
  } else if (step > FULL_PURPLE_STEP) {
    Serial.print(F(", adding ")); Serial.print(colorName(active_color[step - FULL_PURPLE_STEP]));
  }
  Serial.println();
}

// the part of a fade below g_min_lit is invisible, so skip it: a fade up from
// dark starts at the first lit level, and a fade down to dark ends there and
// then drops to its real target.
void updateFade(unsigned long now) {
  for (uint8_t i = 0; i < NUM_COLORS; ++i) {
    unsigned long elapsed = now - g_fade_start_ms[i];
    if (elapsed >= g_fade_duration_ms[i]) {
      g_level[i] = g_fade_to[i];
    } else {
      float from = g_fade_from[i], to = g_fade_to[i];
      if (to > from && from < g_min_lit[i]) from = g_min_lit[i];
      if (to < from && to < g_min_lit[i]) to = g_min_lit[i];
      float t = (float)elapsed / g_fade_duration_ms[i];
      g_level[i] = from + t * (to - from);
    }
  }
}

// the party: move each cone at its own speed, easing that speed toward the
// cone's latest random pick, and ease g_party.w in or out
void updateParty(unsigned long now, float dt) {
  g_party.update(now);
  if (g_party.w <= 0 && g_step < PARTY_STEP) return;  // no party: nothing to move

  // the fastest cone gets up to speed from a standstill in MOTION_RAMP_SECONDS
  const float accel = (float)REHEARSAL_SPEEDUP * REHEARSAL_SPEEDUP
                    / (PARTY_MIN_SECONDS_PER_COLOR * MOTION_RAMP_SECONDS);
  for (uint8_t c = 0; c < NUM_CONES; ++c) {
    if ((int16_t)((uint16_t)now - g_cone_respeed_ms[c]) >= 0) pickPartySpeed(c, now);
    float dv = g_cone_target_speed[c] - g_cone_speed[c];
    float most = accel * dt;
    g_cone_speed[c] += (dv > most) ? most : (dv < -most) ? -most : dv;
    g_cone_motion[c] += g_cone_speed[c] * dt;
    if (g_cone_motion[c] >= NUM_COLORS) g_cone_motion[c] -= NUM_COLORS;
  }
}

// advance the rainbow motion: in MOTION_STEP, ramp up to speed and keep moving;
// after leaving it, glide back to the still rainbow.
void updateMotion(unsigned long now) {
  static unsigned long last_ms = 0;
  float dt = (now - last_ms) / 1000.0;
  last_ms = now;

  updateParty(now, dt);

  if (g_step >= MOTION_STEP) {  // in the party too, so B can return to it
    const float top_speed = REHEARSAL_SPEEDUP / MOTION_SECONDS_PER_COLOR;
    g_motion_speed += top_speed * dt / (MOTION_RAMP_SECONDS / REHEARSAL_SPEEDUP);
    if (g_motion_speed > top_speed) g_motion_speed = top_speed;
    g_motion += g_motion_speed * dt;
    if (g_motion >= NUM_COLORS) g_motion -= NUM_COLORS;
  } else if (g_gliding) {
    unsigned long elapsed = now - g_glide_start_ms;
    if (elapsed >= g_glide_ms) {
      g_gliding = false;
      g_motion = 0;
    } else {
      float t = (float)elapsed / g_glide_ms;
      t = t * t * (3 - 2 * t);  // ease in and out
      g_motion = g_glide_from + t * (g_glide_to - g_glide_from);
    }
  }
}

// the flash: start a blink whenever a cone's nearest color changes (which is where
// render() cuts), and now and then on a random cone in between.  call after
// updateMotion().
void updateFlash(unsigned long now) {
  g_flash.update(now);
  bool flashing = (g_step == FLASH_STEP);

  for (uint8_t c = 0; c < NUM_CONES; ++c) {
    uint8_t shown = (uint8_t)(conePos(c) + 0.5);
    if (shown >= NUM_COLORS) shown = 0;
    if (flashing && shown != g_cone_shown[c]) startBlink(c, now);
    g_cone_shown[c] = shown;

    // end finished blinks, long before the 16-bit start time could wrap
    uint16_t t = (uint16_t)now - g_blink_start_ms[c];
    if (t >= FLASH_BLINK_MS && t >= FLASH_WHITE_MS) g_blink_kind[c] = NO_BLINK;
  }

  if (flashing && FLASH_EXTRA_BLINKS_PER_SECOND > 0 && (long)(now - g_next_extra_blink_ms) >= 0) {
    startBlink(random(NUM_CONES), now);
    pickExtraBlink(now);
  }
}

// perceptual level at which a group's brightest channel first rounds to MIN_LIT_PWM
float minLitLevel(const PaletteEntry &p) {
  uint8_t cmax = max(p.r, max(p.g, p.b));
  if (cmax == 0) return 0;
  float scale = (MIN_LIT_PWM - 0.45) / cmax;  // render() rounds with +0.5; stay clear of the edge
#if USE_GAMMA
  return pow(scale, 1.0 / GAMMA);
#else
  return scale;
#endif
}

/////////////////////////////// buttons ////////////////////////////////////

// returns a bitmask of buttons pressed since last call (bit 0 = A ... bit 3 = D)
uint8_t pollButtons(unsigned long now) {
  static uint8_t raw[4];
  static unsigned long changed_ms[4];
#if BUTTON_LATCHING
  static uint8_t stable[4];
#else
  static bool held[4];
  static unsigned long active_ms[4];   // when the pin was last seen active
#endif
  static bool initialized = false;
  uint8_t pressed = 0;

  for (uint8_t i = 0; i < 4; ++i) {
    uint8_t level = digitalRead(BUTTON_PINS[i]);
    if (!initialized) {
      raw[i] = level; changed_ms[i] = now;
#if BUTTON_LATCHING
      stable[i] = level;
#else
      held[i] = (level == BUTTON_ACTIVE_LEVEL);  // held at power-up: wait for a release
      active_ms[i] = now;
#endif
      continue;
    }

    if (level != raw[i]) {
#if BUTTON_LOG
      Serial.print(now); Serial.print(F(" ms  ")); Serial.print((char)('A' + i));
      Serial.print(level == BUTTON_ACTIVE_LEVEL ? F(" on, after ") : F(" off, after "));
      Serial.print(now - changed_ms[i]); Serial.println(F(" ms"));
#endif
      raw[i] = level; changed_ms[i] = now;
    }

#if BUTTON_LATCHING
    // the receiver holds its own state, so its output is steady: any settled change is a press
    if (raw[i] != stable[i] && now - changed_ms[i] >= RELEASE_MS) {
      stable[i] = raw[i];
      pressed |= (1 << i);
    }
#else
    if (level == BUTTON_ACTIVE_LEVEL) {
      active_ms[i] = now;
      if (!held[i]) { held[i] = true; pressed |= (1 << i); }
    } else if (held[i] && now - active_ms[i] >= RELEASE_MS) {
      held[i] = false;
    }
#endif
  }
  initialized = true;
  return pressed;
}

void handleButtons(uint8_t pressed) {
  if (pressed & 0b0001) {  // A: advance
    Serial.println(F("A"));
    if (g_step < LAST_STEP) goToStep(g_step + 1, stepFadeMs(g_step + 1), true);
  }
  if (pressed & 0b0010) {  // B: back
    Serial.println(F("B"));
    if (g_step > 0) goToStep(g_step - 1, BACK_FADE_SECONDS * 1000, false);
  }
  if (pressed & 0b0100) {  // C: nothing, for now
    Serial.println(F("C (no action)"));
  }
  if (pressed & 0b1000) {  // D: home
    Serial.println(F("D"));
    goToStep(0, HOME_FADE_SECONDS * 1000, false);
  }
}


/////////////////////////////// main ////////////////////////////////////

#if STACK_LOG
// fill the free RAM between the heap (the LED buffer) and the stack with a
// pattern; the stack overwrites it as it grows, so the untouched run at the
// bottom is the least free stack there has been.
extern char __heap_start, *__brkval;
const uint8_t STACK_PAINT = 0xA5;
char *heapEnd() { return __brkval ? __brkval : &__heap_start; }

void paintStack() {
  char here;
  for (char *p = heapEnd(); p < &here - 16; ++p) *p = STACK_PAINT;
}

void logStack() {
  static uint16_t least = 0xFFFF;
  uint16_t n = 0;
  for (char *p = heapEnd(); (uint8_t)*p == STACK_PAINT; ++p) ++n;
  if (n < least) {
    least = n;
    Serial.print(F("stack: least free ")); Serial.println(n);
  }
}
#endif

void setup() {
  Serial.begin(115200);
  for (uint8_t i = 0; i < 4; ++i) pinMode(BUTTON_PINS[i], INPUT);
  randomSeed(analogRead(A0));

  // the rainbow actually in use, in order
  uint8_t n = 0;
  for (uint8_t c = 0; c < ALL_COLORS && n < NUM_COLORS; ++c) {
#if NUM_COLORS == 6
    if (c == DROPPED_COLOR) continue;
#endif
    active_color[n++] = c;
  }

  for (uint8_t i = 0; i < NUM_COLORS; ++i) {
    g_level[i] = g_fade_from[i] = g_fade_to[i] = 0;
    g_min_lit[i] = minLitLevel(palette(active_color[i]));
  }

  setupBlend();      // after active_color is filled in
  startShowClock();  // before anything reads showMillis()
  pixels.begin();
#if STACK_LOG
  paintStack();
#endif
  pixels.setBrightness(255);
  render(g_level, 0);

  Serial.print(F("rainbow: ")); Serial.print(NUM_COLORS); Serial.print(F(" colors:"));
  for (uint8_t i = 0; i < NUM_COLORS; ++i) { Serial.print(' '); Serial.print(colorName(active_color[i])); }
  Serial.print(F(".  steps 0..")); Serial.println(LAST_STEP);
}

void loop() {
  uint8_t pressed = pollButtons(showMillis());
#if SERIAL_BUTTONS
  while (Serial.available()) {
    char ch = Serial.read();
    if (ch >= 'a' && ch <= 'd') pressed |= 1 << (ch - 'a');
  }
#endif
  handleButtons(pressed);
#if STACK_LOG
  logStack();
#endif

  // read the clock again: a press just stamped fade starts with showMillis(), and
  // an older "now" could be 1 ms earlier, which makes the fade look long finished
  // (unsigned wraparound) and flashes the group to full for a frame.
  unsigned long now = showMillis();
  updateFade(now);
  updateMotion(now);
  updateFlash(now);
  render(g_level, now);

#if TIMING_LOG
  // timestamp these lines on the PC: real seconds between them vs the millis
  // printed shows whether the clock keeps time while the LEDs are being sent.
  static unsigned int frames = 0;
  if (++frames >= 500) {
    frames = 0;
    Serial.print(F("t ")); Serial.print(showMillis());
    Serial.print(F(" millis ")); Serial.println(millis());
  }
#endif
}
