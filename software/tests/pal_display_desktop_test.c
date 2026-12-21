#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "platforms/desktop/desktop_display.h"

/* Contract tests for the desktop PalDisplay backend. Contract:
 * docs/pal_contracts.md, "Display". Decisions: docs/desktop_platform.md. */

constexpr uint32_t W = DESKTOP_DISPLAY_WIDTH;
constexpr uint32_t H = DESKTOP_DISPLAY_HEIGHT;

constexpr PalColor BACKGROUND = 0x0841u;
constexpr PalColor RED        = 0xF800u;
constexpr PalColor GREEN      = 0x07E0u;
constexpr PalColor BLUE       = 0x001Fu;

static unsigned failures = 0u;

/* Both large, so they live in static storage rather than on the stack. */
static DesktopDisplay display;
static PalColor expected[(size_t)W * H];

static void check(const char* name, bool ok) {
    (void)printf("%-58s %s\n", name, ok ? "pass" : "FAIL");
    if (!ok) {
        ++failures;
    }
}

/* --- Expected-frame helpers ---------------------------------------------- */

/* Fills the display and the expected frame with the same background. */
static void reset(PalDisplay pal) {
    PalDisplayRect all = {0, 0, (uint16_t)W, (uint16_t)H};
    (void)pal.fill_rect(pal.context, all, BACKGROUND);
    for (size_t index = 0u; index < (size_t)W * H; ++index) {
        expected[index] = BACKGROUND;
    }
}

static void expect_pixel(int64_t x, int64_t y, PalColor color) {
    if (x >= 0 && y >= 0 && x < (int64_t)W && y < (int64_t)H) {
        expected[((size_t)y * W) + (size_t)x] = color;
    }
}

static void expect_rect(int64_t x, int64_t y, int64_t width, int64_t height,
                        PalColor color) {
    for (int64_t row = y; row < y + height; ++row) {
        for (int64_t column = x; column < x + width; ++column) {
            expect_pixel(column, row, color);
        }
    }
}

static bool frame_matches(void) {
    return memcmp(desktop_display_pixels(&display), expected, sizeof(expected))
           == 0;
}

/* Reference line rasterizer, independent of the backend's closed form: it
 * walks every step with Bresenham's incremental error term, ties rounded away
 * from the start point. Used only for lines short enough to walk. */
static void expect_line(int64_t x0, int64_t y0, int64_t x1, int64_t y1,
                        PalColor color) {
    int64_t dx     = (x1 > x0) ? x1 - x0 : x0 - x1;
    int64_t dy     = (y1 > y0) ? y1 - y0 : y0 - y1;
    int64_t sx     = (x1 < x0) ? -1 : 1;
    int64_t sy     = (y1 < y0) ? -1 : 1;
    bool x_major   = dx >= dy;
    int64_t major  = x_major ? dx : dy;
    int64_t minor  = x_major ? dy : dx;
    int64_t error  = major;
    int64_t offset = 0;
    for (int64_t step = 0; step <= major; ++step) {
        if (x_major) {
            expect_pixel(x0 + (sx * step), y0 + (sy * offset), color);
        } else {
            expect_pixel(x0 + (sx * offset), y0 + (sy * step), color);
        }
        error += 2 * minor;
        if (error >= 2 * major) {
            ++offset;
            error -= 2 * major;
        }
    }
}

/* --- Interface and context ----------------------------------------------- */

static void test_interface(PalDisplay pal) {
    check("all callbacks supplied",
          pal.fill_rect != nullptr && pal.draw_line != nullptr
              && pal.draw_text != nullptr && pal.write_pixels != nullptr);
    check("advertised dimensions are nonzero platform constants",
          pal.width == DESKTOP_DISPLAY_WIDTH
              && pal.height == DESKTOP_DISPLAY_HEIGHT && pal.width > 0u
              && pal.height > 0u);
    check("context is the display", pal.context == &display);
    check("init clears to black",
          desktop_display_pixel(&display, 0u, 0u) == 0u
              && desktop_display_pixel(&display, (uint16_t)(W - 1u),
                                       (uint16_t)(H - 1u))
                     == 0u);
    check("pixel accessor outside the display -> 0",
          desktop_display_pixel(&display, (uint16_t)W, 0u) == 0u
              && desktop_display_pixel(nullptr, 0u, 0u) == 0u
              && desktop_display_pixels(nullptr) == nullptr);
}

