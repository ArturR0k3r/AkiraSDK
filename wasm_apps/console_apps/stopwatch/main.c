/*
 * Copyright (c) 2026 PenEngineering S.R.L
 * SPDX-License-Identifier: Apache-2.0
 *
 * @file main.c
 * @brief Stopwatch with three laps and a display-only countdown timer.
 *
 * Controls:
 *   LEFT / RIGHT   stopwatch / countdown (both retain their state)
 *   A              start / pause
 *   Y              record a stopwatch lap (cumulative elapsed time)
 *   X              reset stopwatch when paused / reset countdown
 *   UP / DOWN      change countdown minutes when stopped (1..99)
 *   B              exit to launcher
 */

#include "akira_api.h"

/* ── Display dimensions and colors ───────────────────────────────────── */
static int32_t SCR_W = 320;
static int32_t SCR_H = 240;

#define COL_BG 0x0000
#define COL_ACCENT 0x07FF
#define COL_WHITE 0xFFFF
#define COL_DIM 0x7BEF
#define MARGIN 16

/* ── State ───────────────────────────────────────────────────────────── */
struct clock_state
{
    int handle;
    int running;
    uint64_t accumulated;
    uint64_t elapsed;
};

static struct clock_state clocks[2] = {{-1, 0, 0, 0}, {-1, 0, 0, 0}};
static uint64_t laps[3];
static int lap_count;
static int mode;
static int minutes = 1;
static int done;
static int flashing;
static const char *error_line;

/* ── Helpers (no libc) ───────────────────────────────────────────────── */
static int checked(int result, const char *message)
{
    if (result < 0)
    {
        if (!error_line)
            error_line = message;
        return 0;
    }
    return 1;
}

static char *fmt_number(char *out, uint64_t value)
{
    char digits[20];
    int n = 0;
    do
    {
        digits[n++] = '0' + (char)(value % 10);
        value /= 10;
    } while (value);
    while (n)
        *out++ = digits[--n];
    return out;
}

static char *fmt_pair(char *out, uint32_t value)
{
    *out++ = '0' + (char)(value / 10);
    *out++ = '0' + (char)(value % 10);
    return out;
}

static void fmt_time(char *out, uint64_t ms, int countdown)
{
    uint64_t seconds = ms / 1000;
    if (countdown)
        seconds = (ms + 999) / 1000; /* Do not show zero before expiry. */
    if (!countdown && seconds >= 3600)
    {
        out = fmt_number(out, seconds / 3600);
        *out++ = ':';
        out = fmt_pair(out, (uint32_t)(seconds / 60 % 60));
    }
    else
        out = fmt_pair(out, (uint32_t)(seconds / 60));
    *out++ = ':';
    out = fmt_pair(out, (uint32_t)(seconds % 60));
    if (!countdown && seconds < 3600)
    {
        *out++ = '.';
        out = fmt_pair(out, (uint32_t)(ms / 10 % 100));
    }
    *out = '\0';
}

static int sample_clock(struct clock_state *clock)
{
    if (clock->running)
    {
        int elapsed = timer_elapsed(clock->handle);
        if (!checked(elapsed, "timer_elapsed failed"))
            return 0;
        clock->elapsed = clock->accumulated + (uint32_t)elapsed;
    }
    return 1;
}

static int pause_clock(struct clock_state *clock)
{
    if (clock->running)
    {
        /* Read before stopping: some runtimes (e.g. the browser simulator)
         * clear a timer on stop, so timer_elapsed() would return 0. */
        if (!sample_clock(clock) ||
            !checked(timer_stop(clock->handle), "timer_stop failed"))
            return 0;
        clock->accumulated = clock->elapsed;
        clock->running = 0;
    }
    return 1;
}

static int toggle_clock(struct clock_state *clock)
{
    if (clock->running)
        return pause_clock(clock);
    if (!checked(timer_start(clock->handle), "timer_start failed"))
        return 0;
    clock->running = 1;
    return 1;
}

static int reset_countdown(void)
{
    if (!pause_clock(&clocks[1]))
        return 0;
    if (flashing && !checked(timer_stop(clocks[1].handle), "timer_stop failed"))
        return 0;
    clocks[1].accumulated = 0;
    clocks[1].elapsed = 0;
    done = 0;
    flashing = 0;
    return 1;
}

