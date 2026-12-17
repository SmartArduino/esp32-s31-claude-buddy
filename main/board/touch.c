// SPDX-FileCopyrightText: 2026 SmartArduino
// SPDX-License-Identifier: Apache-2.0
// ST7102 TDDI touch for the DOIT ESPS31-DevKit, ported to C from
// SmartArduino/pxa-workspace (doit_s31_touch.h, doit_s31_board.cc).
//
// The ST7102 drives the display and senses touch with the same electrodes, so
// I2C traffic is only safe while the panel sits in its vertical front porch.
// Every transfer below waits for that window, measured from the RGB VSYNC.
#include "touch.h"
#include "display.h"
#include "doit_s31_config.h"

#include <string.h>
#include <driver/gpio.h>
#include <esp_attr.h>
#include <esp_log.h>
#include <esp_rom_sys.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/semphr.h>
#include <freertos/task.h>

static const char *TAG = "touch";

#define TOUCH_ADDR          0x55
#define TOUCH_BUS_HZ        400000u
#define TOUCH_MAX_SLOTS     10
#define TOUCH_REPORT_REG    0x10
#define TOUCH_REPORT_BYTES  (5 + TOUCH_MAX_SLOTS * 7)
#define TOUCH_TIMEOUT_MS    3
#define TOUCH_TASK_PRIO     8
#define TOUCH_QUEUE_LEN     32

typedef struct {
    uint32_t start_us, end_us, transfer_us;
} blank_window_t;

typedef struct {
    int16_t x, y;
    bool pressed;
} touch_event_t;

static i2c_master_bus_handle_t s_bus;
static i2c_master_dev_handle_t s_dev;
static esp_timer_handle_t s_window_timer;
static SemaphoreHandle_t s_window_ready;
static StaticSemaphore_t s_window_ready_storage;
static TaskHandle_t s_task;
static uint32_t s_used_frame;
static uint8_t s_slots;
static uint16_t s_range_w, s_range_h;

static portMUX_TYPE s_queue_lock = portMUX_INITIALIZER_UNLOCKED;
static touch_event_t s_queue[TOUCH_QUEUE_LEN];
static unsigned s_queue_head, s_queue_count;
static touch_event_t s_current;   // state reported to LVGL
static touch_event_t s_published; // last state pushed by the sampler

static uint32_t s_reads, s_window_misses, s_late_reads, s_bus_errors, s_invalid;

// ---------------------------------------------------------------------------
// VFP scheduling

static uint32_t read_time_us(size_t bytes)
{
    // Both address phases, ACK bits, register bytes and API overhead.
    return ((uint32_t)(bytes + 4) * 9u * 1000000u + TOUCH_BUS_HZ - 1) / TOUCH_BUS_HZ + 250;
}

static uint32_t receive_time_us(size_t bytes)
{
    return ((uint32_t)(bytes + 1) * 9u * 1000000u + TOUCH_BUS_HZ - 1) / TOUCH_BUS_HZ + 125;
}

static blank_window_t blank_window(uint32_t period_us, uint32_t transfer_us)
{
    const uint32_t start_guard_us = 200;
    const uint32_t end_guard_us = 150;
    const uint32_t blank_us = (uint32_t)((uint64_t)period_us * DOIT_S31_LCD_VFP / DOIT_S31_LCD_TOTAL_LINES);
    blank_window_t w = {0};
    if (blank_us < start_guard_us + end_guard_us) {
        return w;
    }
    const uint32_t remaining_us = blank_us - start_guard_us - end_guard_us;
    if (transfer_us > remaining_us) {
        return w;
    }
    const uint32_t extra_us = remaining_us - transfer_us;
    const uint32_t lead = extra_us < 150 ? start_guard_us : start_guard_us + extra_us - 150;
    w.start_us = period_us - blank_us + (lead < 900 ? lead : 900);
    w.end_us = period_us - end_guard_us;
    w.transfer_us = transfer_us;
    return w;
}

static bool window_allows(const blank_window_t *w, uint32_t age)
{
    return w->start_us && age >= w->start_us && age <= w->end_us && w->transfer_us <= w->end_us - age;
}