static void test_context(void) {
    static const uint8_t glyph[1] = {0x80u};
    PalDisplayFont font           = {glyph, 1u, 1u, 1u, 'A', 'A'};
    PalDisplayRect rect           = {0, 0, 1u, 1u};
    PalColor pixel                = RED;
    PalDisplay null_context       = desktop_display_interface(nullptr);

    check("null context -> INVALID_ARGUMENT (all callbacks)",
          null_context.fill_rect(nullptr, rect, RED) == PAL_INVALID_ARGUMENT
              && null_context.draw_line(nullptr, 0, 0, 1, 1, RED)
                     == PAL_INVALID_ARGUMENT
              && null_context.draw_text(nullptr, 0, 0, &font, RED, "A", 1u)
                     == PAL_INVALID_ARGUMENT
              && null_context.write_pixels(nullptr, rect, &pixel, 1u, 1u)
                     == PAL_INVALID_ARGUMENT);

    /* Static, so it starts zeroed and uninitialized without a stack copy. */
    static DesktopDisplay uninitialized;
    PalDisplay raw = desktop_display_interface(&uninitialized);
    check("uninitialized context -> INVALID_STATE (all callbacks)",
          raw.fill_rect(raw.context, rect, RED) == PAL_INVALID_STATE
              && raw.draw_line(raw.context, 0, 0, 1, 1, RED)
                     == PAL_INVALID_STATE
              && raw.draw_text(raw.context, 0, 0, &font, RED, "A", 1u)
                     == PAL_INVALID_STATE
              && raw.write_pixels(raw.context, rect, &pixel, 1u, 1u)
                     == PAL_INVALID_STATE);
    check("  uninitialized pixels untouched",
          desktop_display_pixel(&uninitialized, 0u, 0u) == 0u);

    desktop_display_init(nullptr); /* Must not crash. */
}

/* --- fill_rect ------------------------------------------------------------ */

static void test_fill_rect(PalDisplay pal) {
    reset(pal);
    check("full-screen fill", frame_matches());

    PalStatus status =
        pal.fill_rect(pal.context, (PalDisplayRect){10, 20, 5u, 3u}, RED);
    expect_rect(10, 20, 5, 3, RED);
    check("interior fill covers [x, x+w) x [y, y+h)",
          status == PAL_OK && frame_matches());

    status =
        pal.fill_rect(pal.context, (PalDisplayRect){-3, -2, 6u, 5u}, GREEN);
    expect_rect(0, 0, 3, 3, GREEN);
    check("fill clipped at top-left", status == PAL_OK && frame_matches());

    status = pal.fill_rect(
        pal.context, (PalDisplayRect){(int32_t)W - 2, (int32_t)H - 1, 10u, 10u},
        BLUE);
    expect_rect(W - 2, H - 1, 2, 1, BLUE);
    check("fill clipped at bottom-right", status == PAL_OK && frame_matches());

    status = pal.fill_rect(pal.context, (PalDisplayRect){50, 50, 0u, 10u}, RED);
    PalStatus other =
        pal.fill_rect(pal.context, (PalDisplayRect){50, 50, 10u, 0u}, RED);
    check("zero-area fill -> OK, no change",
          status == PAL_OK && other == PAL_OK && frame_matches());

    status = pal.fill_rect(pal.context, (PalDisplayRect){(int32_t)W, 0, 5u, 5u},
                           RED);
    other  = pal.fill_rect(pal.context, (PalDisplayRect){0, -5, 5u, 5u}, RED);
    check("off-screen fill -> OK, no change",
          status == PAL_OK && other == PAL_OK && frame_matches());

    status = pal.fill_rect(
        pal.context,
        (PalDisplayRect){INT32_MAX, INT32_MAX, UINT16_MAX, UINT16_MAX}, RED);
    other = pal.fill_rect(
        pal.context,
        (PalDisplayRect){INT32_MIN, INT32_MIN, UINT16_MAX, UINT16_MAX}, RED);
    check("fill at signed extremes -> OK, no change",
          status == PAL_OK && other == PAL_OK && frame_matches());

    status = pal.fill_rect(
        pal.context, (PalDisplayRect){-30000, -30000, UINT16_MAX, UINT16_MAX},
        GREEN);
    expect_rect(0, 0, W, H, GREEN);
    check("fill larger than the display covers it",
          status == PAL_OK && frame_matches());
}

/* --- draw_line ------------------------------------------------------------ */

