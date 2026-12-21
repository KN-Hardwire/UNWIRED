#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "desktop_display.h"

/* In-memory PalDisplay backend: draws into a platform-owned RGB565
 * framebuffer that the entry point presents after app_render() returns.
 * Contract: docs/pal_contracts.md, "Display". Dimensions, rasterization and
 * validation order: docs/desktop_platform.md.
 */

/* Printable ASCII bounds a font range must stay within. */
constexpr uint8_t FONT_FIRST_PRINTABLE = 32u;
constexpr uint8_t FONT_LAST_PRINTABLE  = 126u;

/* A half-open span of visible coordinates on one axis. Empty when
 * begin >= end. */
typedef struct {
    int64_t begin;
    int64_t end;
} Span;

/* Clips [start, start + length) to [0, limit). All arithmetic is in int64, so
 * any int32 start plus any uint32 length is exact. */
static Span clip_span(int64_t start, uint32_t length, uint16_t limit) {
    int64_t begin = start;
    int64_t end   = start + (int64_t)length;
    if (begin < 0) {
        begin = 0;
    }
    if (end > (int64_t)limit) {
        end = (int64_t)limit;
    }
    return (Span){.begin = begin, .end = end};
}

static bool span_is_empty(Span span) {
    return span.begin >= span.end;
}

/* Callers pass coordinates already clipped to the logical display. */
static PalColor* pixel_at(DesktopDisplay* display, int64_t x, int64_t y) {
    return &display->pixels[((size_t)y * DESKTOP_DISPLAY_WIDTH) + (size_t)x];
}

/* Common context checks, first for every callback. */
static PalStatus check_context(const DesktopDisplay* display) {
    if (display == nullptr) {
        return PAL_INVALID_ARGUMENT;
    }
    if (!display->initialized) {
        return PAL_INVALID_STATE;
    }
    return PAL_OK;
}

/* --- fill_rect ---------------------------------------------------------- */

static PalStatus desktop_display_fill_rect(void* context, PalDisplayRect rect,
                                           PalColor color) {
    DesktopDisplay* display = context;

    PalStatus status = check_context(display);
    if (status != PAL_OK) {
        return status;
    }

    Span columns = clip_span(rect.x, rect.width, DESKTOP_DISPLAY_WIDTH);
    Span rows    = clip_span(rect.y, rect.height, DESKTOP_DISPLAY_HEIGHT);
    if (span_is_empty(columns) || span_is_empty(rows)) {
        return PAL_OK;
    }

    for (int64_t y = rows.begin; y < rows.end; ++y) {
        PalColor* row = pixel_at(display, columns.begin, y);
        for (int64_t x = columns.begin; x < columns.end; ++x) {
            *row++ = color;
        }
    }
    return PAL_OK;
}

/* --- draw_line ---------------------------------------------------------- */

/* Minor-axis offset of step `step` on a line spanning `major` steps along its
 * major axis and `minor` along the other, with 0 <= step <= major and
 * minor <= major. It is round(step * minor / major) with halves rounded away
 * from the start point, the value incremental Bresenham reaches at that step.
 * A closed form lets clipping start at any step without walking hidden ones.
 * major and minor are below 2^32, so step * minor fits in uint64. */
static uint64_t minor_offset(uint64_t step, uint64_t major, uint64_t minor) {
    uint64_t product   = step * minor;
    uint64_t quotient  = product / major;
    uint64_t remainder = product % major;
    return quotient + ((2u * remainder >= major) ? 1u : 0u);
}

/* Steps [first, last] for which start + direction * step lies in
 * [0, limit). Empty when first > last. */
typedef struct {
    int64_t first;
    int64_t last;
} StepRange;

static StepRange visible_steps(int64_t start, int64_t direction,
                               uint16_t limit) {
    if (direction > 0) {
        return (StepRange){.first = -start, .last = (int64_t)limit - 1 - start};
    }
    return (StepRange){.first = start - ((int64_t)limit - 1), .last = start};
}