static uint32_t frame_period(uint32_t measured_us)
{
    // A late VSYNC interrupt changes the measured gap but not the LCD clock.
    const uint32_t guard_us = 1000;
    return (measured_us >= DOIT_S31_LCD_PERIOD_US - guard_us &&
            measured_us <= DOIT_S31_LCD_PERIOD_US + guard_us) ? DOIT_S31_LCD_PERIOD_US : 0;
}

static bool wait_blank(uint32_t transfer_us, uint32_t *ends_at_us)
{
    const int64_t deadline = esp_timer_get_time() + 100000;
    do {
        display_scan_t scan;
        display_scan_latest(&scan);
        const uint32_t period_us = frame_period(scan.period_us);
        if (!period_us || scan.frame == s_used_frame) {
            vTaskDelay(1);
            continue;
        }
        const blank_window_t w = blank_window(period_us, transfer_us);
        if (!w.start_us) {
            return false;
        }
        const uint32_t age = (uint32_t)esp_timer_get_time() - scan.timestamp_us;
        if (window_allows(&w, age)) {
            s_used_frame = scan.frame;
            if (ends_at_us) {
                *ends_at_us = scan.timestamp_us + w.end_us;
            }
            return true;
        }
        const uint32_t wait_us = age < w.start_us ? w.start_us - age : 0;
        if (wait_us >= 50 && s_window_timer && esp_timer_start_once(s_window_timer, wait_us) == ESP_OK) {
            if (xSemaphoreTake(s_window_ready, pdMS_TO_TICKS(35)) != pdTRUE) {
                (void)esp_timer_stop(s_window_timer);
            }
        } else if (!wait_us) {
            vTaskDelay(1);
        } else if (wait_us > 1500) {
            vTaskDelay(pdMS_TO_TICKS((wait_us - 500) / 1000));
        } else {
            esp_rom_delay_us(wait_us < 50 ? wait_us : 50);
        }
    } while (esp_timer_get_time() < deadline);
    return false;
}

static bool has_time(uint32_t ends_at_us, uint32_t cost_us)
{
    return (int32_t)(ends_at_us - (uint32_t)esp_timer_get_time()) >= (int32_t)cost_us;
}

