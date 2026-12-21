#include <math.h>
#include <stdint.h>
#include <string.h>

#include <SDL3/SDL.h>

#include "desktop_display.h"
#include "desktop_input.h"

/* SDL-backed PalInput backend: translates keyboard, wheel and mouse events
 * into a FIFO of normalized events. Contract: docs/pal_contracts.md, "Input".
 * Control map, key bindings and recovery details: docs/desktop_platform.md.
 */

static_assert(DESKTOP_INPUT_QUEUE_CAPACITY > DESKTOP_INPUT_PROGRAMMABLE_COUNT,
              "the queue must hold a reset marker and every resampled value");

/* --- Queue -------------------------------------------------------------- */

static PalInputEvent* queue_tail(DesktopInput* input) {
    uint32_t index =
        (input->head + input->count - 1u) % DESKTOP_INPUT_QUEUE_CAPACITY;
    return &input->queue[index];
}

/* Callers guarantee space. */
static void append(DesktopInput* input, PalInputEvent event) {
    uint32_t index =
        (input->head + input->count) % DESKTOP_INPUT_QUEUE_CAPACITY;
    input->queue[index] = event;
    ++input->count;
}

/* Replaces the newest queued event when the contract permits coalescing: a
 * touch move after a move, or a value after a value, for the same control.
 * Only the tail is considered, so no event is ever coalesced across another. */
static bool coalesce(DesktopInput* input, PalInputEvent event) {
    if (input->count == 0u) {
        return false;
    }
    PalInputEvent* tail = queue_tail(input);
    if (tail->type != event.type || tail->control != event.control) {
        return false;
    }
    if (event.type != PAL_INPUT_TOUCH_MOVE
        && event.type != PAL_INPUT_VALUE_CHANGED) {
        return false;
    }
    *tail = event;
    return true;
}

static PalInputEvent value_event(const DesktopInput* input, uint32_t index) {
    return (PalInputEvent){
        .type    = PAL_INPUT_VALUE_CHANGED,
        .control = (PalControlId)(DESKTOP_CONTROL_PROGRAMMABLE_FIRST + index),
        .data.value = input->values[index],
    };
}

/* Input reset after queue overflow: discard history, then the marker, fresh
 * values, release gating for held buttons and touch suppression. The wheel
 * and keys carry no partial encoder steps, so the encoder needs no reset. */
static void reset_input(DesktopInput* input) {
    input->head  = 0u;
    input->count = 0u;
    append(input, (PalInputEvent){.type = PAL_INPUT_OVERFLOW});
    for (uint32_t index = 0u; index < DESKTOP_INPUT_PROGRAMMABLE_COUNT;
         ++index) {
        append(input, value_event(input, index));
    }
    for (uint32_t index = 0u; index < DESKTOP_INPUT_BUTTON_COUNT; ++index) {
        input->buttons[index].gated = input->buttons[index].held;
    }
    input->touch_active = false;
    if (input->primary_down) {
        input->touch_gated = true;
    }
}

/* An event that does not fit is lost, so it starts an input reset instead. */
static void push(DesktopInput* input, PalInputEvent event) {
    if (coalesce(input, event)) {
        return;
    }
    if (input->count == DESKTOP_INPUT_QUEUE_CAPACITY) {
        reset_input(input);
        return;
    }
    append(input, event);
}

/* --- Keyboard and wheel ------------------------------------------------- */

typedef enum : uint8_t {
    KEY_UNMAPPED,
    KEY_BUTTON,
    KEY_ROTATE,
    KEY_VALUE,
} KeyKind;

typedef struct {
    KeyKind kind;
    /* Index into DesktopInput.buttons, programmable index or signed
     * detent count. */
    int32_t argument;
} KeyBinding;