static PalStatus desktop_display_draw_line(void* context, int32_t x0,
                                           int32_t y0, int32_t x1, int32_t y1,
                                           PalColor color) {
    DesktopDisplay* display = context;

    PalStatus status = check_context(display);
    if (status != PAL_OK) {
        return status;
    }

    /* int32 differences need 33 bits, so they are taken in int64. */
    int64_t delta_x = (int64_t)x1 - (int64_t)x0;
    int64_t delta_y = (int64_t)y1 - (int64_t)y0;
    int64_t step_x  = (delta_x < 0) ? -1 : 1;
    int64_t step_y  = (delta_y < 0) ? -1 : 1;
    uint64_t span_x = (uint64_t)(delta_x * step_x);
    uint64_t span_y = (uint64_t)(delta_y * step_y);

    /* The major axis advances by one pixel per step; the other follows the
     * Bresenham offset. Diagonals use x as the major axis. */
    bool x_major     = span_x >= span_y;
    uint64_t major   = x_major ? span_x : span_y;
    uint64_t minor   = x_major ? span_y : span_x;
    int64_t major_0  = x_major ? x0 : y0;
    int64_t minor_0  = x_major ? y0 : x0;
    int64_t major_d  = x_major ? step_x : step_y;
    int64_t minor_d  = x_major ? step_y : step_x;
    uint16_t major_n = x_major ? DESKTOP_DISPLAY_WIDTH : DESKTOP_DISPLAY_HEIGHT;
    uint16_t minor_n = x_major ? DESKTOP_DISPLAY_HEIGHT : DESKTOP_DISPLAY_WIDTH;

    /* Only steps whose major coordinate is on screen can be visible, so the
     * loop below runs at most major_n times whatever the line's length. */
    StepRange steps = visible_steps(major_0, major_d, major_n);
    if (steps.first < 0) {
        steps.first = 0;
    }
    if (steps.last > (int64_t)major) {
        steps.last = (int64_t)major;
    }

    for (int64_t step = steps.first; step <= steps.last; ++step) {
        uint64_t offset =
            (major == 0u) ? 0u : minor_offset((uint64_t)step, major, minor);
        int64_t major_at = major_0 + (major_d * step);
        int64_t minor_at = minor_0 + (minor_d * (int64_t)offset);
        if (minor_at < 0 || minor_at >= (int64_t)minor_n) {
            continue;
        }
        int64_t x                = x_major ? major_at : minor_at;
        int64_t y                = x_major ? minor_at : major_at;
        *pixel_at(display, x, y) = color;
    }
    return PAL_OK;
}

/* --- draw_text ---------------------------------------------------------- */

static uint32_t font_row_bytes(const PalDisplayFont* font) {
    return ((uint32_t)font->width + 7u) / 8u;
}

/* Bytes one glyph occupies; at most 65535 * 8192, so it fits in uint32. */
static uint32_t font_glyph_bytes(const PalDisplayFont* font) {
    return font_row_bytes(font) * (uint32_t)font->height;
}

/* Every descriptor rule from the contract. The glyph table size is computed
 * in uint64 because 95 glyphs of the largest cell exceed UINT32_MAX. */
static bool font_is_valid(const PalDisplayFont* font) {
    if (font == nullptr || font->bits == nullptr) {
        return false;
    }
    if (font->width == 0u || font->height == 0u) {
        return false;
    }
    if (font->first < FONT_FIRST_PRINTABLE || font->last > FONT_LAST_PRINTABLE
        || font->first > font->last) {
        return false;
    }
    uint64_t glyph_count = (uint64_t)font->last - font->first + 1u;
    uint64_t required    = glyph_count * font_glyph_bytes(font);
    return required <= (uint64_t)font->byte_count;
}

static bool text_is_in_range(const PalDisplayFont* font, const char* text,
                             uint32_t length) {
    for (uint32_t index = 0u; index < length; ++index) {
        uint8_t code = (uint8_t)text[index];
        if (code < font->first || code > font->last) {
            return false;
        }
    }
    return true;
}

/* Paints the set bits of one glyph whose cell's top left is (cell_x, cell_y),
 * restricted to the visible rows. Unset bits leave pixels untouched. */
static void draw_glyph(DesktopDisplay* display, const PalDisplayFont* font,
                       uint8_t code, int64_t cell_x, int64_t cell_y, Span rows,
                       PalColor color) {
    Span columns = clip_span(cell_x, font->width, DESKTOP_DISPLAY_WIDTH);
    if (span_is_empty(columns)) {
        return;
    }

    uint32_t row_bytes = font_row_bytes(font);
    const uint8_t* glyph =
        font->bits
        + ((size_t)(code - font->first) * (size_t)font_glyph_bytes(font));

    for (int64_t y = rows.begin; y < rows.end; ++y) {
        const uint8_t* row = glyph + ((size_t)(y - cell_y) * row_bytes);
        for (int64_t x = columns.begin; x < columns.end; ++x) {
            uint64_t column = (uint64_t)(x - cell_x);
            uint8_t mask    = (uint8_t)(0x80u >> (column % 8u));
            if ((row[column / 8u] & mask) != 0u) {
                *pixel_at(display, x, y) = color;
            }
        }
    }
}

