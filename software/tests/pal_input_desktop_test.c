#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include <SDL3/SDL.h>

#include "platforms/desktop/desktop_display.h"
#include "platforms/desktop/desktop_input.h"

/* Contract tests for the desktop PalInput backend. Contract:
 * docs/pal_contracts.md, "Input". Decisions: docs/desktop_platform.md.
 * Events are built by hand and fed through desktop_input_handle_event(), so
 * no window or video driver is needed. */

constexpr PalControlId VALUE_0 = DESKTOP_CONTROL_PROGRAMMABLE_FIRST;

static unsigned failures = 0u;

static DesktopInput input;

static void check(const char* name, bool ok) {
    (void)printf("%-58s %s\n", name, ok ? "pass" : "FAIL");
    if (!ok) {
        ++failures;
    }
}

/* --- Event builders ------------------------------------------------------ */

static void feed(const SDL_Event* event) {
    desktop_input_handle_event(&input, event);
}

static void key(SDL_Scancode scancode, bool down, bool repeat, SDL_Keymod mod) {
    SDL_Event event    = {0};
    event.type         = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
    event.key.scancode = scancode;
    event.key.down     = down;
    event.key.repeat   = repeat;
    event.key.mod      = mod;
    feed(&event);
}

static void tap(SDL_Scancode scancode) {
    key(scancode, true, false, SDL_KMOD_NONE);
    key(scancode, false, false, SDL_KMOD_NONE);
}

static void mouse_button(bool down, Uint8 button, float x, float y) {
    SDL_Event event = {0};
    event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
    event.button.button = button;
    event.button.down   = down;
    event.button.x      = x;
    event.button.y      = y;
    feed(&event);
}

static void press(float x, float y) {
    mouse_button(true, SDL_BUTTON_LEFT, x, y);
}

static void release(float x, float y) {
    mouse_button(false, SDL_BUTTON_LEFT, x, y);
}

static void motion(float x, float y) {
    SDL_Event event = {0};
    event.type      = SDL_EVENT_MOUSE_MOTION;
    event.motion.x  = x;
    event.motion.y  = y;
    feed(&event);
}

static void wheel(Sint32 ticks, bool flipped) {
    SDL_Event event       = {0};
    event.type            = SDL_EVENT_MOUSE_WHEEL;
    event.wheel.integer_y = ticks;
    event.wheel.y         = (float)ticks;
    event.wheel.direction =
        flipped ? SDL_MOUSEWHEEL_FLIPPED : SDL_MOUSEWHEEL_NORMAL;
    feed(&event);
}

static void window_event(SDL_EventType type) {
    SDL_Event event       = {0};
    event.type            = type;
    event.window.windowID = 0; /* No such window, so never captured. */
    feed(&event);
}

/* --- Queue helpers ------------------------------------------------------- */

static PalInput pal;

static bool next(PalInputEvent* event) {
    return pal.poll(pal.context, event) == PAL_OK;
}

static bool next_is(PalInputEventType type, PalControlId control) {
    PalInputEvent event;
    return next(&event) && event.type == type && event.control == control;
}

static bool next_rotation(int32_t detents) {
    PalInputEvent event;
    return next(&event) && event.type == PAL_INPUT_ROTATED
           && event.control == DESKTOP_CONTROL_ENCODER
           && event.data.rotation == detents;
}

static bool next_value(PalControlId control, uint16_t value) {
    PalInputEvent event;
    return next(&event) && event.type == PAL_INPUT_VALUE_CHANGED
           && event.control == control && event.data.value == value;
}

static bool next_touch(PalInputEventType type, uint16_t x, uint16_t y) {
    PalInputEvent event;
    return next(&event) && event.type == type
           && event.control == DESKTOP_CONTROL_TOUCH && event.data.touch.x == x
           && event.data.touch.y == y;
}

static bool empty(void) {
    PalInputEvent event;
    return pal.poll(pal.context, &event) == PAL_NO_EVENT;
}

static void drain(void) {
    PalInputEvent event;
    while (next(&event)) {
    }
}

/* Fresh state with no queued events. */
static void restart(SDL_Renderer* renderer) {
    desktop_input_init(&input, renderer);
    pal = desktop_input_interface(&input);
    drain();
}

/* --- Tests --------------------------------------------------------------- */

