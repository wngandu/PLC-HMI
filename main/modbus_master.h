#pragma once

#include <stdint.h>
#include <stdbool.h>
#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

// Modbus RTU master driver talking to the external PLC I/O module over RS485.
// Confirmed against the slave's own debug console and raw register dumps:
// Read Holding Registers (0x03) exposes exactly 5 registers - [0-3]=AI1-AI4,
// [4]=DI0-DI3 packed as bits 0-3 of one register (registers 5+ don't exist,
// they read back as 0 padding). K1-K4 relay state is read back with Read
// Coils (0x01, bit0=K1..bit3=K4) - its reply includes a trailing CRC,
// unlike the 0x03 replies. Coils are commanded with Write Single Coil
// (0x05). Baud is 9600 8N1.
#define MB_UART_BAUD_RATE   9600

#define MB_SLAVE_ADDR       0x01
#define MB_AI_COUNT         4
#define MB_DI_COUNT         4
#define MB_HOLDING_REG_COUNT (MB_AI_COUNT + 1)
#define MB_COIL_COUNT       4

typedef struct {
    uint16_t ai[MB_AI_COUNT];
    uint16_t di[MB_DI_COUNT];
    bool coil[MB_COIL_COUNT];
    bool link_ok;
} modbus_data_t;

void modbus_master_init(void);

void modbus_master_get_data(modbus_data_t *out);

// coil_index: 0=K1 ... 3=K4
esp_err_t modbus_write_coil(uint8_t coil_index, bool on);

#ifdef __cplusplus
}
#endif