static PalStatus desktop_display_draw_text(void* context, int32_t x, int32_t y,
                                           const PalDisplayFont* font,
                                           PalColor color, const char* text,
                                           uint32_t length) {
    DesktopDisplay* display = context;

    PalStatus status = check_context(display);
    if (status != PAL_OK) {
        return status;
    }
    if (!font_is_valid(font)) {
        return PAL_INVALID_ARGUMENT;
    }
    if (length == 0u) {
        return PAL_OK;
    }
    if (text == nullptr) {
        return PAL_INVALID_ARGUMENT;
    }
    /* The whole run is checked before any pixel changes. */
    if (!text_is_in_range(font, text, length)) {
        return PAL_INVALID_ARGUMENT;
    }

    Span rows = clip_span(y, font->height, DESKTOP_DISPLAY_HEIGHT);
    if (span_is_empty(rows)) {
        return PAL_OK;
    }

    /* Cells left of the display are skipped arithmetically and the loop stops
     * at the right edge, so work is bounded by the visible cells. index and
     * width are below 2^32 and 2^16, so every cell position fits in int64. */
    int64_t width       = (int64_t)font->width;
    int64_t first_index = 0;
    if ((int64_t)x + width <= 0) {
        first_index = (-(int64_t)x - width) / width + 1;
    }
    for (int64_t index = first_index; index < (int64_t)length; ++index) {
        int64_t cell_x = (int64_t)x + (index * width);
        if (cell_x >= (int64_t)DESKTOP_DISPLAY_WIDTH) {
            break;
        }
        draw_glyph(display, font, (uint8_t)text[index], cell_x, y, rows, color);
    }
    return PAL_OK;
}

/* --- write_pixels ------------------------------------------------------- */

static PalStatus desktop_display_write_pixels(void* context,
                                              PalDisplayRect rect,
                                              const PalColor* pixels,
                                              uint32_t pixel_count,
                                              uint32_t stride_pixels) {
    DesktopDisplay* display = context;

    PalStatus status = check_context(display);
    if (status != PAL_OK) {
        return status;
    }
    if (rect.width == 0u || rect.height == 0u) {
        return PAL_OK;
    }

    /* The whole source rectangle is validated, even when it is off screen.
     * (height - 1) * stride + width is at most about 2^48, so uint64 is exact;
     * anything above pixel_count, including anything above UINT32_MAX, is
     * rejected. */
    if (pixels == nullptr || stride_pixels < rect.width) {
        return PAL_INVALID_ARGUMENT;
    }
    uint64_t required =
        (((uint64_t)rect.height - 1u) * stride_pixels) + (uint64_t)rect.width;
    if (required > (uint64_t)pixel_count) {
        return PAL_INVALID_ARGUMENT;
    }

    Span columns = clip_span(rect.x, rect.width, DESKTOP_DISPLAY_WIDTH);
    Span rows    = clip_span(rect.y, rect.height, DESKTOP_DISPLAY_HEIGHT);
    if (span_is_empty(columns) || span_is_empty(rows)) {
        return PAL_OK;
    }

    /* Clipping offsets the source; required <= pixel_count bounds every index
     * below, and it fits size_t because pixel_count does. */
    size_t row_pixels = (size_t)(columns.end - columns.begin);
    size_t column_0   = (size_t)(columns.begin - (int64_t)rect.x);
    for (int64_t y = rows.begin; y < rows.end; ++y) {
        size_t source_row = (size_t)(y - (int64_t)rect.y);
        const PalColor* source =
            pixels + (source_row * (size_t)stride_pixels) + column_0;
        memcpy(pixel_at(display, columns.begin, y), source,
               row_pixels * sizeof(PalColor));
    }
    return PAL_OK;
}

/* --- Platform API ------------------------------------------------------- */

void desktop_display_init(DesktopDisplay* display) {
    if (display == nullptr) {
        return;
    }
    memset(display->pixels, 0, sizeof(display->pixels));
    display->initialized = true;
}

PalDisplay desktop_display_interface(DesktopDisplay* display) {
    return (PalDisplay){
        .context      = display,
        .fill_rect    = desktop_display_fill_rect,
        .draw_line    = desktop_display_draw_line,
        .draw_text    = desktop_display_draw_text,
        .write_pixels = desktop_display_write_pixels,
        .width        = DESKTOP_DISPLAY_WIDTH,
        .height       = DESKTOP_DISPLAY_HEIGHT,
    };
}

const PalColor* desktop_display_pixels(const DesktopDisplay* display) {
    if (display == nullptr) {
        return nullptr;
    }
    return display->pixels;
}

PalColor desktop_display_pixel(const DesktopDisplay* display, uint16_t x,
                               uint16_t y) {
    if (display == nullptr || x >= DESKTOP_DISPLAY_WIDTH
        || y >= DESKTOP_DISPLAY_HEIGHT) {
        return 0u;
    }
    return display->pixels[((size_t)y * DESKTOP_DISPLAY_WIDTH) + x];
}