static bool read_reg(uint16_t reg, uint8_t *out, size_t size)
{
    uint32_t ends_at_us;
    if (!wait_blank(read_time_us(size), &ends_at_us)) {
        ++s_window_misses;
        return false;
    }
    if (!has_time(ends_at_us, read_time_us(size))) {
        ++s_late_reads;
        return false;
    }
    // Protocol A: select the 16-bit register, STOP, then a separate read.
    const uint8_t address[2] = {(uint8_t)(reg >> 8), (uint8_t)reg};
    esp_err_t err = i2c_master_transmit(s_dev, address, sizeof(address), TOUCH_TIMEOUT_MS);
    esp_rom_delay_us(5);
    if (err != ESP_OK) {
        ++s_bus_errors;
        return false;
    }
    if (!has_time(ends_at_us, receive_time_us(size))) {
        ++s_late_reads;
        return false;
    }
    err = i2c_master_receive(s_dev, out, size, TOUCH_TIMEOUT_MS);
    esp_rom_delay_us(5);
    if (err != ESP_OK) {
        ++s_bus_errors;
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Controller bring-up

static bool wait_normal(uint8_t *status)
{
    const int64_t deadline = esp_timer_get_time() + 1000000;
    do {
        *status = 0xff;
        if (read_reg(1, status, 1)) {
            if (*status == 0) {
                return true;
            }
            if (*status != 1 && *status != 3 && *status != 5 && *status != 6) {
                return false;
            }
        }
        vTaskDelay(pdMS_TO_TICKS(20));
    } while (esp_timer_get_time() < deadline);
    return false;
}

static bool wake(uint8_t expected_status)
{
    if (expected_status != 3 && expected_status != 5 && expected_status != 6) {
        return false;
    }
    uint8_t previous = 0;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        uint8_t status, control;
        if (!read_reg(1, &status, 1) || status != expected_status ||
            !read_reg(2, &control, 1) || (control & ~0x20) != 0x02 ||
            (attempt && control != previous)) {
            return false;
        }
        previous = control;
    }
    // Clear PowerDown once, keep ProximityEnable, leave RESET clear.
    const uint8_t command[3] = {0, 2, (uint8_t)(previous & 0x20)};
    if (!wait_blank(read_time_us(sizeof(command)), NULL)) {
        return false;
    }
    const esp_err_t err = i2c_master_transmit(s_dev, command, sizeof(command), TOUCH_TIMEOUT_MS);
    esp_rom_delay_us(5);
    return err == ESP_OK;
}

static bool identify(void)
{
    uint8_t info[16] = {0}, chip = 0, caps = 0;
    for (unsigned attempt = 0; attempt < 3; ++attempt) {
        uint8_t repeat[16], chip2 = 0, caps2 = 0;
        if (read_reg(0, info, sizeof(info)) && info[1] == 0 &&
            read_reg(0, repeat, sizeof(repeat)) &&
            memcmp(info, repeat, 10) == 0 && memcmp(info + 12, repeat + 12, 4) == 0 &&
            read_reg(0xf4, &chip, 1) && chip && chip != 0xff &&
            read_reg(0xf0, &caps, 1) && (caps & 0x10) &&
            read_reg(0xf4, &chip2, 1) && chip2 == chip &&
            read_reg(0xf0, &caps2, 1) && caps2 == caps) {
            s_slots = info[9];
            s_range_w = (uint16_t)((info[5] & 0x3f) << 8 | info[6]);
            s_range_h = (uint16_t)((info[7] & 0x3f) << 8 | info[8]);
            if (!s_slots || s_slots > TOUCH_MAX_SLOTS || s_range_w < 2 || s_range_h < 2) {
                break;
            }
            ESP_LOGI(TAG, "ST7102 touch ready: chip=0x%02x FW=%02x range=%ux%u slots=%u",
                     chip, info[0], s_range_w, s_range_h, s_slots);
            return true;
        }
    }
    ESP_LOGW(TAG, "ST7102 touch identity invalid (status=0x%02x chip=0x%02x caps=0x%02x slots=%u)",
             info[1], chip, caps, info[9]);
    return false;
}

// ---------------------------------------------------------------------------
// Sampling

static uint8_t report_checksum(const uint8_t *bytes, size_t n)
{
    uint8_t sum = 0x5a;
    for (size_t i = 0; i < n; ++i) {
        sum = (uint8_t)(sum + bytes[i]);
        sum = (uint8_t)((sum << 1) | (sum >> 7));
    }
    return sum;
}

// 1: new coordinates in *ev, 0: nothing new, -1: read failed, -2: invalid
static int read_report(touch_event_t *ev)
{
    uint8_t bytes[TOUCH_REPORT_BYTES];
    memset(bytes, 0xff, sizeof(bytes));
    const size_t payload = 4 + (size_t)s_slots * 7;
    if (!read_reg(TOUCH_REPORT_REG, bytes, payload + 1)) {
        return -1;
    }
    const uint8_t status = bytes[0];
    if (status & (0x80 | 0x04)) {
        return -2; // shared reset request or unsupported proximity payload
    }
    const bool coordinates = (status & 0x08) != 0;
    if (report_checksum(bytes, coordinates ? payload : 4) != bytes[payload]) {
        return -2;
    }
    if (!coordinates) {
        return 0; // gesture/proximity or no new IRQ: not a release
    }
    ev->pressed = false;
    for (unsigned i = 0; i < s_slots; ++i) {
        const uint8_t *p = bytes + 4 + i * 7;
        if (!(p[0] & 0x80)) {
            continue;
        }
        const uint16_t x = (uint16_t)((p[0] & 0x3f) << 8 | p[1]);
        const uint16_t y = (uint16_t)((p[2] & 0x3f) << 8 | p[3]);
        if (x >= s_range_w || y >= s_range_h) {
            return -2;
        }
        if (!ev->pressed) { // first active slot drives the single LVGL pointer
            ev->x = (int16_t)((uint32_t)x * (DOIT_S31_LCD_WIDTH - 1) / (s_range_w - 1));
            ev->y = (int16_t)((uint32_t)y * (DOIT_S31_LCD_HEIGHT - 1) / (s_range_h - 1));
            ev->pressed = true;
        }
    }
    return 1;
}

static void publish(touch_event_t ev)
{
    if (!ev.pressed) {
        if (!s_published.pressed) {
            return;
        }
        ev.x = s_published.x;
        ev.y = s_published.y;
    } else if (s_published.pressed && ev.x == s_published.x && ev.y == s_published.y) {
        return;
    }
    s_published = ev;
    portENTER_CRITICAL(&s_queue_lock);
    if (s_queue_count) {
        touch_event_t *tail = &s_queue[(s_queue_head + s_queue_count - 1) % TOUCH_QUEUE_LEN];
        if (tail->pressed && ev.pressed) {
            *tail = ev; // coalesce moves, keep press/release edges
            portEXIT_CRITICAL(&s_queue_lock);
            return;
        }
    }
    if (s_queue_count == TOUCH_QUEUE_LEN) {
        s_queue_head = (s_queue_head + 1) % TOUCH_QUEUE_LEN;
        --s_queue_count;
    }
    s_queue[(s_queue_head + s_queue_count++) % TOUCH_QUEUE_LEN] = ev;
    portEXIT_CRITICAL(&s_queue_lock);
}

static void IRAM_ATTR touch_isr(void *arg)
{
    BaseType_t woken = pdFALSE;
    vTaskNotifyGiveFromISR((TaskHandle_t)arg, &woken);
    if (woken) {
        portYIELD_FROM_ISR();
    }
}

static void touch_task(void *arg)
{
    int64_t health_us = esp_timer_get_time();
    for (;;) {
        // INT is low while a latched report waits to be read.
        if (gpio_get_level(DOIT_S31_GPIO_TOUCH_INT)) {
            ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(5));
        }
        const int64_t now = esp_timer_get_time();
        if (now - health_us >= 30000000) {
            health_us = now;
            if (s_window_misses || s_bus_errors || s_invalid) {
                ESP_LOGI(TAG, "reads=%lu window_miss=%lu late=%lu bus_err=%lu invalid=%lu",
                         (unsigned long)s_reads, (unsigned long)s_window_misses,
                         (unsigned long)s_late_reads, (unsigned long)s_bus_errors,
                         (unsigned long)s_invalid);
            }
        }
        if (gpio_get_level(DOIT_S31_GPIO_TOUCH_INT)) {
            continue;
        }
        touch_event_t ev = {0};
        ++s_reads;
        const int rc = read_report(&ev);
        if (rc == 1) {
            publish(ev);
        } else if (rc == -2) {
            ++s_invalid;
        }
    }
}

