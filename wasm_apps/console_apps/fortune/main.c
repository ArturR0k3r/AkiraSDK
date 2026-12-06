/*
 * Copyright (c) 2026 PenEngineering S.R.L
 * SPDX-License-Identifier: Apache-2.0
 *
 * @file main.c
 * @brief akira.fortune — random quote from an embedded list
 *
 * Picks a quote with the hardware RNG (crypto_random) and word-wraps it on
 * screen. Rejection sampling keeps the pick uniform, and the same quote is
 * never shown twice in a row.
 *
 * Controls:
 *   Y / A   another quote
 *   B       exit to launcher
 */

#include "akira_api.h"

/* ── Display dimensions (set at startup via display_get_size) ─────────── */
static int32_t SCR_W = 320;
static int32_t SCR_H = 240;

/* ── Colors (RGB565) ──────────────────────────────────────────────────── */
#define COL_BG 0x0000
#define COL_ACCENT 0x07FF
#define COL_WHITE 0xFFFF
#define COL_GRAY 0x7BEF
#define COL_DIM 0x39E7

/* ── Small-font metrics: 7x10 px per glyph ────────────────────────────── */
#define CHAR_W 7
#define LINE_H 12
#define MARGIN 16
#define MAX_LINES 12
#define LINE_BUF 48

/* ── Quote list ───────────────────────────────────────────────────────── */
struct quote
{
    const char *text;
    const char *author;
};

static const struct quote quotes[] = {
    {"The only way to do great work is to love what you do.", "Steve Jobs"},
    {"Simplicity is the ultimate sophistication.", "Leonardo da Vinci"},
    {"Talk is cheap. Show me the code.", "Linus Torvalds"},
    {"Premature optimization is the root of all evil.", "Donald Knuth"},
    {"First, solve the problem. Then, write the code.", "John Johnson"},
    {"Programs must be written for people to read.", "Harold Abelson"},
    {"Make it work, make it right, make it fast.", "Kent Beck"},
    {"Stay hungry, stay foolish.", "Stewart Brand"},
    {"Well done is better than well said.", "Benjamin Franklin"},
    {"It always seems impossible until it is done.", "Nelson Mandela"},
    {"Whether you think you can or you think you can't, you're right.", "Henry Ford"},
    {"Fall seven times, stand up eight.", "Japanese proverb"},
};

#define QUOTE_COUNT ((uint32_t)(sizeof(quotes) / sizeof(quotes[0])))

/* ── Helpers (no libc) ────────────────────────────────────────────────── */
static int str_len(const char *s)
{
    int n = 0;
    while (s[n])
        n++;
    return n;
}

/**
 * @brief Uniform random index in [0, n) from the hardware RNG.
 *
 * Values above the largest multiple of n are rejected so the modulo does
 * not bias the pick. If the RNG is unavailable (returns an error), fall
 * back to stepping through the list so the app still works.
 */
static uint32_t random_index(uint32_t n, uint32_t fallback)
{
    uint32_t limit = (0xFFFFFFFFu / n) * n;

    for (int tries = 0; tries < 8; tries++)
    {
        uint32_t r = 0;
        if (crypto_random(&r, sizeof(r)) != 0)
            break;
        if (r < limit)
            return r % n;
    }
    return fallback % n;
}

/**
 * @brief Draw text word-wrapped to the given pixel width.
 * @return y coordinate just below the last line drawn.
 */
static int draw_wrapped(int x, int y, const char *s, int width, uint32_t col)
{
    static char line[LINE_BUF];
    int max_chars = width / CHAR_W;
    int lines = 0;

    if (max_chars >= LINE_BUF)
        max_chars = LINE_BUF - 1;

    while (*s && lines < MAX_LINES)
    {
        while (*s == ' ')
            s++;
        if (!*s)
            break;

        /* Longest run of whole words that fits in max_chars */
        int len = 0, last_break = -1;
        while (s[len] && len < max_chars)
        {
            if (s[len] == ' ')
                last_break = len;
            len++;
        }
        if (s[len] && s[len] != ' ' && last_break > 0)
            len = last_break; /* mid-word: back up to the last space */

        for (int i = 0; i < len; i++)
            line[i] = s[i];
        line[len] = '\0';
        display_text(x, y, line, col);

        s += len;
        y += LINE_H;
        lines++;
    }
    return y;
}

/* ── Render ───────────────────────────────────────────────────────────── */
static void render(const struct quote *q)
{
    display_clear(COL_BG);

    display_text(MARGIN, 8, "FORTUNE", COL_ACCENT);
    display_rect(MARGIN, 22, SCR_W - 2 * MARGIN, 1, COL_DIM);

    int y = draw_wrapped(MARGIN, 38, q->text, SCR_W - 2 * MARGIN, COL_WHITE);

    /* Attribution, right-aligned under the quote */
    int aw = (str_len(q->author) + 2) * CHAR_W;
    char who[LINE_BUF];
    int n = 0;
    who[n++] = '-';
    who[n++] = ' ';
    for (int i = 0; q->author[i] && n < LINE_BUF - 1; i++)
        who[n++] = q->author[i];
    who[n] = '\0';
    display_text(SCR_W - MARGIN - aw, y + 8, who, COL_GRAY);

    display_text(MARGIN, SCR_H - 14, "Y:NEXT   B:EXIT", COL_DIM);

    display_flush();
}

/* ── Entry point ──────────────────────────────────────────────────────── */
int main(void)
{
    display_get_size(&SCR_W, &SCR_H);

    uint32_t cur = random_index(QUOTE_COUNT, 0);
    render(&quotes[cur]);

    uint32_t prev = (uint32_t)input_get_buttons();

    while (1)
    {
        uint32_t held = (uint32_t)input_get_buttons();
        uint32_t pressed = held & ~prev;
        prev = held;

        /* Y or A — pick a different quote */
        if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_Y) ||
            AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_A))
        {
            uint32_t next = random_index(QUOTE_COUNT - 1, cur);
            if (next >= cur)
                next++; /* skip the current quote: never repeat */
            cur = next;
            render(&quotes[cur]);
        }

        /* B — back to the launcher */
        if (AKIRA_BTN_PRESSED(pressed, AKIRA_BTN_B))
        {
            app_switch("supervisor");
            return 0;
        }

        delay(50000);
    }

    return 0;
}
