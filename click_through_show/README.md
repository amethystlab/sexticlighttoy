# click_through_show

A cue-by-cue light show for **fixture 2**, run by an operator with a 4-button RF remote.

The story: a spell is cast. Purple comes up in stages, then the rainbow builds one color at a time until every cone is lit, and then the rainbow starts to move, the cones break off on their own, and at last they flash and blink as they change colors.

## Hardware

- Fixture 2 (20 cones × 7 RGBW NeoPixels on pin 12), Arduino Pro Mini 5V/16MHz.
- RX480E 4-channel RF receiver, outputs on D6–D9 (buttons A–D). Momentary, active-high.
- The wired I2C controller is not used.

## Buttons

| button | action |
|---|---|
| A | advance to the next step (does nothing on the last) |
| B | go back: 1 s fade to the steady state of the previous step |
| C | nothing, for now |
| D | return to start: 1 s fade to black |

## Steps

| step | what you see |
|---|---|
| 0 | black |
| 1–3 | purple: dim, brighter, full |
| 4–9 | one more color group fades in per press, until the rainbow is complete |
| 10 | the rainbow moves: every cone crossfades through the colors in order, so the rainbow flows out from the purple edge. B glides back to the still rainbow. |
| 11 | the party: every cone cycles through the colors on its own, each at its own speed, picking a new random speed every few seconds. The cones start from where they are and drift apart. B brings them back into step with the moving rainbow. |
| 12 | the flash: the cones keep cycling on their own, but each color change is a sharp cut with a blink, either a moment of black or a white flash (on the white LEDs) that fades into the new color. A few random blinks come in between. The cones cycle more slowly here than in the party, so the blinks don't crowd each other. The crossfades sharpen into cuts over a second; B softens them back into the party. |

Pressing A mid-fade doesn't stretch the unfinished fade: each color group fades on its own clock.

Fades skip the invisible stretch near black: a fade up starts at the dimmest level that actually lights (so a press shows at once), and a fade down ends there and then drops to black.

## Tuning

Everything is in the `USER-SET` block at the top of `click_through_show.ino`:

- `NUM_COLORS`: 7, or 6 to drop `DROPPED_COLOR` (indigo by default).
- Palette RGB values (tune by eye for an even-looking rainbow) and each color's fade-in seconds.
- `OPENING_FADE_SECONDS` and the purple levels for steps 1–3.
- `MIN_LIT_PWM`: the dimmest visible output (PWM on a color's brightest channel) that fades start from. Raise it if the first lit level is too faint to notice.
- `USE_GAMMA` / `GAMMA`, `BACK_FADE_SECONDS`, `HOME_FADE_SECONDS`.
- `MOTION_SECONDS_PER_COLOR` (how long a cone takes to move on to the next color) and `MOTION_RAMP_SECONDS` (how long the motion takes to come up to speed).
- `MOTION_BLEND_GAMMA`: the shape of each crossfade in the moving rainbow. 1.0 mixes straight in light; above 1 the midpoints between colors dim, below 1 they brighten (below about 0.7, a fading channel snaps off near black). `USE_GAMMA` has no effect on the moving rainbow, since every color is at full level there.
- `PARTY_MIN_SECONDS_PER_COLOR` / `PARTY_MAX_SECONDS_PER_COLOR` (the range each cone's speed is picked from) and `PARTY_RESPEED_SECONDS` (about how often each cone picks a new one).
- `FLASH_MIN_SECONDS_PER_COLOR` / `FLASH_MAX_SECONDS_PER_COLOR`: the flash's own speed range (it picks new speeds as often as the party), `FLASH_IN_SECONDS` (how long the crossfades take to sharpen into cuts), `FLASH_BLINK_MS` (a black blink), `FLASH_WHITE_MS` (how long a white flash takes to fade), `FLASH_WHITE_PERCENT` (share of blinks that are white) and `FLASH_EXTRA_BLINKS_PER_SECOND` (random blinks per cone between color changes; 0 for none).
- `REHEARSAL_SPEEDUP`: set to e.g. 10 to run every show fade 10× faster for testing.
- `RELEASE_MS`: a press counts the moment a receiver output goes active; the button only counts as released after the output has stayed off this long, so a flickering RF signal doesn't drop or double presses. `BUTTON_LOG` prints every raw pin change, to see the flicker.
- `TIMING_LOG`: prints the show clock every 500 frames, to check it against a real clock.
- `STACK_LOG`: prints the least free stack seen whenever it drops. RAM is tight: the LED buffer takes 560 bytes at run time, which the compiler's RAM figure doesn't count. Keep at least ~100 bytes free.
- `SERIAL_BUTTONS`: the letters a–d sent over serial (115200 baud) press A–D, to test without the remote.

## Timing

`millis()` can't be trusted here: sending 140 RGBW pixels keeps interrupts off for about 5.6 ms a frame, and timer0 loses its overflows, so `millis()` ran about 2.5× slow. The show keeps time with timer1 instead (`showMillis()`), which counts in hardware regardless. So timer1 is taken, and pins 9 and 10 can't do PWM.

## Power

At full brightness the whole rainbow draws several amps. A computer's USB port gives about 0.5 A, so on USB power the Arduino browns out (the LEDs flicker, then it restarts at step 0 or freezes) once enough colors are near full. The colors fade in over 60 s each, so the first time everything is at full brightness is often a B press, which re-fades every group over `BACK_FADE_SECONDS`. Run the show from a proper LED supply.

## Cone groups

The cones are the vertices of a dodecahedron. Purple starts on the edge {0,1}; the rainbow flows across to the antipodal edge {16,17}, ending in red. Each group is connected, each new color touches the previous one, and the dark cones stay connected. 7 colors split the cones 2+3+3+3+3+3+3; 6 colors split them 3+3+3+3+4+4.

The `CONE_GROUP` tables are generated by `partition.py` from fixture 2's connection graph (`python3 partition.py`). Regenerate rather than hand-edit.