static void window_timer_cb(void *arg)
{
    xSemaphoreGive((SemaphoreHandle_t)arg);
}

esp_err_t touch_init(void)
{
    s_window_ready = xSemaphoreCreateBinaryStatic(&s_window_ready_storage);
    const esp_timer_create_args_t timer_args = {
        .callback = window_timer_cb,
        .arg = s_window_ready,
        .dispatch_method = ESP_TIMER_TASK,
        .name = "touch_vfp",
    };
    if (esp_timer_create(&timer_args, &s_window_timer) != ESP_OK) {
        s_window_timer = NULL;
        ESP_LOGW(TAG, "VFP timer unavailable, using tick waits");
    }

    // The panel's SPI init is done and LCD_CS is high: I2C may own GPIO0/1 now.
    const i2c_master_bus_config_t bus_config = {
        .i2c_port = I2C_NUM_0,
        .sda_io_num = DOIT_S31_GPIO_I2C_SDA,
        .scl_io_num = DOIT_S31_GPIO_I2C_SCL,
        .clk_source = I2C_CLK_SRC_DEFAULT,
        .glitch_ignore_cnt = 7,
        .intr_priority = 2,
        .flags.enable_internal_pullup = true,
    };
    esp_err_t err = i2c_new_master_bus(&bus_config, &s_bus);
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "I2C bus: %s", esp_err_to_name(err));
        return err;
    }

    const gpio_config_t irq = {
        .pin_bit_mask = 1ULL << DOIT_S31_GPIO_TOUCH_INT,
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
    };
    gpio_config(&irq);
    if (!gpio_get_level(DOIT_S31_GPIO_SHARED_RESET) || !gpio_get_level(DOIT_S31_GPIO_LCD_CS_BOOT)) {
        ESP_LOGW(TAG, "shared reset or LCD_CS/BOOT is low; is BOOT held?");
        return ESP_ERR_INVALID_STATE;
    }

    bool ack = false;
    for (unsigned attempt = 0; attempt < 3 && !ack; ++attempt) {
        if (wait_blank(read_time_us(0), NULL)) {
            ack = i2c_master_probe(s_bus, TOUCH_ADDR, 30) == ESP_OK;
        }
    }
    if (!ack) {
        display_scan_t scan;
        display_scan_latest(&scan);
        ESP_LOGW(TAG, "ST7102 touch at 0x55 did not ACK in VFP (VSYNC period %lu us, expected %lu)",
                 (unsigned long)scan.period_us, (unsigned long)DOIT_S31_LCD_PERIOD_US);
        return ESP_ERR_NOT_FOUND;
    }

    const i2c_device_config_t dev_config = {
        .dev_addr_length = I2C_ADDR_BIT_LEN_7,
        .device_address = TOUCH_ADDR,
        .scl_speed_hz = TOUCH_BUS_HZ,
        .scl_wait_us = 1000, // a wedged transfer must free the bus within one window
    };
    err = i2c_master_bus_add_device(s_bus, &dev_config, &s_dev);
    if (err != ESP_OK) {
        return err;
    }

    uint8_t status = 0xff;
    if (!wait_normal(&status) && (!wake(status) || !wait_normal(&status))) {
        ESP_LOGW(TAG, "ST7102 touch not ready, status=0x%02x", status);
        return ESP_ERR_INVALID_RESPONSE;
    }
    if (!identify()) {
        return ESP_ERR_INVALID_RESPONSE;
    }

    if (xTaskCreatePinnedToCore(touch_task, "touch", 4096, NULL, TOUCH_TASK_PRIO, &s_task,
                                xPortGetCoreID()) != pdPASS) {
        return ESP_ERR_NO_MEM;
    }
    err = gpio_install_isr_service(ESP_INTR_FLAG_IRAM);
    if (err != ESP_OK && err != ESP_ERR_INVALID_STATE) {
        ESP_LOGW(TAG, "GPIO ISR service: %s (polling INT)", esp_err_to_name(err));
        return ESP_OK;
    }
    gpio_set_intr_type(DOIT_S31_GPIO_TOUCH_INT, GPIO_INTR_NEGEDGE);
    gpio_isr_handler_add(DOIT_S31_GPIO_TOUCH_INT, touch_isr, s_task);
    return ESP_OK;
}

i2c_master_bus_handle_t touch_i2c_bus(void)
{
    return s_bus;
}

static void indev_read(lv_indev_t *indev, lv_indev_data_t *data)
{
    bool more = false;
    portENTER_CRITICAL(&s_queue_lock);
    if (s_queue_count) {
        s_current = s_queue[s_queue_head];
        s_queue_head = (s_queue_head + 1) % TOUCH_QUEUE_LEN;
        --s_queue_count;
        more = s_queue_count > 0;
    }
    const touch_event_t ev = s_current;
    portEXIT_CRITICAL(&s_queue_lock);
    data->point.x = ev.x;
    data->point.y = ev.y;
    data->state = ev.pressed ? LV_INDEV_STATE_PRESSED : LV_INDEV_STATE_RELEASED;
    data->continue_reading = more;
}

void touch_register_lvgl(lv_display_t *display)
{
    lv_indev_t *indev = lv_indev_create();
    lv_indev_set_type(indev, LV_INDEV_TYPE_POINTER);
    lv_indev_set_display(indev, display);
    lv_indev_set_read_cb(indev, indev_read);
    lv_timer_set_period(lv_indev_get_read_timer(indev), 10);
}
