#include <string.h>
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include "driver/uart.h"
#include "qmsd_board.h"
#include "qmsd_utils.h"
#include "modbus_master.h"

#define TAG "MB-MASTER"

#define MB_UART_PORT        UART_NUM_1
#define MB_POLL_PERIOD_MS   1000
#define MB_TIMEOUT_MS       300

static SemaphoreHandle_t s_bus_lock;
static SemaphoreHandle_t s_data_lock;
static modbus_data_t s_data;

static uint16_t mb_crc16(const uint8_t *data, size_t len)
{
    return crc16tablefast((uint8_t *)data, len);
}

// Sends req, then reads back exactly resp_len bytes. This slave's Read Holding
// Registers replies (0x03) are missing their trailing CRC entirely (confirmed
// on real hardware - the reply consistently ends 2 bytes short, and waiting
// longer doesn't produce them), unlike the Write Single Coil echo which is a
// verbatim copy of what we sent, CRC included. Pass validate_crc=false for
// the read path.
static esp_err_t mb_transact(const uint8_t *req, size_t req_len, uint8_t *resp, size_t resp_len, bool validate_crc)
{
    uart_flush_input(MB_UART_PORT);
    uart_write_bytes(MB_UART_PORT, (const char *)req, req_len);
    uart_wait_tx_done(MB_UART_PORT, pdMS_TO_TICKS(MB_TIMEOUT_MS));

    int got = uart_read_bytes(MB_UART_PORT, resp, resp_len, pdMS_TO_TICKS(MB_TIMEOUT_MS));
    if (got != (int)resp_len) {
        ESP_LOGW(TAG, "short reply: got %d, want %u", got, (unsigned)resp_len);
        if (got > 0) {
            ESP_LOG_BUFFER_HEX_LEVEL(TAG, resp, got, ESP_LOG_WARN);
        }
        return ESP_ERR_TIMEOUT;
    }

    if (validate_crc) {
        uint16_t crc = mb_crc16(resp, resp_len - 2);
        if ((crc & 0xFF) != resp[resp_len - 2] || ((crc >> 8) & 0xFF) != resp[resp_len - 1]) {
            ESP_LOGW(TAG, "CRC mismatch on reply");
            return ESP_ERR_INVALID_CRC;
        }
    }
    return ESP_OK;
}

esp_err_t modbus_write_coil(uint8_t coil_index, bool on)
{
    if (coil_index >= MB_COIL_COUNT) {
        return ESP_ERR_INVALID_ARG;
    }

    uint8_t req[8] = {
        MB_SLAVE_ADDR, 0x05,
        0x00, coil_index,
        on ? 0xFF : 0x00, 0x00,
        0, 0
    };
    uint16_t crc = mb_crc16(req, 6);
    req[6] = crc & 0xFF;
    req[7] = (crc >> 8) & 0xFF;

    uint8_t resp[8];
    xSemaphoreTake(s_bus_lock, portMAX_DELAY);
    esp_err_t err = mb_transact(req, sizeof(req), resp, sizeof(resp), true);
    xSemaphoreGive(s_bus_lock);

    // A write-single-coil reply is the exact same 8 bytes echoed back.
    if (err == ESP_OK && memcmp(req, resp, sizeof(req)) != 0) {
        err = ESP_ERR_INVALID_RESPONSE;
    }

    // s_data.coil[] is left to the poll task's Read Coils result - the real
    // hardware state, confirmed within one poll cycle either way.
    if (err != ESP_OK) {
        ESP_LOGW(TAG, "write coil %d failed: %s", coil_index, esp_err_to_name(err));
    }
    return err;
}

// Caller must hold s_bus_lock. qty is bounded by the resp[] buffer below (max MB_HOLDING_REG_COUNT regs).
static esp_err_t mb_read_holding_regs(uint16_t start_addr, uint16_t qty, uint16_t *out)
{
    uint8_t req[8] = {
        MB_SLAVE_ADDR, 0x03,
        (start_addr >> 8) & 0xFF, start_addr & 0xFF,
        (qty >> 8) & 0xFF, qty & 0xFF,
        0, 0
    };
    uint16_t crc = mb_crc16(req, 6);
    req[6] = crc & 0xFF;
    req[7] = (crc >> 8) & 0xFF;

    // No trailing CRC on this slave's read replies - see mb_transact().
    uint8_t resp[3 + 2 * MB_HOLDING_REG_COUNT];
    size_t resp_len = 3 + 2 * qty;

    esp_err_t err = mb_transact(req, sizeof(req), resp, resp_len, false);
    if (err != ESP_OK) {
        return err;
    }
    if (resp[1] != 0x03 || resp[2] != qty * 2) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    for (uint16_t i = 0; i < qty; i++) {
        out[i] = ((uint16_t)resp[3 + 2 * i] << 8) | resp[4 + 2 * i];
    }
    return ESP_OK;
}