/* ── Render ──────────────────────────────────────────────────────────── */
static void render(uint64_t shown_ms, int inverted)
{
    char text[40];
    display_clear(COL_BG);
    display_text(MARGIN, 8, mode ? "COUNTDOWN" : "STOPWATCH", COL_ACCENT);
    display_rect(MARGIN, 22, SCR_W - 2 * MARGIN, 1, COL_DIM);
    fmt_time(text, shown_ms, mode);
    display_text_large(MARGIN, 38, text, COL_WHITE);
    display_text(MARGIN, 62, clocks[mode].running ? "RUNNING" : "PAUSED", COL_DIM);

    if (mode)
    {
        if (done)
        {
            display_rect(MARGIN, 86, 77, 12, inverted ? COL_WHITE : COL_BG);
            display_text(MARGIN, 87, "TIME'S UP", inverted ? COL_BG : COL_WHITE);
        }
        else
        {
            char *end = fmt_number(text, (uint32_t)minutes);
            *end = '\0';
            display_text(MARGIN, 90, "MINUTES:", COL_DIM);
            display_text(MARGIN + 70, 90, text, COL_WHITE);
        }
        display_text(MARGIN, SCR_H - 42, "UP/DOWN:MIN   X:RESET", COL_DIM);
    }
    else
    {
        display_text(MARGIN, 86, "LAST LAPS (TOTAL)", COL_DIM);
        for (int i = 0; i < lap_count; i++)
        {
            text[0] = '1' + (char)i;
            text[1] = ':';
            text[2] = ' ';
            fmt_time(text + 3, laps[i], 0);
            display_text(MARGIN, 102 + i * 14, text, COL_WHITE);
        }
        display_text(MARGIN, SCR_H - 42, "Y:LAP   X:RESET (PAUSED)", COL_DIM);
    }
    display_text(MARGIN, SCR_H - 28, "LEFT/RIGHT:MODE", COL_DIM);
    display_text(MARGIN, SCR_H - 14, "A:START/PAUSE   B:EXIT", COL_DIM);
    display_flush();
}

/* ── Entry point ─────────────────────────────────────────────────────── */
int main(void)
{
    display_get_size(&SCR_W, &SCR_H);
    for (int i = 0; i < 2; i++)
    {
        clocks[i].handle = timer_create();
        if (!checked(clocks[i].handle, "timer_create failed"))
            break;
    }

    uint32_t prev = (uint32_t)input_get_buttons();
    uint64_t previous_value = 0;
    int previous_inverted = -1;
    int dirty = 1;

    while (!error_line)
    {
        uint32_t held = (uint32_t)input_get_buttons();
        uint32_t pressed = held & ~prev;
        prev = held;
        if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_B))
            break;

        if (!sample_clock(&clocks[0]) || !sample_clock(&clocks[1]))
            break;

        int new_mode = mode;
        if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_LEFT))
            new_mode = 0;
        else if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_RIGHT))
            new_mode = 1;
        if (new_mode != mode)
        {
            mode = new_mode;
            dirty = 1;
        }

        if (mode && !clocks[1].running &&
            (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_UP) ||
             AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_DOWN)))
        {
            int next = minutes + (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_UP) ? 1 : -1);
            if (next >= 1 && next <= 99)
            {
                if (!reset_countdown())
                    break;
                minutes = next;
                dirty = 1;
            }
        }

        if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_X))
        {
            if (mode)
            {
                if (!reset_countdown())
                    break;
                dirty = 1;
            }
            else if (!clocks[0].running)
            {
                clocks[0].accumulated = 0;
                clocks[0].elapsed = 0;
                lap_count = 0;
                dirty = 1;
            }
        }
        else if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_A))
        {
            if (mode && done && !reset_countdown())
                break;
            if (!toggle_clock(&clocks[mode]))
                break;
            dirty = 1;
        }

        if (!mode && AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_Y))
        {
            if (lap_count == 3)
            {
                laps[0] = laps[1];
                laps[1] = laps[2];
                lap_count--;
            }
            laps[lap_count++] = clocks[0].elapsed;
            dirty = 1;
        }

        uint64_t duration = (uint32_t)minutes * 60000U;
        /* Check after input too: pausing can cross the expiry boundary. */
        if (!done && clocks[1].elapsed >= duration)
        {
            if (!pause_clock(&clocks[1]))
                break;
            clocks[1].elapsed = duration;
            clocks[1].accumulated = duration;
            done = 1;
            /* Reuse the stopped countdown handle for the three-second flash. */
            if (!checked(timer_start(clocks[1].handle), "timer_start failed"))
                break;
            flashing = 1;
            dirty = 1;
        }

        int inverted = 0;
        if (flashing)
        {
            int age = timer_elapsed(clocks[1].handle);
            if (!checked(age, "timer_elapsed failed"))
                break;
            if (age >= 3000)
            {
                if (!checked(timer_stop(clocks[1].handle), "timer_stop failed"))
                    break;
                flashing = 0;
            }
            else if (mode)
                inverted = (age / 250) % 2 == 0;
        }

        uint64_t shown = mode ? duration - clocks[1].elapsed : clocks[0].elapsed;
        uint64_t value = mode ? (shown + 999) / 1000 :
                         (shown >= 3600000 ? shown / 1000 : shown / 10);
        if (dirty || value != previous_value || inverted != previous_inverted)
        {
            render(shown, inverted);
            previous_value = value;
            previous_inverted = inverted;
            dirty = 0;
        }
        delay(20000);
    }

    /* Free every allocated handle, including after a partial startup failure. */
    for (int i = 0; i < 2; i++)
    {
        if (clocks[i].handle >= 0)
            checked(timer_free(clocks[i].handle), "timer_free failed");
    }
    if (error_line)
    {
        display_clear(COL_BG);
        display_text(MARGIN, 38, error_line, COL_WHITE);
        display_flush();
        delay(2000000);
    }
    app_switch("supervisor");
    return error_line ? 1 : 0;
}
