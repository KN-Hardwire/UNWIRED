#include <stdio.h>
#include "pico/stdlib.h"

#define PIN_RST 2
#define PIN_DAT 3
#define PIN_CS 4
#define PIN_STB 5

#define SWITCH_ON_US 10
#define SWITCH_OFF_US 100
#define RESTART_TEST_MS 5000

// 6 = X0, 7 = X1, 8 = X2, 9 = X4, 10 = X8
// 11 = Y0, 12 = Y1, 13 = Y2, 14 = Y4
const uint8_t short_test_pins_x[]  = {6, 7, 8, 9, 10};
const uint8_t short_test_ports_x[] = {0, 1, 2, 4, 8};
const uint8_t short_test_pins_y[]  = {11, 12, 13, 14};
const uint8_t short_test_ports_y[] = {0, 1, 2, 4};

uint32_t passed = 0;
uint32_t failed = 0;

void matrix_init(void) {
    const uint8_t pins[] = {PIN_RST, PIN_DAT, PIN_CS, PIN_STB};
    for (uint8_t index = 0; index < count_of(pins); ++index) {
        gpio_init(pins[index]);
        gpio_set_dir(pins[index], GPIO_OUT);
        gpio_put(pins[index], 0);
    }
}

void matrix_reset(void) {
    gpio_put(PIN_RST, 1);
    sleep_us(1);
    gpio_put(PIN_RST, 0);
    sleep_us(1);
}

void matrix_set_switch(uint8_t port_Y, uint8_t port_X, bool state) {
    uint8_t sw_addr = (((port_Y & 0x07) << 4) | (port_X & 0x0F));

    for (int8_t addr_bit = 6; addr_bit >= 0; --addr_bit) {
        uint8_t curr_bit = ((sw_addr >> addr_bit) & 0x01);
        gpio_put(PIN_DAT, curr_bit);
        sleep_us(1);
        gpio_put(PIN_CS, 1);
        sleep_us(1);
        gpio_put(PIN_CS, 0);
        sleep_us(1);
    }

    gpio_put(PIN_DAT, state);
    sleep_us(1);
    gpio_put(PIN_STB, 1);
    sleep_us(1);
    gpio_put(PIN_STB, 0);
    sleep_us(1);
}

void assert_switch(const char* description, bool actual, bool expected) {
    if (actual == expected) {
        printf("[PASS] %s\n", description);
        ++passed;
    } else {
        printf("[FAIL] %s ,expected: %d got: %d\n", description, expected,
               actual);
        ++failed;
    }
}

void short_test_pins_init(void) {
    for (uint8_t index_x = 0; index_x < count_of(short_test_pins_x);
         ++index_x) {
        gpio_init(short_test_pins_x[index_x]);
        gpio_set_dir(short_test_pins_x[index_x], GPIO_OUT);
        gpio_put(short_test_pins_x[index_x], 0);
    }

    for (uint8_t index_y = 0; index_y < count_of(short_test_pins_y);
         ++index_y) {
        gpio_init(short_test_pins_y[index_y]);
        gpio_set_dir(short_test_pins_y[index_y], GPIO_IN);
        gpio_pull_down(short_test_pins_y[index_y]);
    }
}

void short_test_run(void) {
    for (uint8_t index_y = 0; index_y < count_of(short_test_pins_y);
         ++index_y) {
        uint8_t pin_y  = short_test_pins_y[index_y];
        uint8_t port_y = short_test_ports_y[index_y];

        for (uint8_t index_x = 0; index_x < count_of(short_test_pins_x);
             ++index_x) {
            uint8_t pin_x  = short_test_pins_x[index_x];
            uint8_t port_x = short_test_ports_x[index_x];

            char desc[20];

            gpio_put(pin_x, 1);

            matrix_set_switch(port_y, port_x, 1);
            sleep_ms(SWITCH_ON_US);
            snprintf(desc, sizeof(desc), "Y%d-X%d ON", port_y, port_x);
            assert_switch(desc, gpio_get(pin_y), 1);

            matrix_set_switch(port_y, port_x, 0);
            sleep_ms(SWITCH_OFF_US);
            snprintf(desc, sizeof(desc), "Y%d-X%d OFF", port_y, port_x);
            assert_switch(desc, gpio_get(pin_y), 0);

            gpio_put(pin_x, 0);
        }
    }
}

void print_summary(void) {
    printf("Test done. Passed:%d Failed:%d\n", passed, failed);
    passed = 0;
    failed = 0;
}

int main() {
    stdio_init_all();
    matrix_init();
    matrix_reset();
    short_test_pins_init();

    while (true) {
        short_test_run();
        print_summary();

        sleep_ms(RESTART_TEST_MS);
    }
}