// Caller must hold s_bus_lock. qty must be <= 8 (single byte-count byte).
// Unlike the 0x03 replies, this slave's Read Coils reply does include a
// trailing CRC - confirmed on real hardware.
static esp_err_t mb_read_coils(uint16_t start_addr, uint16_t qty, bool *out)
{
    uint8_t req[8] = {
        MB_SLAVE_ADDR, 0x01,
        (start_addr >> 8) & 0xFF, start_addr & 0xFF,
        (qty >> 8) & 0xFF, qty & 0xFF,
        0, 0
    };
    uint16_t crc = mb_crc16(req, 6);
    req[6] = crc & 0xFF;
    req[7] = (crc >> 8) & 0xFF;

    uint8_t byte_count = (qty + 7) / 8;
    uint8_t resp[3 + 1 + 2];
    size_t resp_len = 3 + byte_count + 2;

    esp_err_t err = mb_transact(req, sizeof(req), resp, resp_len, true);
    if (err != ESP_OK) {
        return err;
    }
    if (resp[1] != 0x01 || resp[2] != byte_count) {
        return ESP_ERR_INVALID_RESPONSE;
    }
    for (uint16_t i = 0; i < qty; i++) {
        out[i] = (resp[3 + i / 8] >> (i % 8)) & 0x01;
    }
    return ESP_OK;
}

static void modbus_poll_task(void *arg)
{
    // regs[0-3]=AI1-AI4, regs[4]=DI0-DI3 packed as bits 0-3.
    uint16_t regs[MB_HOLDING_REG_COUNT];
    bool coils[MB_COIL_COUNT];
    while (1) {
        xSemaphoreTake(s_bus_lock, portMAX_DELAY);
        esp_err_t err = mb_read_holding_regs(0x0000, MB_HOLDING_REG_COUNT, regs);
        vTaskDelay(pdMS_TO_TICKS(10));
        esp_err_t coil_err = mb_read_coils(0x0000, MB_COIL_COUNT, coils);
        xSemaphoreGive(s_bus_lock);

        xSemaphoreTake(s_data_lock, portMAX_DELAY);
        s_data.link_ok = (err == ESP_OK);
        if (err == ESP_OK) {
            memcpy(s_data.ai, &regs[0], sizeof(s_data.ai));
            for (int i = 0; i < MB_DI_COUNT; i++) {
                s_data.di[i] = (regs[MB_AI_COUNT] >> i) & 0x01;
            }
        }
        if (coil_err == ESP_OK) {
            memcpy(s_data.coil, coils, sizeof(s_data.coil));
        } else {
            ESP_LOGW(TAG, "read coils failed: %s", esp_err_to_name(coil_err));
        }
        xSemaphoreGive(s_data_lock);

        vTaskDelay(pdMS_TO_TICKS(MB_POLL_PERIOD_MS));
    }
}

void modbus_master_get_data(modbus_data_t *out)
{
    xSemaphoreTake(s_data_lock, portMAX_DELAY);
    *out = s_data;
    xSemaphoreGive(s_data_lock);
}

void modbus_master_init(void)
{
#if !defined(RS485_TXD_PIN) || !defined(RS485_RXD_PIN) || !defined(RS485_RTS_PIN)
    ESP_LOGE(TAG, "Board has no RS485 pins defined");
#else
    s_bus_lock = xSemaphoreCreateMutex();
    s_data_lock = xSemaphoreCreateMutex();
    memset(&s_data, 0, sizeof(s_data));

    uart_config_t uart_config = {
        .baud_rate = MB_UART_BAUD_RATE,
        .data_bits = UART_DATA_8_BITS,
        .parity = UART_PARITY_DISABLE,
        .stop_bits = UART_STOP_BITS_1,
        .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
        .source_clk = UART_SCLK_APB,
    };
    ESP_ERROR_CHECK(uart_param_config(MB_UART_PORT, &uart_config));
    ESP_ERROR_CHECK(uart_set_pin(MB_UART_PORT, RS485_TXD_PIN, RS485_RXD_PIN, RS485_RTS_PIN, UART_PIN_NO_CHANGE));
    ESP_ERROR_CHECK(uart_driver_install(MB_UART_PORT, 256, 256, 0, NULL, 0));
    ESP_ERROR_CHECK(uart_set_mode(MB_UART_PORT, UART_MODE_RS485_HALF_DUPLEX));
    uart_flush(MB_UART_PORT);

    xTaskCreate(modbus_poll_task, "mb_poll", 3072, NULL, 5, NULL);
#endif
}