static KeyBinding key_binding(SDL_Scancode scancode) {
    switch (scancode) {
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
    case SDL_SCANCODE_SPACE:
        return (KeyBinding){KEY_BUTTON, 0};
    case SDL_SCANCODE_ESCAPE:
    case SDL_SCANCODE_BACKSPACE:
        return (KeyBinding){KEY_BUTTON, 1};
    case SDL_SCANCODE_DOWN:
    case SDL_SCANCODE_RIGHT:
        return (KeyBinding){KEY_ROTATE, 1};
    case SDL_SCANCODE_UP:
    case SDL_SCANCODE_LEFT:
        return (KeyBinding){KEY_ROTATE, -1};
    case SDL_SCANCODE_1:
    case SDL_SCANCODE_2:
    case SDL_SCANCODE_3:
    case SDL_SCANCODE_4:
    case SDL_SCANCODE_5:
        return (KeyBinding){KEY_VALUE, (int32_t)(scancode - SDL_SCANCODE_1)};
    default:
        return (KeyBinding){KEY_UNMAPPED, 0};
    }
}

/* Controls of DesktopInput.buttons, by index. */
static const PalControlId button_controls[DESKTOP_INPUT_BUTTON_COUNT] = {
    DESKTOP_CONTROL_SELECT,
    DESKTOP_CONTROL_BACK,
};

static void handle_button(DesktopInput* input, uint32_t index, bool down,
                          bool repeat) {
    DesktopInputButton* button = &input->buttons[index];
    PalControlId control       = button_controls[index];
    if (down) {
        /* UI owns repeats; a press while held is not a new interaction. */
        if (repeat || button->held) {
            return;
        }
        button->held = true;
        push(input, (PalInputEvent){.type    = PAL_INPUT_BUTTON_PRESSED,
                                    .control = control});
        return;
    }
    /* A release without a tracked press began before this backend saw it. */
    if (!button->held) {
        return;
    }
    button->held = false;
    if (button->gated) {
        button->gated = false;
        return;
    }
    push(input, (PalInputEvent){.type    = PAL_INPUT_BUTTON_RELEASED,
                                .control = control});
}

static void push_rotation(DesktopInput* input, int32_t detents) {
    push(input, (PalInputEvent){.type          = PAL_INPUT_ROTATED,
                                .control       = DESKTOP_CONTROL_ENCODER,
                                .data.rotation = detents});
}

static void handle_value(DesktopInput* input, uint32_t index, bool decrease) {
    int32_t value = (int32_t)input->values[index];
    value += decrease ? -(int32_t)DESKTOP_INPUT_VALUE_STEP
                      : (int32_t)DESKTOP_INPUT_VALUE_STEP;
    if (value < 0) {
        value = 0;
    }
    if (value > (int32_t)UINT16_MAX) {
        value = (int32_t)UINT16_MAX;
    }
    if ((uint16_t)value == input->values[index]) {
        return;
    }
    input->values[index] = (uint16_t)value;
    push(input, value_event(input, index));
}

static void handle_key(DesktopInput* input, const SDL_KeyboardEvent* key) {
    KeyBinding binding = key_binding(key->scancode);
    switch (binding.kind) {
    case KEY_BUTTON:
        handle_button(input, (uint32_t)binding.argument, key->down,
                      key->repeat);
        break;
    case KEY_ROTATE:
        /* Holding an arrow keeps turning, as a quickly spun knob would. */
        if (key->down) {
            push_rotation(input, binding.argument);
        }
        break;
    case KEY_VALUE:
        if (key->down) {
            handle_value(input, (uint32_t)binding.argument,
                         (key->mod & SDL_KMOD_SHIFT) != 0);
        }
        break;
    case KEY_UNMAPPED:
        break;
    }
}

/* SDL accumulates fractional scrolling into whole ticks; one tick is one
 * detent. Scrolling toward the user turns clockwise, like the Down key. */
static void handle_wheel(DesktopInput* input,
                         const SDL_MouseWheelEvent* wheel) {
    int32_t ticks = wheel->integer_y;
    /* Negating INT32_MIN overflows; no real wheel event comes near it. */
    if (ticks == 0 || ticks == INT32_MIN) {
        return;
    }
    if (wheel->direction == SDL_MOUSEWHEEL_FLIPPED) {
        ticks = -ticks;
    }
    push_rotation(input, -ticks);
}

