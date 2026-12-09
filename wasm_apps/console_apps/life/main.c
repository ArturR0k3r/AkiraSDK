/*
 * Copyright (c) 2026 PenEngineering S.R.L
 * SPDX-License-Identifier: Apache-2.0
 *
 * @file main.c
 * @brief akira.life — Conway's Game of Life
 *
 * The grid fills the display in 8x8 px cells (40x27 on a 320x240 panel)
 * and wraps around at the edges (toroidal), so a glider leaving one side
 * comes back on the other. The next generation is computed into a second
 * byte grid; only the cells that changed are redrawn and copied back.
 *
 * Starts paused with a glider in the top-left corner.
 *
 * Controls (paused):
 *   D-pad   move the cursor (hold to repeat)
 *   Y       toggle the cell under the cursor
 *   X       clear the grid and reset the generation counter
 *   A       run
 * Controls (running):
 *   A       pause
 * Always:
 *   B       exit to launcher
 *
 * While running, a generation in which no cell changes (still life or
 * empty grid) pauses automatically.
 */

#include "akira_api.h"

/* ── Display dimensions (set at startup via display_get_size) ─────────── */
static int32_t SCR_W = 320;
static int32_t SCR_H = 240;

/* ── Colors (RGB565) ──────────────────────────────────────────────────── */
#define COL_BG 0x0000
#define COL_CELL 0x07E0
#define COL_CURSOR 0xFFE0
#define COL_ACCENT 0x07FF
#define COL_WHITE 0xFFFF
#define COL_DIM 0x7BEF

/* ── Layout ───────────────────────────────────────────────────────────── */
#define CELL 8       /* px per cell                                     */
#define BAR_H 24     /* status bar: two 12 px lines of the 7x10 font    */
#define MAX_COLS 64  /* grid limits, enough for a 512x536 panel         */
#define MAX_ROWS 64

/* ── Timing (main loop ticks of 20 ms) ────────────────────────────────── */
#define TICK_US 20000
#define GEN_TICKS 5      /* one generation every 100 ms                 */
#define REPEAT_DELAY 15  /* D-pad auto-repeat starts after 300 ms ...   */
#define REPEAT_EVERY 4   /* ... then moves every 80 ms                  */

#define DPAD_MASK (AKIRA_BTN_UP | AKIRA_BTN_DOWN | AKIRA_BTN_LEFT | AKIRA_BTN_RIGHT)

/* ── State ────────────────────────────────────────────────────────────── */
static uint8_t cells[MAX_ROWS * MAX_COLS]; /* current generation */
static uint8_t next[MAX_ROWS * MAX_COLS];  /* next generation (scratch) */

static int cols, rows;  /* grid size in cells */
static int ox;          /* x offset that centers the grid */
static int cur_x, cur_y;
static int running;
static uint32_t generation;
static uint32_t population;

/* ── Life rules (pure, no display access) ─────────────────────────────── */

/**
 * @brief Compute one generation with wrap-around edges.
 *
 * A live cell survives with 2 or 3 live neighbours, a dead cell becomes
 * alive with exactly 3. Grids are row-major, one byte per cell (0 or 1).
 *
 * @return population of the new generation
 */
static uint32_t life_step(const uint8_t *src, uint8_t *dst, int w, int h)
{
    uint32_t pop = 0;

    for (int y = 0; y < h; y++)
    {
        const uint8_t *up = src + ((y + h - 1) % h) * w;
        const uint8_t *row = src + y * w;
        const uint8_t *down = src + ((y + 1) % h) * w;

        for (int x = 0; x < w; x++)
        {
            int l = (x + w - 1) % w;
            int r = (x + 1) % w;
            int n = up[l] + up[x] + up[r] + row[l] + row[r] +
                    down[l] + down[x] + down[r];
            uint8_t alive = (n == 3 || (n == 2 && row[x])) ? 1 : 0;

            dst[y * w + x] = alive;
            pop += alive;
        }
    }
    return pop;
}