static void test_initial_sampling(void) {
    desktop_input_init(&input, nullptr);
    pal = desktop_input_interface(&input);

    bool ok = pal.context == &input && pal.poll != nullptr;
    for (uint32_t index = 0u; index < DESKTOP_INPUT_PROGRAMMABLE_COUNT;
         ++index) {
        ok = ok && next_value((PalControlId)(VALUE_0 + index), 0u);
    }
    check("init reports the first sampling of every absolute control",
          ok && empty());
}

static void test_poll_arguments(void) {
    restart(nullptr);

    PalInputEvent event = {.type = PAL_INPUT_TOUCH_UP, .control = 777u};
    check("empty queue -> NO_EVENT without writing the event",
          pal.poll(pal.context, &event) == PAL_NO_EVENT
              && event.type == PAL_INPUT_TOUCH_UP && event.control == 777u);

    tap(SDL_SCANCODE_RETURN);
    check("null event -> INVALID_ARGUMENT, nothing consumed",
          pal.poll(pal.context, nullptr) == PAL_INVALID_ARGUMENT
              && next_is(PAL_INPUT_BUTTON_PRESSED, DESKTOP_CONTROL_SELECT));
    drain();

    check("null context -> INVALID_ARGUMENT",
          pal.poll(nullptr, &event) == PAL_INVALID_ARGUMENT);

    static DesktopInput uninitialized;
    PalInput raw = desktop_input_interface(&uninitialized);
    check("uninitialized context -> INVALID_STATE",
          raw.poll(raw.context, &event) == PAL_INVALID_STATE);

    desktop_input_init(nullptr, nullptr); /* Must not crash. */
    desktop_input_handle_event(&input, nullptr);
    check("null input or event is ignored", empty());
}

static void test_buttons(void) {
    restart(nullptr);

    key(SDL_SCANCODE_RETURN, true, false, SDL_KMOD_NONE);
    key(SDL_SCANCODE_RETURN, true, true, SDL_KMOD_NONE);
    key(SDL_SCANCODE_RETURN, false, false, SDL_KMOD_NONE);
    check("press, auto-repeat ignored, release",
          next_is(PAL_INPUT_BUTTON_PRESSED, DESKTOP_CONTROL_SELECT)
              && next_is(PAL_INPUT_BUTTON_RELEASED, DESKTOP_CONTROL_SELECT)
              && empty());

    tap(SDL_SCANCODE_SPACE);
    tap(SDL_SCANCODE_KP_ENTER);
    tap(SDL_SCANCODE_ESCAPE);
    tap(SDL_SCANCODE_BACKSPACE);
    check("Space and keypad Enter select; Escape and Backspace go back",
          next_is(PAL_INPUT_BUTTON_PRESSED, DESKTOP_CONTROL_SELECT)
              && next_is(PAL_INPUT_BUTTON_RELEASED, DESKTOP_CONTROL_SELECT)
              && next_is(PAL_INPUT_BUTTON_PRESSED, DESKTOP_CONTROL_SELECT)
              && next_is(PAL_INPUT_BUTTON_RELEASED, DESKTOP_CONTROL_SELECT)
              && next_is(PAL_INPUT_BUTTON_PRESSED, DESKTOP_CONTROL_BACK)
              && next_is(PAL_INPUT_BUTTON_RELEASED, DESKTOP_CONTROL_BACK)
              && next_is(PAL_INPUT_BUTTON_PRESSED, DESKTOP_CONTROL_BACK)
              && next_is(PAL_INPUT_BUTTON_RELEASED, DESKTOP_CONTROL_BACK)
              && empty());

    key(SDL_SCANCODE_ESCAPE, false, false, SDL_KMOD_NONE);
    tap(SDL_SCANCODE_A);
    check("release without a press and unmapped keys are ignored", empty());
}

static void test_encoder(void) {
    restart(nullptr);

    tap(SDL_SCANCODE_DOWN);
    tap(SDL_SCANCODE_RIGHT);
    tap(SDL_SCANCODE_UP);
    tap(SDL_SCANCODE_LEFT);
    key(SDL_SCANCODE_DOWN, true, true, SDL_KMOD_NONE);
    check("Down/Right turn clockwise, Up/Left counterclockwise, repeat turns",
          next_rotation(1) && next_rotation(1) && next_rotation(-1)
              && next_rotation(-1) && next_rotation(1) && empty());

    wheel(-2, false);
    wheel(3, false);
    wheel(1, true);
    wheel(0, false);
    check("wheel ticks are detents; toward the user is clockwise",
          next_rotation(2) && next_rotation(-3) && next_rotation(1) && empty());

    tap(SDL_SCANCODE_DOWN);
    tap(SDL_SCANCODE_DOWN);
    check("rotations are never coalesced",
          next_rotation(1) && next_rotation(1) && empty());
}