static void test_draw_line(PalDisplay pal) {
    reset(pal);
    PalStatus status = pal.draw_line(pal.context, 7, 9, 7, 9, RED);
    expect_pixel(7, 9, RED);
    check("equal endpoints draw one pixel",
          status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.draw_line(pal.context, 2, 5, 12, 5, RED);
    expect_rect(2, 5, 11, 1, RED);
    check("horizontal line includes both endpoints",
          status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.draw_line(pal.context, 4, 30, 4, 20, RED);
    expect_rect(4, 20, 1, 11, RED);
    check("vertical line includes both endpoints",
          status == PAL_OK && frame_matches());

    /* No ties: these are the pixels every Bresenham variant agrees on. */
    reset(pal);
    status = pal.draw_line(pal.context, 0, 0, 5, 2, RED);
    expect_pixel(0, 0, RED);
    expect_pixel(1, 0, RED);
    expect_pixel(2, 1, RED);
    expect_pixel(3, 1, RED);
    expect_pixel(4, 2, RED);
    expect_pixel(5, 2, RED);
    check("shallow line matches Bresenham pixels",
          status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.draw_line(pal.context, 10, 10, 8, 15, RED);
    expect_pixel(10, 10, RED);
    expect_pixel(10, 11, RED);
    expect_pixel(9, 12, RED);
    expect_pixel(9, 13, RED);
    expect_pixel(8, 14, RED);
    expect_pixel(8, 15, RED);
    check("steep line toward -x matches Bresenham pixels",
          status == PAL_OK && frame_matches());

    /* Lines in every octant, with ties, against the incremental reference. */
    static const int32_t ends[][4] = {
        {100, 100, 140, 120}, {100, 100, 120, 140}, {100, 100, 60, 120},
        {100, 100, 80, 140},  {100, 100, 60, 80},   {100, 100, 80, 60},
        {100, 100, 140, 80},  {100, 100, 120, 60},  {100, 100, 130, 130},
        {0, 0, 4, 2},         {50, 50, 51, 52},
    };
    bool all_match = true;
    for (size_t index = 0u; index < sizeof(ends) / sizeof(ends[0]); ++index) {
        reset(pal);
        status = pal.draw_line(pal.context, ends[index][0], ends[index][1],
                               ends[index][2], ends[index][3], BLUE);
        expect_line(ends[index][0], ends[index][1], ends[index][2],
                    ends[index][3], BLUE);
        all_match = all_match && status == PAL_OK && frame_matches();
    }
    check("all octants match the incremental reference", all_match);

    /* Clipping keeps exactly the visible pixels of the unclipped line. */
    static const int32_t clipped[][4] = {
        {-5000, -1234, 6000, 2001}, {-700, 900, 1000, -650},
        {160, -9001, 170, 9000},    {-20000, 239, 20000, 240},
        {-3, -7, 5, 300},           {319, 5, 400, 7},
    };
    all_match = true;
    for (size_t index = 0u; index < sizeof(clipped) / sizeof(clipped[0]);
         ++index) {
        reset(pal);
        status =
            pal.draw_line(pal.context, clipped[index][0], clipped[index][1],
                          clipped[index][2], clipped[index][3], GREEN);
        expect_line(clipped[index][0], clipped[index][1], clipped[index][2],
                    clipped[index][3], GREEN);
        all_match = all_match && status == PAL_OK && frame_matches();
    }
    check("clipped lines preserve the visible pixels", all_match);

    reset(pal);
    status = pal.draw_line(pal.context, -100, -100, -1, -50, RED);
    PalStatus other =
        pal.draw_line(pal.context, INT32_MIN, -5, INT32_MAX, -1, RED);
    check("off-screen lines -> OK, no change",
          status == PAL_OK && other == PAL_OK && frame_matches());

    /* 2^32 steps long: completes only if hidden spans are not walked. */
    reset(pal);
    status = pal.draw_line(pal.context, INT32_MIN, INT32_MIN, INT32_MAX,
                           INT32_MAX, RED);
    for (int64_t step = 0; step < (int64_t)H; ++step) {
        expect_pixel(step, step, RED);
    }
    check("extreme diagonal is bounded and exact",
          status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.draw_line(pal.context, INT32_MAX, 3, INT32_MIN, 3, RED);
    expect_rect(0, 3, W, 1, RED);
    check("extreme horizontal is bounded and exact",
          status == PAL_OK && frame_matches());
}

/* --- draw_text ------------------------------------------------------------ */

/* 3x2 cells for 'A'..'C', one byte per row. 'A' is "#.#" / ".#.", 'B' is
 * "###" / "#..", 'C' is empty. The low bits are padding and set on purpose to
 * prove they are ignored. */
static const uint8_t narrow_bits[] = {
    0xBFu, 0x5Fu, /* A */
    0xFFu, 0x9Fu, /* B */
    0x1Fu, 0x1Fu, /* C */
};

static const PalDisplayFont narrow = {
    .bits       = narrow_bits,
    .byte_count = sizeof(narrow_bits),
    .width      = 3u,
    .height     = 2u,
    .first      = 'A',
    .last       = 'C',
};

static void expect_glyph(int64_t x, int64_t y, char code, PalColor color) {
    static const char* const shapes[3][2] = {
        {"#.#", ".#."},
        {"###", "#.."},
        {"...", "..."},
    };
    for (int64_t row = 0; row < 2; ++row) {
        for (int64_t column = 0; column < 3; ++column) {
            if (shapes[code - 'A'][row][column] == '#') {
                expect_pixel(x + column, y + row, color);
            }
        }
    }
}

/* 10-pixel cell: two bytes per row with six padding bits, one glyph '!'.
 * Row 0 sets columns 0 and 9; row 1 sets column 8. */
static const uint8_t wide_bits[] = {0x80u, 0x7Fu, 0x00u, 0xBFu};

static const PalDisplayFont wide = {
    .bits       = wide_bits,
    .byte_count = sizeof(wide_bits),
    .width      = 10u,
    .height     = 2u,
    .first      = '!',
    .last       = '!',
};

static void test_draw_text(PalDisplay pal) {
    reset(pal);
    PalStatus status =
        pal.draw_text(pal.context, 20, 30, &narrow, RED, "AB", 2u);
    expect_glyph(20, 30, 'A', RED);
    expect_glyph(23, 30, 'B', RED);
    check("glyphs paint set bits and advance by the cell width",
          status == PAL_OK && frame_matches());

    status = pal.draw_text(pal.context, 20, 30, &narrow, GREEN, "C", 1u);
    check("unset bits preserve existing pixels",
          status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.draw_text(pal.context, 5, 6, &wide, BLUE, "!", 1u);
    expect_pixel(5, 6, BLUE);
    expect_pixel(14, 6, BLUE);
    expect_pixel(13, 7, BLUE);
    check("multi-byte rows, MSB first, padding ignored",
          status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.draw_text(pal.context, 0, 0, &narrow, RED, "AB\n", 2u);
    expect_glyph(0, 0, 'A', RED);
    expect_glyph(3, 0, 'B', RED);
    check("length counts bytes; no null terminator needed",
          status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.draw_text(pal.context, -4, -1, &narrow, RED, "ABA", 3u);
    expect_glyph(-4, -1, 'A', RED);
    expect_glyph(-1, -1, 'B', RED);
    expect_glyph(2, -1, 'A', RED);
    check("text clipped at top-left", status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.draw_text(pal.context, (int32_t)W - 4, (int32_t)H - 1, &narrow,
                           RED, "BBB", 3u);
    expect_glyph(W - 4, H - 1, 'B', RED);
    expect_glyph(W - 1, H - 1, 'B', RED);
    check("text clipped at bottom-right", status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.draw_text(pal.context, INT32_MIN, 0, &narrow, RED, "AAA", 3u);
    PalStatus other =
        pal.draw_text(pal.context, INT32_MAX, INT32_MAX, &narrow, RED, "A", 1u);
    check("off-screen text -> OK, no change",
          status == PAL_OK && other == PAL_OK && frame_matches());

    status = pal.draw_text(pal.context, 0, 0, &narrow, RED, nullptr, 0u);
    other  = pal.draw_text(pal.context, 0, 0, &narrow, RED, "A", 0u);
    check("empty run with a valid font -> OK, no change",
          status == PAL_OK && other == PAL_OK && frame_matches());

    status = pal.draw_text(pal.context, 0, 0, nullptr, RED, nullptr, 0u);
    check("empty run still requires a font -> INVALID_ARGUMENT",
          status == PAL_INVALID_ARGUMENT);

    status = pal.draw_text(pal.context, 0, 0, &narrow, RED, nullptr, 1u);
    check("null text with length > 0 -> INVALID_ARGUMENT",
          status == PAL_INVALID_ARGUMENT && frame_matches());

    status = pal.draw_text(pal.context, 0, 0, &narrow, RED, "ABD", 3u);
    other  = pal.draw_text(pal.context, 0, 0, &narrow, RED, "A@", 2u);
    check("byte outside the font range rejects the whole run",
          status == PAL_INVALID_ARGUMENT && other == PAL_INVALID_ARGUMENT
              && frame_matches());

    static const char high[] = {'A', (char)0xC3};
    status = pal.draw_text(pal.context, 0, 0, &narrow, RED, high, 2u);
    check("non-ASCII byte -> INVALID_ARGUMENT, no change",
          status == PAL_INVALID_ARGUMENT && frame_matches());
}

static void test_font_validation(PalDisplay pal) {
    reset(pal);

    PalDisplayFont font = narrow;
    font.bits           = nullptr;
    bool rejected       = pal.draw_text(pal.context, 0, 0, &font, RED, "A", 1u)
                          == PAL_INVALID_ARGUMENT;

    font       = narrow;
    font.width = 0u;
    rejected   = rejected
                 && pal.draw_text(pal.context, 0, 0, &font, RED, "A", 1u)
                        == PAL_INVALID_ARGUMENT;

    font        = narrow;
    font.height = 0u;
    rejected    = rejected
                  && pal.draw_text(pal.context, 0, 0, &font, RED, "A", 1u)
                         == PAL_INVALID_ARGUMENT;
    check("null bits or zero cell size -> INVALID_ARGUMENT", rejected);

    font       = narrow;
    font.first = 'C';
    font.last  = 'A';
    rejected   = pal.draw_text(pal.context, 0, 0, &font, RED, "", 0u)
                 == PAL_INVALID_ARGUMENT;

    font       = narrow;
    font.first = 31u;
    font.last  = 33u;
    rejected   = rejected
                 && pal.draw_text(pal.context, 0, 0, &font, RED, "", 0u)
                        == PAL_INVALID_ARGUMENT;

    font       = narrow;
    font.first = 125u;
    font.last  = 127u;
    rejected   = rejected
                 && pal.draw_text(pal.context, 0, 0, &font, RED, "", 0u)
                        == PAL_INVALID_ARGUMENT;
    check("range unordered or outside 32..126 -> INVALID_ARGUMENT", rejected);

    font            = narrow;
    font.byte_count = sizeof(narrow_bits) - 1u;
    rejected        = pal.draw_text(pal.context, 0, 0, &font, RED, "A", 1u)
                      == PAL_INVALID_ARGUMENT;

    font            = wide;
    font.byte_count = sizeof(wide_bits) - 1u;
    rejected        = rejected
                      && pal.draw_text(pal.context, 0, 0, &font, RED, "!", 1u)
                             == PAL_INVALID_ARGUMENT;

    /* 95 glyphs of the largest cell need more than UINT32_MAX bytes. */
    font            = narrow;
    font.width      = UINT16_MAX;
    font.height     = UINT16_MAX;
    font.first      = 32u;
    font.last       = 126u;
    font.byte_count = UINT32_MAX;
    rejected        = rejected
                      && pal.draw_text(pal.context, 0, 0, &font, RED, "A", 1u)
                             == PAL_INVALID_ARGUMENT;
    check("byte_count short of the glyph table -> INVALID_ARGUMENT", rejected);
    check("  invalid fonts change no pixels", frame_matches());

    /* A full printable range whose table is exactly large enough. */
    static uint8_t full_bits[95];
    full_bits['Z' - 32] = 0x80u;
    PalDisplayFont full = {full_bits, sizeof(full_bits), 1u, 1u, 32u, 126u};
    PalStatus status = pal.draw_text(pal.context, 9, 9, &full, RED, " Z~", 3u);
    expect_pixel(10, 9, RED);
    check("full printable range with an exact byte_count -> OK",
          status == PAL_OK && frame_matches());
}

/* --- write_pixels --------------------------------------------------------- */

/* A 4x3 source with stride 6; the two extra columns hold a sentinel that must
 * never be copied. */
static const PalColor source[] = {
    1u, 2u,  3u,  4u,  0xFFFFu, 0xFFFFu, /* row 0 */
    5u, 6u,  7u,  8u,  0xFFFFu, 0xFFFFu, /* row 1 */
    9u, 10u, 11u, 12u,                   /* row 2: last row needs only width */
};

static void expect_source(int64_t x, int64_t y) {
    for (int64_t row = 0; row < 3; ++row) {
        for (int64_t column = 0; column < 4; ++column) {
            expect_pixel(x + column, y + row, source[(row * 6) + column]);
        }
    }
}

static void test_write_pixels(PalDisplay pal) {
    const uint32_t count = sizeof(source) / sizeof(source[0]);

    reset(pal);
    PalStatus status = pal.write_pixels(
        pal.context, (PalDisplayRect){30, 40, 4u, 3u}, source, count, 6u);
    expect_source(30, 40);
    check("row-major copy honours the stride",
          status == PAL_OK && frame_matches());
    check("  minimal pixel_count (last row only width) accepted",
          count == (2u * 6u) + 4u);

    reset(pal);
    status = pal.write_pixels(pal.context, (PalDisplayRect){-2, -1, 4u, 3u},
                              source, count, 6u);
    expect_source(-2, -1);
    check("clipping at top-left offsets the source",
          status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.write_pixels(
        pal.context, (PalDisplayRect){(int32_t)W - 1, (int32_t)H - 2, 4u, 3u},
        source, count, 6u);
    expect_source(W - 1, H - 2);
    check("clipping at bottom-right", status == PAL_OK && frame_matches());

    reset(pal);
    status = pal.write_pixels(pal.context, (PalDisplayRect){5, 5, 0u, 3u},
                              nullptr, 0u, 0u);
    PalStatus other = pal.write_pixels(
        pal.context, (PalDisplayRect){5, 5, 4u, 0u}, nullptr, 0u, 0u);
    check("zero-area with null pixels, zero count and stride -> OK",
          status == PAL_OK && other == PAL_OK && frame_matches());

    status = pal.write_pixels(
        pal.context, (PalDisplayRect){INT32_MAX, 0, 4u, 3u}, source, count, 6u);
    check("off-screen valid region -> OK, no change",
          status == PAL_OK && frame_matches());

    status = pal.write_pixels(pal.context, (PalDisplayRect){5, 5, 4u, 3u},
                              nullptr, count, 6u);
    check("null pixels for a nonempty region -> INVALID_ARGUMENT",
          status == PAL_INVALID_ARGUMENT && frame_matches());

    status = pal.write_pixels(pal.context, (PalDisplayRect){5, 5, 4u, 3u},
                              source, count, 3u);
    check("stride < width -> INVALID_ARGUMENT",
          status == PAL_INVALID_ARGUMENT && frame_matches());

    status = pal.write_pixels(pal.context, (PalDisplayRect){5, 5, 4u, 3u},
                              source, count - 1u, 6u);
    check("pixel_count one short -> INVALID_ARGUMENT, no change",
          status == PAL_INVALID_ARGUMENT && frame_matches());

    status = pal.write_pixels(pal.context,
                              (PalDisplayRect){INT32_MIN, INT32_MIN, 4u, 3u},
                              source, count - 1u, 6u);
    check("off-screen region still fully validated",
          status == PAL_INVALID_ARGUMENT);

    status = pal.write_pixels(pal.context,
                              (PalDisplayRect){0, 0, UINT16_MAX, UINT16_MAX},
                              source, UINT32_MAX, UINT32_MAX);
    check("required count above UINT32_MAX -> INVALID_ARGUMENT",
          status == PAL_INVALID_ARGUMENT && frame_matches());

    /* A full-frame transfer, as UI would send a software-rendered screen. */
    static PalColor frame[(size_t)W * H];
    for (size_t index = 0u; index < (size_t)W * H; ++index) {
        frame[index]    = (PalColor)(index * 2654435761u);
        expected[index] = frame[index];
    }
    status = pal.write_pixels(pal.context,
                              (PalDisplayRect){0, 0, (uint16_t)W, (uint16_t)H},
                              frame, W * H, W);
    check("full-frame transfer", status == PAL_OK && frame_matches());
}

int main(void) {
    desktop_display_init(&display);
    PalDisplay pal = desktop_display_interface(&display);

    test_interface(pal);
    test_context();
    test_fill_rect(pal);
    test_draw_line(pal);
    test_draw_text(pal);
    test_font_validation(pal);
    test_write_pixels(pal);

    (void)printf("\n%u failure(s)\n", failures);
    return failures == 0u ? EXIT_SUCCESS : EXIT_FAILURE;
}