/* ── Helpers (no libc) ────────────────────────────────────────────────── */
static char *fmt_u32(char *out, uint32_t value)
{
    char digits[10];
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

static char *fmt_str(char *out, const char *s)
{
    while (*s)
        *out++ = *s++;
    return out;
}

/* ── Render ───────────────────────────────────────────────────────────── */
static void draw_cell(int x, int y)
{
    int px = ox + x * CELL;
    int py = y * CELL;

    display_rect(px, py, CELL, CELL, COL_BG);
    if (cells[y * cols + x])
        display_rect(px + 1, py + 1, CELL - 2, CELL - 2, COL_CELL);
    if (!running && x == cur_x && y == cur_y)
        display_rect_outline(px, py, CELL, CELL, COL_CURSOR);
}

static void draw_status(void)
{
    char line[48];
    char *p = line;
    int top = rows * CELL;

    display_rect(0, top + 1, SCR_W, SCR_H - top - 1, COL_BG);

    p = fmt_str(p, running ? "RUN   GEN " : "PAUSE GEN ");
    p = fmt_u32(p, generation);
    p = fmt_str(p, "  POP ");
    p = fmt_u32(p, population);
    *p = '\0';
    display_text(4, top + 3, line, running ? COL_ACCENT : COL_WHITE);

    display_text(4, top + 14,
                 running ? "A:PAUSE  B:EXIT"
                         : "A:RUN  Y:CELL  X:CLEAR  B:EXIT",
                 COL_DIM);
}

static void draw_all(void)
{
    display_clear(COL_BG);
    for (int y = 0; y < rows; y++)
        for (int x = 0; x < cols; x++)
            if (cells[y * cols + x] || (!running && x == cur_x && y == cur_y))
                draw_cell(x, y);
    display_rect(0, rows * CELL, SCR_W, 1, COL_DIM);
    draw_status();
    display_flush();
}

/* ── Actions ──────────────────────────────────────────────────────────── */

/** @return 1 if any cell changed */
static int advance(void)
{
    int changed = 0;

    population = life_step(cells, next, cols, rows);
    for (int y = 0; y < rows; y++)
    {
        for (int x = 0; x < cols; x++)
        {
            int i = y * cols + x;
            if (cells[i] != next[i])
            {
                cells[i] = next[i]; /* draw_cell() reads cells[] */
                draw_cell(x, y);
                changed = 1;
            }
        }
    }
    generation++;
    return changed;
}

static void move_cursor(uint32_t dir)
{
    int old_x = cur_x, old_y = cur_y;

    if (dir & AKIRA_BTN_LEFT)
        cur_x = (cur_x + cols - 1) % cols;
    if (dir & AKIRA_BTN_RIGHT)
        cur_x = (cur_x + 1) % cols;
    if (dir & AKIRA_BTN_UP)
        cur_y = (cur_y + rows - 1) % rows;
    if (dir & AKIRA_BTN_DOWN)
        cur_y = (cur_y + 1) % rows;

    draw_cell(old_x, old_y);
    draw_cell(cur_x, cur_y);
    display_flush();
}

/* no_builtin: keep clang from turning the loop into an imported memset(),
 * which an app built with -nostdlib cannot rely on. */
__attribute__((no_builtin("memset"))) static void clear_grid(void)
{
    for (int i = 0; i < rows * cols; i++)
        cells[i] = 0;
    generation = 0;
    population = 0;
}

static void seed_glider(void)
{
    /* .X.
     * ..X
     * XXX  — travels down and to the right */
    static const uint8_t pts[5][2] = {{1, 0}, {2, 1}, {0, 2}, {1, 2}, {2, 2}};
    for (int i = 0; i < 5; i++)
        cells[(1 + pts[i][1]) * cols + 1 + pts[i][0]] = 1;
    population = 5;
}

/* ── Entry point ──────────────────────────────────────────────────────── */
int main(void)
{
    display_get_size(&SCR_W, &SCR_H);

    cols = SCR_W / CELL;
    rows = (SCR_H - BAR_H) / CELL;
    if (cols > MAX_COLS)
        cols = MAX_COLS;
    if (rows > MAX_ROWS)
        rows = MAX_ROWS;
    if (cols < 4)
        cols = 4;
    if (rows < 4)
        rows = 4;
    ox = (SCR_W - cols * CELL) / 2;
    cur_x = cols / 2;
    cur_y = rows / 2;

    clear_grid();
    seed_glider();
    draw_all();

    uint32_t prev = (uint32_t)input_get_buttons();
    uint32_t last_dir = 0;
    int hold_ticks = 0;
    int gen_ticks = 0;

    while (1)
    {
        uint32_t held = (uint32_t)input_get_buttons();
        uint32_t pressed = held & ~prev;
        prev = held;

        /* B — back to the launcher */
        if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_B))
        {
            app_switch("supervisor");
            return 0;
        }

        /* A — run / pause */
        if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_A))
        {
            running = !running;
            gen_ticks = 0;
            draw_cell(cur_x, cur_y); /* show or hide the cursor */
            draw_status();
            display_flush();
        }

        if (running)
        {
            if (++gen_ticks >= GEN_TICKS)
            {
                gen_ticks = 0;
                if (!advance())
                {
                    running = 0; /* nothing changes any more */
                    draw_cell(cur_x, cur_y);
                }
                draw_status();
                display_flush();
            }
        }
        else
        {
            /* D-pad — move the cursor, with auto-repeat while held */
            uint32_t dir = held & DPAD_MASK;
            if (dir != last_dir)
            {
                last_dir = dir;
                hold_ticks = 0;
                if (dir & pressed)
                    move_cursor(dir & pressed);
            }
            else if (dir && ++hold_ticks >= REPEAT_DELAY &&
                     (hold_ticks - REPEAT_DELAY) % REPEAT_EVERY == 0)
            {
                move_cursor(dir);
            }

            /* Y — toggle the cell under the cursor */
            if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_Y))
            {
                uint8_t *c = &cells[cur_y * cols + cur_x];
                *c = !*c;
                if (*c)
                    population++;
                else
                    population--;
                draw_cell(cur_x, cur_y);
                draw_status();
                display_flush();
            }

            /* X — clear everything */
            if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_X))
            {
                clear_grid();
                draw_all();
            }
        }

        delay(TICK_US);
    }

    return 0;
}