static void test_programmable_values(void) {
    restart(nullptr);

    key(SDL_SCANCODE_1, true, false, SDL_KMOD_NONE);
    check("1 raises programmable 0 by one step",
          next_value(VALUE_0, DESKTOP_INPUT_VALUE_STEP) && empty());

    key(SDL_SCANCODE_3, true, false, SDL_KMOD_LSHIFT);
    check("Shift lowers; no event when already at 0", empty());

    key(SDL_SCANCODE_5, true, false, SDL_KMOD_NONE);
    key(SDL_SCANCODE_5, true, true, SDL_KMOD_NONE);
    check(
        "consecutive values of one control coalesce to the latest",
        next_value((PalControlId)(VALUE_0 + 4u), 2u * DESKTOP_INPUT_VALUE_STEP)
            && empty());

    key(SDL_SCANCODE_2, true, false, SDL_KMOD_NONE);
    key(SDL_SCANCODE_1, true, false, SDL_KMOD_NONE);
    key(SDL_SCANCODE_2, true, false, SDL_KMOD_NONE);
    check("values are not coalesced across another event",
          next_value((PalControlId)(VALUE_0 + 1u), DESKTOP_INPUT_VALUE_STEP)
              && next_value(VALUE_0, 2u * DESKTOP_INPUT_VALUE_STEP)
              && next_value((PalControlId)(VALUE_0 + 1u),
                            2u * DESKTOP_INPUT_VALUE_STEP)
              && empty());

    for (unsigned press_count = 0u; press_count < 20u; ++press_count) {
        key(SDL_SCANCODE_4, true, false, SDL_KMOD_NONE);
        drain();
    }
    key(SDL_SCANCODE_4, true, false, SDL_KMOD_NONE);
    check("values clamp at 65535 and stop reporting", empty());
    key(SDL_SCANCODE_4, true, false, SDL_KMOD_RSHIFT);
    check("  and come back down from 65535",
          next_value((PalControlId)(VALUE_0 + 3u),
                     (uint16_t)(UINT16_MAX - DESKTOP_INPUT_VALUE_STEP))
              && empty());
}

static void test_touch(void) {
    restart(nullptr);

    press(10.7f, 20.2f);
    motion(30.0f, 40.0f);
    motion(30.9f, 40.9f);
    release(31.0f, 41.0f);
    check("down, move, same-pixel motion dropped, up",
          next_touch(PAL_INPUT_TOUCH_DOWN, 10u, 20u)
              && next_touch(PAL_INPUT_TOUCH_MOVE, 30u, 40u)
              && next_touch(PAL_INPUT_TOUCH_UP, 31u, 41u) && empty());

    press(5.0f, 5.0f);
    motion(6.0f, 6.0f);
    motion(7.0f, 7.0f);
    motion(8.0f, 8.0f);
    tap(SDL_SCANCODE_RETURN);
    motion(9.0f, 9.0f);
    check("moves coalesce to the latest, never across another event",
          next_touch(PAL_INPUT_TOUCH_DOWN, 5u, 5u)
              && next_touch(PAL_INPUT_TOUCH_MOVE, 8u, 8u)
              && next_is(PAL_INPUT_BUTTON_PRESSED, DESKTOP_CONTROL_SELECT)
              && next_is(PAL_INPUT_BUTTON_RELEASED, DESKTOP_CONTROL_SELECT)
              && next_touch(PAL_INPUT_TOUCH_MOVE, 9u, 9u) && empty());

    motion(-50.0f, 10000.0f);
    release(10000.0f, -3.0f);
    check("positions clamp to the display; release outside still ends",
          next_touch(PAL_INPUT_TOUCH_MOVE, 0u,
                     (uint16_t)(DESKTOP_DISPLAY_HEIGHT - 1u))
              && next_touch(PAL_INPUT_TOUCH_UP,
                            (uint16_t)(DESKTOP_DISPLAY_WIDTH - 1u), 0u)
              && empty());

    press((float)DESKTOP_DISPLAY_WIDTH, 5.0f);
    motion(10.0f, 10.0f);
    release(10.0f, 10.0f);
    check("press outside the display is ignored, also when dragged in",
          empty());
    press(10.0f, 10.0f);
    check("  next press starts a gesture",
          next_touch(PAL_INPUT_TOUCH_DOWN, 10u, 10u) && empty());
    release(10.0f, 10.0f);
    drain();

    mouse_button(true, SDL_BUTTON_RIGHT, 10.0f, 10.0f);
    mouse_button(false, SDL_BUTTON_RIGHT, 10.0f, 10.0f);
    check("other mouse buttons are ignored", empty());

    motion(20.0f, 20.0f);
    check("motion without a held button is ignored", empty());
}

