// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
// (Relicensed from GPL-3.0-or-later to MIT by its author for this port.)
//
// USB mouse support through badge_hid (from konsool-HID). badge_hid keeps a
// running total of how far the mouse moved and which buttons are down;
// SDL_PumpEvents() (port/sdl12_events.c) asks for the changes. USB keyboards
// go straight into the BSP's input queue, like the built-in one.

#include "usb_mouse.h"

#include "badge_hid_host.h"
#include "bsp/input.h"
#include "bsp/power.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static char const TAG[] = "usb_mouse";

static volatile bool started;

static void usb_mouse_task(void* arg) {
    (void)arg;

    // Let the game get through its start before the USB host claims its share.
    vTaskDelay(pdMS_TO_TICKS(3000));

    esp_err_t err = bsp_power_set_usb_host_boost_enabled(true);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB host power failed: %s", esp_err_to_name(err));
        vTaskDelete(NULL);
        return;
    }

    QueueHandle_t input_queue = NULL;
    bsp_input_get_queue(&input_queue);
    err = badge_hid_init(input_queue);
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "USB HID host failed: %s", esp_err_to_name(err));
        bsp_power_set_usb_host_boost_enabled(false);
        vTaskDelete(NULL);
        return;
    }
    ESP_LOGI(TAG, "USB HID host started");
    started = true;
    vTaskDelete(NULL);
}

void usb_mouse_start(void) {
    // The HID host logs every report.
    esp_log_level_set("BADGE_HID_HOST", ESP_LOG_WARN);
    xTaskCreatePinnedToCore(usb_mouse_task, "oxc-usb", 4096, NULL, 4, NULL, 1);
}

bool usb_mouse_poll(int* dx, int* dy, int* wheel, uint8_t* buttons, uint8_t* changed) {
    static uint32_t sequence;
    static int      x, y, scroll;
    static bool     seen;

    if (!started) {
        return false;
    }
    badge_hid_state_t state;
    badge_hid_get_state(&state);
    if (!state.mouse_seen || state.sequence == sequence) {
        return false;
    }
    // Again, and now with the presses and releases, which this clears.
    badge_hid_take_state(&state, true, false);
    sequence = state.sequence;

    if (!seen) {
        // First report: start counting from here.
        ESP_LOGI(TAG, "Mouse connected: %s %s", state.manufacturer, state.product);
        x      = state.mouse_x;
        y      = state.mouse_y;
        scroll = state.mouse_scroll;
        seen   = true;
    }
    *dx      = state.mouse_x - x;
    *dy      = state.mouse_y - y;
    *wheel   = state.mouse_scroll - scroll;
    *buttons = state.mouse.buttons.val & 0x07;  // button1 left, button2 right, button3 middle
    *changed = (state.mouse_pressed | state.mouse_released) & 0x07;
    x        = state.mouse_x;
    y        = state.mouse_y;
    scroll   = state.mouse_scroll;
    return true;
}