/* --- Mouse as touch ----------------------------------------------------- */

/* Maps a window position to the logical display. Returns whether it lies on
 * the display; *x and *y receive the position clamped to the display, or
 * are left unchanged when the position cannot be mapped at all. */
static bool map_position(const DesktopInput* input, float window_x,
                         float window_y, uint16_t* x, uint16_t* y) {
    float logical_x = window_x;
    float logical_y = window_y;
    if (input->renderer != nullptr
        && !SDL_RenderCoordinatesFromWindow(input->renderer, window_x, window_y,
                                            &logical_x, &logical_y)) {
        return false;
    }
    if (!isfinite(logical_x) || !isfinite(logical_y)) {
        return false;
    }

    float column = floorf(logical_x);
    float row    = floorf(logical_y);
    bool inside  = column >= 0.0f && row >= 0.0f
                   && column < (float)DESKTOP_DISPLAY_WIDTH
                   && row < (float)DESKTOP_DISPLAY_HEIGHT;

    column = fminf(fmaxf(column, 0.0f), (float)(DESKTOP_DISPLAY_WIDTH - 1u));
    row    = fminf(fmaxf(row, 0.0f), (float)(DESKTOP_DISPLAY_HEIGHT - 1u));
    *x     = (uint16_t)column;
    *y     = (uint16_t)row;
    return inside;
}

static void push_touch(DesktopInput* input, PalInputEventType type) {
    push(input, (PalInputEvent){.type         = type,
                                .control      = DESKTOP_CONTROL_TOUCH,
                                .data.touch.x = input->touch_x,
                                .data.touch.y = input->touch_y});
}

/* Ends the gesture without a release; no new one until the button is up. */
static void cancel_touch(DesktopInput* input) {
    if (!input->touch_active) {
        return;
    }
    input->touch_active = false;
    input->touch_gated  = true;
    push(input, (PalInputEvent){.type    = PAL_INPUT_TOUCH_CANCEL,
                                .control = DESKTOP_CONTROL_TOUCH});
}

static void handle_mouse_down(DesktopInput* input,
                              const SDL_MouseButtonEvent* button) {
    input->primary_down = true;
    if (input->touch_active || input->touch_gated) {
        return;
    }
    uint16_t x = 0u;
    uint16_t y = 0u;
    if (!map_position(input, button->x, button->y, &x, &y)) {
        /* Presses outside the display are ignored, and dragging onto the
         * display does not turn them into a gesture. */
        input->touch_gated = true;
        return;
    }
    input->touch_x      = x;
    input->touch_y      = y;
    input->touch_active = true;
    push_touch(input, PAL_INPUT_TOUCH_DOWN);
}

static void handle_mouse_motion(DesktopInput* input,
                                const SDL_MouseMotionEvent* motion) {
    if (!input->touch_active) {
        return;
    }
    uint16_t x = input->touch_x;
    uint16_t y = input->touch_y;
    (void)map_position(input, motion->x, motion->y, &x, &y);
    if (x == input->touch_x && y == input->touch_y) {
        return;
    }
    input->touch_x = x;
    input->touch_y = y;
    push_touch(input, PAL_INPUT_TOUCH_MOVE);
}

static void handle_mouse_up(DesktopInput* input,
                            const SDL_MouseButtonEvent* button) {
    input->primary_down = false;
    input->touch_gated  = false;
    if (!input->touch_active) {
        return;
    }
    /* Released anywhere, even outside the window; clamped to the display. */
    (void)map_position(input, button->x, button->y, &input->touch_x,
                       &input->touch_y);
    input->touch_active = false;
    push_touch(input, PAL_INPUT_TOUCH_UP);
}

