#include <stdio.h>
#include <string.h>
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/queue.h"
#include "driver/gpio.h"
#include "driver/usb_serial_jtag.h"
#include "esp_log.h"
#include "cJSON.h"

#define BUF_SIZE (1024)

#define LED_GPIO           15
#define BUTTON_GPIO        9

static const char *TAG = "XIAO_JSON";

static QueueHandle_t gpio_evt_queue = NULL;

// ISR for button
static void IRAM_ATTR gpio_isr_handler(void* arg) {
    uint32_t gpio_num = (uint32_t) arg;
    xQueueSendFromISR(gpio_evt_queue, &gpio_num, NULL);
}

// -- LED Control
void set_led(bool on) {
    gpio_set_level(LED_GPIO, on ? 1 : 0);
}

uint8_t led_state;
void toggle_led(void) {
    led_state = !led_state;
    gpio_set_level(LED_GPIO, led_state);
}
// -- Handle JSON command
void handle_json_cmd(const char *payload) {
    cJSON *root = cJSON_Parse(payload);
    if (!root) return;

    cJSON *cmd = cJSON_GetObjectItem(root, "cmd");

    if (cJSON_IsString(cmd) && cmd->valuestring) {
        if (strcmp(cmd->valuestring, "set_led") == 0) {
            cJSON *state = cJSON_GetObjectItem(root, "state");
            if (cJSON_IsBool(state)) {
                set_led(cJSON_IsTrue(state));
            }
        } else if (strcmp(cmd->valuestring, "toggle_led") == 0) {
            toggle_led();
        }
    }
    cJSON_Delete(root);
}
static void usb_serial_jtag_task(void *arg) {
    // Configure USB SERIAL JTAG
    usb_serial_jtag_driver_config_t usb_serial_jtag_config = {
        .rx_buffer_size = BUF_SIZE,
        .tx_buffer_size = BUF_SIZE,
    };
    ESP_ERROR_CHECK(usb_serial_jtag_driver_install(&usb_serial_jtag_config));
    ESP_LOGI("usb_serial_jtag echo", "USB_SERIAL_JTAG init done");
    
    // Configure a temporary buffer for the incoming data
    uint8_t *data = (uint8_t *) malloc(BUF_SIZE);
    if (data == NULL) {
        ESP_LOGE("usb_serial_jtag echo", "no memory for data");
        return;
    }
    
    uint8_t read_buf[BUF_SIZE];          // Temporary read buffer
    char json_buf[BUF_SIZE];              // JSON accumulation buffer
    int json_idx = 0;                    // Current position in json_buf

    while (1) {
        int len = usb_serial_jtag_read_bytes(read_buf, sizeof(read_buf), 20 / portTICK_PERIOD_MS);
        if (len > 0) {
            // Process each received byte
            for (int i = 0; i < len; i++) {
                // Handle newline or carriage return (common line endings)
                if (read_buf[i] == '\n' || read_buf[i] == '\r') {
                    // Only process if we have data in buffer
                    if (json_idx > 0) {
                        json_buf[json_idx] = '\0';  // Null-terminate the JSON string
                        
                        ESP_LOGI(TAG, "Received: %s", json_buf);
                        
                        // Parse and process JSON
                        handle_json_cmd(json_buf);
                        
                        json_idx = 0;  // Reset buffer for next message
                    }
                } 
                // Handle regular characters
                else if (json_idx < (BUF_SIZE - 1)) {
                    json_buf[json_idx++] = read_buf[i];  // Add to buffer
                }
                // Handle buffer full without newline
                else {
                    ESP_LOGW(TAG, "Buffer full! Resetting");
                    json_idx = 0;  // Reset to prevent overflow
                }
            }
        }
        
        vTaskDelay(2 / portTICK_PERIOD_MS);  // Short delay to yield CPU
    }
}

static void gpio_task(void* arg) {
    uint32_t io_num;
    while (1) {
        if (xQueueReceive(gpio_evt_queue, &io_num, portMAX_DELAY)) {
            if (io_num == BUTTON_GPIO) {
                int level = gpio_get_level(BUTTON_GPIO);
                if (level == 0) { // Button pressed (assuming pull-up & active low)
                    ESP_LOGI(TAG, "Button pressed");

                    // Construct JSON
                    cJSON *root = cJSON_CreateObject();
                    cJSON_AddStringToObject(root, "button", "pressed");
                    char *msg = cJSON_PrintUnformatted(root);
                    printf("%s\n", msg);

                    cJSON_free(msg); // free string allocated by cJSON_PrintUnformatted
                    cJSON_Delete(root);
                }
            }
        }
    }
}

void app_main(void) {
    // Configure UART
    // const uart_config_t uart_config = {
    //     .baud_rate = UART_BAUD_RATE,
    //     .data_bits = UART_DATA_8_BITS,
    //     .parity    = UART_PARITY_DISABLE,
    //     .stop_bits = UART_STOP_BITS_1,
    //     .flow_ctrl = UART_HW_FLOWCTRL_DISABLE
    // };
    // uart_driver_install(UART_PORT_NUM, UART_BUFFER_SIZE, 0, 0, NULL, 0);
    // uart_param_config(UART_PORT_NUM, &uart_config);

    // Configure LED GPIO
    gpio_config_t io_conf = {
        .pin_bit_mask = (1ULL << LED_GPIO),
        .mode = GPIO_MODE_OUTPUT,
        .pull_up_en = GPIO_PULLUP_DISABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_DISABLE,
    };
    gpio_config(&io_conf);

    // Configure Button GPIO as input with interrupt
    gpio_config_t io_conf_btn = {
        .pin_bit_mask = (1ULL << BUTTON_GPIO),
        .mode = GPIO_MODE_INPUT,
        .pull_up_en = GPIO_PULLUP_ENABLE,
        .pull_down_en = GPIO_PULLDOWN_DISABLE,
        .intr_type = GPIO_INTR_NEGEDGE, // detect button press (falling edge)
    };
    gpio_config(&io_conf_btn);

    // Create a queue to handle gpio events
    gpio_evt_queue = xQueueCreate(10, sizeof(uint32_t));
    gpio_install_isr_service(0);
    gpio_isr_handler_add(BUTTON_GPIO, gpio_isr_handler, (void*) BUTTON_GPIO);

    // Start tasks
    xTaskCreate(usb_serial_jtag_task, "usb_serial_jtag_task", 4096, NULL, 10, NULL);
    xTaskCreate(gpio_task, "gpio_task", 2048, NULL, 10, NULL);

    ESP_LOGI(TAG, "Application started");
}
