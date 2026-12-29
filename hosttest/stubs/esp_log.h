// SPDX-FileCopyrightText: 2026 Anne Jan Brouwer
// SPDX-License-Identifier: MIT
// For the tests on the PC: what the port kit's badge_hid_drivers.c and
// hid-host's hid_gamepad.c ask of ESP-IDF's log.
#pragma once
#include "esp_err.h"
#define ESP_ERR_NOT_SUPPORTED   0x106
#define ESP_LOGE(...)           ((void)0)
#define ESP_LOGW(...)           ((void)0)
#define ESP_LOGI(...)           ((void)0)
#define ESP_LOGD(...)           ((void)0)
#define ESP_LOG_BUFFER_HEX(...) ((void)0)
#define esp_err_to_name(e)      ""