/* Without capture, a gesture that leaves the window can no longer be tracked
 * reliably, because its release may never arrive. */
static void handle_mouse_leave(DesktopInput* input,
                               const SDL_WindowEvent* window_event) {
    SDL_Window* window = SDL_GetWindowFromID(window_event->windowID);
    bool captured =
        window != nullptr
        && (SDL_GetWindowFlags(window) & SDL_WINDOW_MOUSE_CAPTURE) != 0u;
    if (!captured) {
        cancel_touch(input);
    }
}

/* A release missed while unfocused would otherwise suppress touch forever. */
static void handle_focus_gained(DesktopInput* input) {
    SDL_MouseButtonFlags buttons = SDL_GetGlobalMouseState(nullptr, nullptr);
    if ((buttons & SDL_BUTTON_LMASK) == 0u) {
        input->primary_down = false;
        input->touch_gated  = false;
    }
}

/* --- PAL callback ------------------------------------------------------- */

static PalStatus desktop_input_poll(void* context, PalInputEvent* event) {
    DesktopInput* input = context;

    if (input == nullptr || event == nullptr) {
        return PAL_INVALID_ARGUMENT;
    }
    if (!input->initialized) {
        return PAL_INVALID_STATE;
    }
    if (input->count == 0u) {
        return PAL_NO_EVENT;
    }

    *event      = input->queue[input->head];
    input->head = (input->head + 1u) % DESKTOP_INPUT_QUEUE_CAPACITY;
    --input->count;
    return PAL_OK;
}

/* --- Platform API ------------------------------------------------------- */

void desktop_input_init(DesktopInput* input, SDL_Renderer* renderer) {
    if (input == nullptr) {
        return;
    }
    memset(input, 0, sizeof(*input));
    input->renderer = renderer;
    /* The first sampling of an absolute control produces a value event. */
    for (uint32_t index = 0u; index < DESKTOP_INPUT_PROGRAMMABLE_COUNT;
         ++index) {
        append(input, value_event(input, index));
    }
    input->initialized = true;
}

PalInput desktop_input_interface(DesktopInput* input) {
    return (PalInput){.context = input, .poll = desktop_input_poll};
}

void desktop_input_handle_event(DesktopInput* input, const SDL_Event* event) {
    if (input == nullptr || !input->initialized || event == nullptr) {
        return;
    }

    switch (event->type) {
    case SDL_EVENT_QUIT:
        input->quit_requested = true;
        break;
    case SDL_EVENT_KEY_DOWN:
    case SDL_EVENT_KEY_UP:
        handle_key(input, &event->key);
        break;
    case SDL_EVENT_MOUSE_WHEEL:
        handle_wheel(input, &event->wheel);
        break;
    case SDL_EVENT_MOUSE_BUTTON_DOWN:
        if (event->button.button == SDL_BUTTON_LEFT) {
            handle_mouse_down(input, &event->button);
        }
        break;
    case SDL_EVENT_MOUSE_BUTTON_UP:
        if (event->button.button == SDL_BUTTON_LEFT) {
            handle_mouse_up(input, &event->button);
        }
        break;
    case SDL_EVENT_MOUSE_MOTION:
        handle_mouse_motion(input, &event->motion);
        break;
    case SDL_EVENT_WINDOW_MOUSE_LEAVE:
        handle_mouse_leave(input, &event->window);
        break;
    case SDL_EVENT_WINDOW_FOCUS_LOST:
        cancel_touch(input);
        break;
    case SDL_EVENT_WINDOW_FOCUS_GAINED:
        handle_focus_gained(input);
        break;
    default:
        break;
    }
}

void desktop_input_pump(DesktopInput* input) {
    if (input == nullptr || !input->initialized) {
        return;
    }
    SDL_Event event;
    while (SDL_PollEvent(&event)) {
        desktop_input_handle_event(input, &event);
    }
}

bool desktop_input_quit_requested(const DesktopInput* input) {
    return input != nullptr && input->quit_requested;
}
