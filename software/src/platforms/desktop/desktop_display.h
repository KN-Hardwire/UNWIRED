#ifndef UNWIRED_PLATFORM_DESKTOP_DISPLAY_H
#define UNWIRED_PLATFORM_DESKTOP_DISPLAY_H

#include <stdint.h>

#include "pal/display.h"

constexpr uint16_t DESKTOP_DISPLAY_WIDTH  = 320;
constexpr uint16_t DESKTOP_DISPLAY_HEIGHT = 240;

/* Platform-owned state; App and UI see only the PalDisplay table. pixels is
 * row-major RGB565 with a stride of DESKTOP_DISPLAY_WIDTH pixels, laid out so
 * the entry point can upload it as an SDL_PIXELFORMAT_RGB565 texture. */
typedef struct {
    PalColor pixels[(uint32_t)DESKTOP_DISPLAY_WIDTH * DESKTOP_DISPLAY_HEIGHT];
    bool initialized;
} DesktopDisplay;

/* Clears every pixel to 0 (black). Required before the display table is
 * used. A null display is ignored. */
void desktop_display_init(DesktopDisplay* display);

/* The returned context points at *display, which must outlive App/UI use. */
PalDisplay desktop_display_interface(DesktopDisplay* display);

/* Rendered state, for tests and for presentation by the entry point. Never
 * mutates. desktop_display_pixels() returns null for a null display;
 * desktop_display_pixel() returns 0 for a null display or a coordinate outside
 * the logical display. */
const PalColor* desktop_display_pixels(const DesktopDisplay* display);
PalColor desktop_display_pixel(const DesktopDisplay* display, uint16_t x,
                               uint16_t y);

#endif