static void test_touch_cancel(void) {
    restart(nullptr);

    press(10.0f, 10.0f);
    window_event(SDL_EVENT_WINDOW_FOCUS_LOST);
    motion(20.0f, 20.0f);
    release(20.0f, 20.0f);
    check("focus loss cancels; no move or up from that gesture",
          next_touch(PAL_INPUT_TOUCH_DOWN, 10u, 10u)
              && next_is(PAL_INPUT_TOUCH_CANCEL, DESKTOP_CONTROL_TOUCH)
              && empty());
    press(30.0f, 30.0f);
    check("  a fresh press after release starts a new gesture",
          next_touch(PAL_INPUT_TOUCH_DOWN, 30u, 30u) && empty());

    window_event(SDL_EVENT_WINDOW_MOUSE_LEAVE);
    press(31.0f, 31.0f);
    check("leaving the window uncaptured cancels and suppresses",
          next_is(PAL_INPUT_TOUCH_CANCEL, DESKTOP_CONTROL_TOUCH) && empty());

    /* The release happened while unfocused and was never delivered; SDL's
     * mouse state now reports the button up. */
    window_event(SDL_EVENT_WINDOW_FOCUS_GAINED);
    press(32.0f, 32.0f);
    check("regaining focus with the button up lifts suppression",
          next_touch(PAL_INPUT_TOUCH_DOWN, 32u, 32u) && empty());

    window_event(SDL_EVENT_WINDOW_FOCUS_LOST);
    window_event(SDL_EVENT_WINDOW_FOCUS_LOST);
    check("only one cancel per gesture",
          next_is(PAL_INPUT_TOUCH_CANCEL, DESKTOP_CONTROL_TOUCH) && empty());
}

static void test_overflow(void) {
    restart(nullptr);

    key(SDL_SCANCODE_RETURN, true, false, SDL_KMOD_NONE);
    key(SDL_SCANCODE_1, true, false, SDL_KMOD_NONE);
    press(10.0f, 10.0f);
    drain();

    for (uint32_t index = 0u; index < DESKTOP_INPUT_QUEUE_CAPACITY; ++index) {
        tap(SDL_SCANCODE_DOWN);
    }
    check("queue holds its full capacity",
          input.count == DESKTOP_INPUT_QUEUE_CAPACITY);
    tap(SDL_SCANCODE_DOWN);

    bool ok = next_is(PAL_INPUT_OVERFLOW, 0u)
              && next_value(VALUE_0, DESKTOP_INPUT_VALUE_STEP);
    for (uint32_t index = 1u; index < DESKTOP_INPUT_PROGRAMMABLE_COUNT;
         ++index) {
        ok = ok && next_value((PalControlId)(VALUE_0 + index), 0u);
    }
    check("overflow: history discarded, marker, then every value",
          ok && empty());

    motion(20.0f, 20.0f);
    release(20.0f, 20.0f);
    check("  interrupted gesture sends no move or up", empty());
    press(21.0f, 21.0f);
    check("  next press after release starts with down",
          next_touch(PAL_INPUT_TOUCH_DOWN, 21u, 21u) && empty());

    key(SDL_SCANCODE_RETURN, false, false, SDL_KMOD_NONE);
    check("  button held across the reset: release not reported", empty());
    key(SDL_SCANCODE_RETURN, true, false, SDL_KMOD_NONE);
    check("  next press is a new interaction",
          next_is(PAL_INPUT_BUTTON_PRESSED, DESKTOP_CONTROL_SELECT) && empty());

    for (uint32_t index = 0u; index <= 2u * DESKTOP_INPUT_QUEUE_CAPACITY;
         ++index) {
        tap(SDL_SCANCODE_DOWN);
    }
    check("another loss restarts the sequence with a new marker",
          next_is(PAL_INPUT_OVERFLOW, 0u));
}

