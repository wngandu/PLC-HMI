#include <stdio.h>
#include "string.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "qmsd_board.h"
#include "qmsd_utils.h"
#include "modbus_master.h"
#include "gui_dashboard.h"

#define TAG "PLC-HMI-MAIN"

#ifdef CONFIG_QMSD_GUI_LVGL_V7
#error "example not support lvgl 7 now"
#endif

void gui_user_init()
{
    gui_dashboard_create();
}

void app_main(void)
{
    modbus_master_init();

    gpio_install_isr_service(ESP_INTR_FLAG_SHARED);
    qmsd_board_config_t config = QMSD_BOARD_DEFAULT_CONFIG;
    config.gui.refresh_task.core = 1;
    qmsd_board_init(&config);
    printf("Fine qmsd!\r\n");
}