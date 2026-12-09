// This file is part of sexticlighttoy.  GPL v3 or later; see LICENSE.
//
// click_through_show: a show program for fixture 2, driven by a 4-button RF remote
// (RX480E receiver on D6..D9).
//
// The story: a spell is cast, but it's too weak -- a dim purple that flickers
// like a failing bulb, then sputters out.  Later the spell works: purple comes
// up in stages, then the rainbow builds, one color at a time, until all are lit.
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

#define BACK_FADE_SECONDS 1.0   // B: recovery fade to the previous step
#define HOME_FADE_SECONDS 1.0   // D: fade to black / start

#define REHEARSAL_SPEEDUP 1     // e.g. 10 makes every show fade 10x faster, for testing

// purple, during the opening steps.  levels are perceptual brightness, 0..1.
#define SPELL_FAIL_LEVEL   0.25 // step 1: the failed spell, which flickers
#define PURPLE_DIM_LEVEL   0.25 // step 3
#define PURPLE_MID_LEVEL   0.55 // step 4
                                // step 5 is full

// fade time, in seconds, to reach each opening step.  (step 2 is a cut.)
const float OPENING_FADE_SECONDS[6] = {
  0,     // step 0: black (not used; start, or D)
  12,    // step 1: fade up to the failing spell
  0,     // step 2: black, after one last sputter
  12,    // step 3: dim purple
  12,    // step 4: brighter purple
  15,    // step 5: full purple
};

// the remote.  set for the RX480E: momentary, active-high.
const uint8_t BUTTON_PINS[4] = {6, 7, 8, 9};   // A, B, C, D
#define BUTTON_ACTIVE_LEVEL HIGH  // level a pin goes to when its button is pressed
#define BUTTON_LATCHING 0         // 1 if the receiver toggles: then any change is a press
#define DEBOUNCE_MS 50

//////////////////////////////// END USER-SET //////////////////////////////
////////////////////////////////////////////////////////////////////////////


enum ColorName { PURPLE, INDIGO, BLUE, GREEN, YELLOW, ORANGE, RED, ALL_COLORS };

struct PaletteEntry {
  const char *name;
  uint8_t r, g, b;      // full-brightness color.  tune by eye for an even-looking rainbow.
  float fade_seconds;   // how long this color takes to fade in when it arrives
};