static void test_fifo_order(void) {
    restart(nullptr);

    key(SDL_SCANCODE_ESCAPE, true, false, SDL_KMOD_NONE);
    wheel(-1, false);
    press(1.0f, 2.0f);
    key(SDL_SCANCODE_2, true, false, SDL_KMOD_NONE);
    release(1.0f, 2.0f);
    key(SDL_SCANCODE_ESCAPE, false, false, SDL_KMOD_NONE);
    check("mixed events come out in arrival order",
          next_is(PAL_INPUT_BUTTON_PRESSED, DESKTOP_CONTROL_BACK)
              && next_rotation(1) && next_touch(PAL_INPUT_TOUCH_DOWN, 1u, 2u)
              && next_value((PalControlId)(VALUE_0 + 1u),
                            DESKTOP_INPUT_VALUE_STEP)
              && next_touch(PAL_INPUT_TOUCH_UP, 1u, 2u)
              && next_is(PAL_INPUT_BUTTON_RELEASED, DESKTOP_CONTROL_BACK)
              && empty());

    /* Wraps the ring buffer several times. */
    bool ok = true;
    for (int32_t round = 0; round < 3 * (int32_t)DESKTOP_INPUT_QUEUE_CAPACITY;
         ++round) {
        wheel(-(round % 7) - 1, false);
        ok = ok && next_rotation((round % 7) + 1);
    }
    check("ring buffer wraps without reordering", ok && empty());
}

/* A 640x560 target letterboxes the 320x240 display at scale 2 with 40-pixel
 * bars above and below, as a resized window would. */
static void test_scaled_window(void) {
    SDL_Surface* surface = SDL_CreateSurface(640, 560, SDL_PIXELFORMAT_RGBA32);
    SDL_Renderer* renderer =
        surface != nullptr ? SDL_CreateSoftwareRenderer(surface) : nullptr;
    bool ready = renderer != nullptr
                 && SDL_SetRenderLogicalPresentation(
                     renderer, DESKTOP_DISPLAY_WIDTH, DESKTOP_DISPLAY_HEIGHT,
                     SDL_LOGICAL_PRESENTATION_LETTERBOX);
    check("software renderer with logical presentation", ready);
    if (!ready) {
        (void)printf("  %s\n", SDL_GetError());
        return;
    }

    restart(renderer);
    press(100.0f, 30.0f);
    release(100.0f, 30.0f);
    check("press on the letterbox bar is outside the display", empty());

    press(101.0f, 91.0f);
    motion(639.0f, 559.0f);
    release(0.0f, 0.0f);
    check("window positions map to logical display pixels",
          next_touch(PAL_INPUT_TOUCH_DOWN, 50u, 25u)
              && next_touch(PAL_INPUT_TOUCH_MOVE,
                            (uint16_t)(DESKTOP_DISPLAY_WIDTH - 1u),
                            (uint16_t)(DESKTOP_DISPLAY_HEIGHT - 1u))
              && next_touch(PAL_INPUT_TOUCH_UP, 0u, 0u) && empty());

    SDL_DestroyRenderer(renderer);
    SDL_DestroySurface(surface);
}

static void test_pump_and_quit(void) {
    restart(nullptr);
    check("no quit requested initially", !desktop_input_quit_requested(&input));

    SDL_Event event    = {0};
    event.type         = SDL_EVENT_KEY_DOWN;
    event.key.scancode = SDL_SCANCODE_ESCAPE;
    event.key.down     = true;
    bool pushed        = SDL_PushEvent(&event);
    event              = (SDL_Event){0};
    event.type         = SDL_EVENT_QUIT;
    pushed             = pushed && SDL_PushEvent(&event);

    desktop_input_pump(&input);
    check("pump drains SDL events into the queue",
          pushed && next_is(PAL_INPUT_BUTTON_PRESSED, DESKTOP_CONTROL_BACK)
              && empty());
    check("SDL quit event is reported", desktop_input_quit_requested(&input));
    check("null input reports no quit", !desktop_input_quit_requested(nullptr));
}

int main(void) {
    if (!SDL_Init(SDL_INIT_EVENTS)) {
        (void)printf("SDL_Init failed: %s\n", SDL_GetError());
        return EXIT_FAILURE;
    }

    test_initial_sampling();
    test_poll_arguments();
    test_buttons();
    test_encoder();
    test_programmable_values();
    test_touch();
    test_touch_cancel();
    test_overflow();
    test_fifo_order();
    test_scaled_window();
    test_pump_and_quit();

    SDL_Quit();
    (void)printf("\n%u failure(s)\n", failures);
    return failures == 0u ? EXIT_SUCCESS : EXIT_FAILURE;
}
