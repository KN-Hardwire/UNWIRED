#ifndef UNWIRED_PLATFORM_DESKTOP_INPUT_H
#define UNWIRED_PLATFORM_DESKTOP_INPUT_H

#include <stdint.h>

#include <SDL3/SDL_events.h>
#include <SDL3/SDL_render.h>

#include "pal/input.h"

/* Stable control identifiers reported in PalInputEvent.control. */
constexpr PalControlId DESKTOP_CONTROL_ENCODER = 0; /* Rotated */
constexpr PalControlId DESKTOP_CONTROL_SELECT  = 1; /* Button */
constexpr PalControlId DESKTOP_CONTROL_BACK    = 2; /* Button */
constexpr PalControlId DESKTOP_CONTROL_TOUCH   = 3; /* Touch surface */
/* Programmable controls are DESKTOP_CONTROL_PROGRAMMABLE_FIRST + 0..4. */
constexpr PalControlId DESKTOP_CONTROL_PROGRAMMABLE_FIRST = 4; /* Value */

constexpr uint32_t DESKTOP_INPUT_PROGRAMMABLE_COUNT = 5;
constexpr uint32_t DESKTOP_INPUT_BUTTON_COUNT       = 2;
constexpr uint32_t DESKTOP_INPUT_QUEUE_CAPACITY     = 64;
/* Change of a programmable value per key press. */
constexpr uint16_t DESKTOP_INPUT_VALUE_STEP = 4096;

typedef struct {
    bool held;
    /* Held across an input reset; its release is not reported. */
    bool gated;
} DesktopInputButton;

/* Platform-owned state; App and UI see only the PalInput table. */
typedef struct {
    PalInputEvent queue[DESKTOP_INPUT_QUEUE_CAPACITY];
    uint32_t head;
    uint32_t count;
    uint16_t values[DESKTOP_INPUT_PROGRAMMABLE_COUNT];
    DesktopInputButton buttons[DESKTOP_INPUT_BUTTON_COUNT];
    SDL_Renderer* renderer;
    uint16_t touch_x;
    uint16_t touch_y;
    bool touch_active;
    /* No new gesture until the primary button is released. */
    bool touch_gated;
    bool primary_down;
    bool quit_requested;
    bool initialized;
} DesktopInput;

/* Resets all state and queues the first sampling of every programmable
 * control. renderer maps window coordinates to logical display coordinates;
 * null means window pixels are display pixels. Required before the input
 * table is used. A null input is ignored. */
void desktop_input_init(DesktopInput* input, SDL_Renderer* renderer);

/* The returned context points at *input, which must outlive App/UI use. */
PalInput desktop_input_interface(DesktopInput* input);

/* Drains SDL's event queue into the input queue. Call once per loop iteration
 * before app_update(). Requires SDL's event subsystem. */
void desktop_input_pump(DesktopInput* input);

/* Translates one SDL event; events this backend does not use are ignored.
 * desktop_input_pump() calls it for every event. */
void desktop_input_handle_event(DesktopInput* input, const SDL_Event* event);

/* True once SDL has reported a quit request, such as the window closing. */
bool desktop_input_quit_requested(const DesktopInput* input);

#endif