// the full rainbow, in order.  purple's fade_seconds is unused (see OPENING_FADE_SECONDS).
const PaletteEntry PALETTE[ALL_COLORS] = {
  {"purple", 160,   0, 255,   0},
  {"indigo",  75,   0, 255,  60},
  {"blue",     0,   0, 255,  60},
  {"green",    0, 255,   0,  90},
  {"yellow", 255, 200,   0,  90},
  {"orange", 255,  80,   0, 120},
  {"red",    255,   0,   0, 120},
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

#define NUM_OPENING_STEPS 6                            // steps 0..5
#define NUM_STEPS (NUM_OPENING_STEPS + NUM_COLORS - 1) // then one step per further color
#define LAST_STEP (NUM_STEPS - 1)

Adafruit_NeoPixel pixels(NUM_PIXELS, NEOPIXEL_PIN, NEO_RGBW + NEO_KHZ800);

uint8_t active_color[NUM_COLORS];  // palette index of each group, in rainbow order

// show state.  levels are perceptual brightness per color group, 0..1.
uint8_t       g_step = 0;
float         g_level[NUM_COLORS];        // what is displayed now (before flicker)
float         g_fade_from[NUM_COLORS];
float         g_fade_to[NUM_COLORS];
unsigned long g_fade_start_ms[NUM_COLORS];     // each group fades on its own clock, so
unsigned long g_fade_duration_ms[NUM_COLORS];  // advancing never stretches an unfinished fade
bool          g_sputtering = false;
unsigned long g_sputter_start_ms = 0;


/////////////////////////////// color output ////////////////////////////////

// fill one cone.  note the fixture's GRBW channel order: Color(g, r, b, w).
void coneColor(uint8_t cone, uint8_t r, uint8_t g, uint8_t b) {
  pixels.fill(pixels.Color(g, r, b, 0), cone * NUM_PIXELS_PER_GROUP, NUM_PIXELS_PER_GROUP);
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

void render(const float *levels) {
  float scale[NUM_COLORS];
  for (uint8_t i = 0; i < NUM_COLORS; ++i) scale[i] = levelToScale(levels[i]);

  for (uint8_t cone = 0; cone < NUM_CONES; ++cone) {
    uint8_t grp = CONE_GROUP[cone];
    const PaletteEntry &p = PALETTE[active_color[grp]];
    float s = scale[grp];
    coneColor(cone, p.r * s + 0.5, p.g * s + 0.5, p.b * s + 0.5);
  }
  pixels.show();
}


/////////////////////////////// steps ////////////////////////////////////

// the steady-state levels at the end of a step
void stepTarget(uint8_t step, float *levels) {
  for (uint8_t i = 0; i < NUM_COLORS; ++i) levels[i] = 0;
  switch (step) {
    case 0: case 2: break;
    case 1: levels[0] = SPELL_FAIL_LEVEL; break;
    case 3: levels[0] = PURPLE_DIM_LEVEL; break;
    case 4: levels[0] = PURPLE_MID_LEVEL; break;
    default:  // step 5 and on: full purple, plus one more full color per step
      for (uint8_t i = 0; i <= step - 5 && i < NUM_COLORS; ++i) levels[i] = 1;
      break;
  }
}

// fade time when arriving at a step by advancing
unsigned long stepFadeMs(uint8_t step) {
  float seconds = (step < NUM_OPENING_STEPS)
                    ? OPENING_FADE_SECONDS[step]
                    : PALETTE[active_color[step - 5]].fade_seconds;
  return (unsigned long)(seconds * 1000.0 / REHEARSAL_SPEEDUP);
}

// begin fading from what's displayed now toward the steady state of `step`.
// with keep_unchanged (used by A), a group whose target isn't changing carries on
// with its current fade at its own pace; only groups that change start a new fade.
// without it (B, D), every group re-fades, so all arrive within fade_ms.
void goToStep(uint8_t step, unsigned long fade_ms, bool keep_unchanged) {
  g_step = step;
  g_sputtering = false;
  float target[NUM_COLORS];
  stepTarget(step, target);
  unsigned long now = millis();
  for (uint8_t i = 0; i < NUM_COLORS; ++i) {
    if (keep_unchanged && target[i] == g_fade_to[i]) continue;
    g_fade_from[i] = g_level[i];
    g_fade_to[i] = target[i];
    g_fade_start_ms[i] = now;
    g_fade_duration_ms[i] = fade_ms;
  }

  Serial.print(F("step ")); Serial.print(step); Serial.print(F(" of ")); Serial.print(LAST_STEP);
  Serial.print(F(", fade ")); Serial.print(fade_ms / 1000.0); Serial.print(F("s"));
  if (step > 5) { Serial.print(F(", adding ")); Serial.print(PALETTE[active_color[step - 5]].name); }
  Serial.println();
}

void updateFade(unsigned long now) {
  for (uint8_t i = 0; i < NUM_COLORS; ++i) {
    unsigned long elapsed = now - g_fade_start_ms[i];
    if (elapsed >= g_fade_duration_ms[i]) {
      g_level[i] = g_fade_to[i];
    } else {
      float t = (float)elapsed / g_fade_duration_ms[i];
      g_level[i] = g_fade_from[i] + t * (g_fade_to[i] - g_fade_from[i]);
    }
  }
}

bool fadeDone(uint8_t group, unsigned long now) {
  return now - g_fade_start_ms[group] >= g_fade_duration_ms[group];
}


/////////////////////////////// flicker & sputter ///////////////////////////

// failing light bulb: mostly steady, with irregular bursts of brief dips,
// some of them dropping all the way out.  returns a multiplier on the level.
float flickerFactor(unsigned long now) {
  static float factor = 1;
  static unsigned long next_change = 0;
  static uint8_t burst_left = 0;
  static bool in_dip = false;

  if ((long)(now - next_change) < 0) return factor;

  if (in_dip) {  // come back up
    in_dip = false;
    factor = random(85, 101) / 100.0;
    next_change = now + (burst_left ? random(30, 160) : random(400, 3500));
  } else {       // dip
    if (burst_left == 0) burst_left = random(1, 7);
    --burst_left;
    in_dip = true;
    factor = (random(10) < 3) ? 0 : random(5, 60) / 100.0;
    next_change = now + random(20, 130);
  }
  return factor;
}

// one last sputter after A in step 1: a few rapid flares and dropouts, then cut.
#define SPUTTER_MS 700
float sputterFactor(unsigned long now) {
  static float factor = 1;
  static unsigned long next_change = 0;
  static bool on = true;

  if ((long)(now - next_change) >= 0) {
    on = !on;
    factor = on ? random(100, 180) / 100.0 : random(0, 20) / 100.0;  // flare above the dim level
    next_change = now + random(30, 110);
  }
  return factor;
}


/////////////////////////////// buttons ////////////////////////////////////

// returns a bitmask of buttons pressed since last call (bit 0 = A ... bit 3 = D)
uint8_t pollButtons(unsigned long now) {
  static uint8_t raw[4], stable[4];
  static unsigned long changed_ms[4];
  static bool initialized = false;
  uint8_t pressed = 0;

  for (uint8_t i = 0; i < 4; ++i) {
    uint8_t level = digitalRead(BUTTON_PINS[i]);
    if (!initialized) { raw[i] = stable[i] = level; changed_ms[i] = now; continue; }

    if (level != raw[i]) { raw[i] = level; changed_ms[i] = now; }
    if (raw[i] != stable[i] && now - changed_ms[i] >= DEBOUNCE_MS) {
      stable[i] = raw[i];
      if (BUTTON_LATCHING || stable[i] == BUTTON_ACTIVE_LEVEL) pressed |= (1 << i);
    }
  }
  initialized = true;
  return pressed;
}

void handleButtons(uint8_t pressed) {
  if (pressed & 0b0001) {  // A: advance
    Serial.println(F("A"));
    if (g_step == 1) {
      // the spell fails: one last sputter, then a cut to black (step 2)
      g_step = 2;
      g_sputtering = true;
      g_sputter_start_ms = millis();
      Serial.println(F("step 2: sputter, then black"));
    } else if (g_step < LAST_STEP) {
      goToStep(g_step + 1, stepFadeMs(g_step + 1), true);
    }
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

  for (uint8_t i = 0; i < NUM_COLORS; ++i) g_level[i] = g_fade_from[i] = g_fade_to[i] = 0;

  pixels.begin();
  pixels.setBrightness(255);
  render(g_level);

  Serial.print(F("rainbow: ")); Serial.print(NUM_COLORS); Serial.print(F(" colors:"));
  for (uint8_t i = 0; i < NUM_COLORS; ++i) { Serial.print(' '); Serial.print(PALETTE[active_color[i]].name); }
  Serial.print(F(".  steps 0..")); Serial.println(LAST_STEP);
}

void loop() {
  unsigned long now = millis();
  handleButtons(pollButtons(now));

  float shown[NUM_COLORS];

  if (g_sputtering) {
    if (now - g_sputter_start_ms >= SPUTTER_MS) {
      // cut to black
      g_sputtering = false;
      for (uint8_t i = 0; i < NUM_COLORS; ++i) g_level[i] = g_fade_from[i] = g_fade_to[i] = 0;
      for (uint8_t i = 0; i < NUM_COLORS; ++i) g_fade_duration_ms[i] = 0;
      for (uint8_t i = 0; i < NUM_COLORS; ++i) shown[i] = 0;
    } else {
      for (uint8_t i = 0; i < NUM_COLORS; ++i) shown[i] = g_level[i];
      shown[0] = SPELL_FAIL_LEVEL * sputterFactor(now);
    }
  } else {
    updateFade(now);
    for (uint8_t i = 0; i < NUM_COLORS; ++i) shown[i] = g_level[i];
    if (g_step == 1 && fadeDone(0, now)) shown[0] *= flickerFactor(now);
  }

  render(shown);
}
