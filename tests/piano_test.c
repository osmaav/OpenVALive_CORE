/* Test: the two piano sounds behave like a piano (PIANO: upright, GRAND: grand).
 *
 * A piano is not judged by its waveform but by how it moves: a strike (fast attack), a body that dies away while
 * the key is held (no sustain), a spectrum that loses its upper partials first (the strike's brightness goes), a
 * damper that stops the note at release, and more level and brightness on harder keys. This test renders the two
 * presets and measures exactly that, so a change to the engine or to the tables cannot quietly make them a pad.
 *
 *   piano_test        one line per measurement, then a summary; exit 1 if a piano stopped being one
 */
#include <stdio.h>
#include <math.h>
#include "../core/api/ols_synth.h"

#define SR 44100.0f
#define FRAMES (5 * 44100)

static int16_t delay_ram[48000];
static ols_synth_t s;
static float mono[FRAMES];
static float l[256], r[256];

/* Renders one note: `hold` seconds held, then released, for `seconds` in all. */
static void render_note(va_preset_t preset, int note, int velocity, float hold, int frames)
{
    int done = 0, off_at = (int)(hold * SR);
    ols_synth_init(&s, SR, delay_ram, 48000);
    ols_synth_load_preset(&s, preset);
    ols_synth_note_on(&s, (uint8_t)note, (uint8_t)velocity);
    while (done < frames) {
        if (done <= off_at && off_at < done + 256) {
            ols_synth_note_off(&s, (uint8_t)note);   /* the exact sample does not matter here */
        }
        ols_synth_render_f32(&s, l, r, 256);
        for (int i = 0; i < 256; i++) {
            mono[done + i] = 0.5f * (l[i] + r[i]);
        }
        done += 256;
    }
}

/* RMS of a window, in seconds. */
static float rms_at(float from, float to)
{
    int a = (int)(from * SR), b = (int)(to * SR);
    float sum = 0.0f;
    for (int i = a; i < b && i < FRAMES; i++) {
        sum += mono[i] * mono[i];
    }
    return sqrtf(sum / (float)(b - a));
}

/* Energy at one frequency (Goertzel) over a window, on a Hann-windowed copy. */
static float tone_energy(float from, float to, float freq)
{
    int a = (int)(from * SR), n = (int)((to - from) * SR);
    float w = 2.0f * 3.14159265f * freq / SR;
    float coeff = 2.0f * cosf(w);
    float s1 = 0.0f, s2 = 0.0f;
    for (int i = 0; i < n && a + i < FRAMES; i++) {
        float hann = 0.5f - 0.5f * cosf(2.0f * 3.14159265f * (float)i / (float)n);
        float s0 = mono[a + i] * hann + coeff * s1 - s2;
        s2 = s1;
        s1 = s0;
    }
    return s1 * s1 + s2 * s2 - coeff * s1 * s2;
}

/* How much of the sound sits in partials `first`..`last` of f0, over the fundamental. */
static float brightness_h(float from, float to, float f0, int first, int last)
{
    float low = tone_energy(from, to, f0);
    float high = 0.0f;
    for (int h = first; h <= last; h++) {
        high += tone_energy(from, to, f0 * (float)h);
    }
    return sqrtf(high / (low + 1e-20f));
}

/* The partials a struck string has and a slow pad has not: 2nd..8th over the fundamental. */
static float brightness(float from, float to, float f0)
{
    return brightness_h(from, to, f0, 2, 8);
}

static int nan_or_huge(void)
{
    for (int i = 0; i < FRAMES; i++) {
        float a = fabsf(mono[i]);
        if (!(a == a) || a > 4.0f) {
            return 1;
        }
    }
    return 0;
}

/* Time from the note to half the peak (5 ms windows): the strike. */
static float attack_seconds(void)
{
    float peak = 0.0f;
    for (int i = 0; i + 220 < FRAMES; i += 220) {
        float v = rms_at((float)i / SR, (float)(i + 220) / SR);
        peak = v > peak ? v : peak;
    }
    for (int i = 0; i + 220 < FRAMES; i += 220) {
        if (rms_at((float)i / SR, (float)(i + 220) / SR) >= 0.5f * peak) {
            return (float)i / SR;
        }
    }
    return 99.0f;
}

static int check(const char *what, int ok, const char *detail)
{
    printf("  %-44s %s   %s\n", what, ok ? "ok  " : "FAIL", detail);
    return ok;
}

/* The measurements every piano shares (the values are printed so a tuning change is visible). */
static int piano_common(const char *name, va_preset_t preset, float *late_level)
{
    int ok = 1;
    const float f0 = 261.63f;                  /* C4 */
    char line[128];

    render_note(preset, 60, 100, 4.0f, FRAMES);
    float early = rms_at(0.01f, 0.11f);
    float mid = rms_at(0.9f, 1.0f);
    float late = rms_at(1.9f, 2.0f);
    float bright_early = brightness(0.01f, 0.11f, f0);
    float bright_late = brightness(1.3f, 1.4f, f0);
    float attack = attack_seconds();
    float before = rms_at(3.9f, 4.0f);
    float after = rms_at(4.12f, 4.22f);
    *late_level = late;

    ok &= check("no NaN, no blow-up", !nan_or_huge(), "");
    sprintf(line, "%.1f ms", attack * 1000.0f);
    ok &= check("strike: half the peak within 100 ms", attack < 0.1f, line);
    sprintf(line, "%.0f%% at 1 s, %.0f%% at 2 s", 100.0f * mid / early, 100.0f * late / early);
    ok &= check("the body dies while the key is held", mid < 0.6f * early && late < 0.3f * early, line);
    sprintf(line, "%.2f -> %.2f", bright_early, bright_late);
    ok &= check("the upper partials die first", bright_late < 0.6f * bright_early, line);
    sprintf(line, "%.1f%% of the level before it", 100.0f * after / before);
    ok &= check("the damper stops the note at release", after < 0.05f * before, line);

    /* velocity: louder and brighter when hit harder (measured once the strike's brightness has died down, where
     * the filter the key opens is what decides the tone) */
    render_note(preset, 60, 30, 0.3f, (int)(SR * 0.3f));
    float soft = rms_at(0.01f, 0.11f);
    float soft_bright = brightness_h(0.1f, 0.3f, f0, 4, 10);
    render_note(preset, 60, 127, 0.3f, (int)(SR * 0.3f));
    float hard = rms_at(0.01f, 0.11f);
    float hard_bright = brightness_h(0.1f, 0.3f, f0, 4, 10);
    sprintf(line, "%s: level x%.2f, brightness x%.2f", name, hard / soft, hard_bright / soft_bright);
    ok &= check("a hard key is louder and brighter", hard > 1.2f * soft && hard_bright > 1.15f * soft_bright, line);
    return ok;
}

int main(void)
{
    int ok = 1;
    float piano_late = 0.0f, grand_late = 0.0f;

    printf("PIANO (upright)\n");
    ok &= piano_common("PIANO", VA_PRESET_PIANO, &piano_late);

    printf("GRAND\n");
    ok &= piano_common("GRAND", VA_PRESET_GRAND, &grand_late);

    char line[128];
    sprintf(line, "grand %.3f, upright %.3f", grand_late, piano_late);
    ok &= check("the grand rings longer than the upright", grand_late > 1.5f * piano_late, line);

    printf("pianos: %s\n", ok ? "both play like a piano" : "FAILED");
    return ok ? 0 : 1;
}
