#include <stdio.h>
#include <string.h>
#include <driver/gpio.h>
#include <driver/i2c_master.h>
#include <driver/uart.h>
#include <esp_log.h>
#include <esp_system.h>
#include <esp_timer.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include "board_endpoints.h"
#include "device_registry.h"
#include "espnow_router.h"
#include "tasks/mesh_format.h"
#include "tasks/mesh_gateway.h"
#include "espnow_config.h"
#include "espnow_router_config.h"

static const char *TAG = "mesh_gateway";

extern QueueHandle_t mesh_send_queue;
extern QueueHandle_t espnow_send_queue;
extern QueueHandle_t display_queue;
extern QueueHandle_t action_queue;

// RTOS task function for receiving meshtastic messages and sending to both espnow and display queues
void mesh_recv_task(void *pvParameters) 
{
    // Receive data
    uint8_t data[BUF_SIZE];
    // Response over mesh if needed
    
    while (1) {
        // Read data from UART
        int len = 0;
        size_t uart_len = 0;
        if(uart_get_buffered_data_len(UART_PORT_NUM, &uart_len) != ESP_OK){
            ESP_LOGW(TAG, "%s: Unable to get uart buffer data", __func__);
        }
        
        if (uart_len > 0) {
            len = uart_read_bytes(UART_PORT_NUM, data, sizeof(data) - 1, 20 / portTICK_PERIOD_MS);

            if(len > 0){
                data[len] = '\0'; // Null-terminate the string
                ESP_LOGI(TAG, "%s: UART Received len: %d; Msg: %s", __func__, len, (char*)data);

                parsed_cmd_t parsed_cmd;
                char mesh_txt[MESH_MSG_SIZE] = "OK";
                esp_err_t ret = mesh_format_espnow_cmd((char *) data, &parsed_cmd);
                if(ret == ESP_ERR_INVALID_ARG){
                    ESP_LOGW(TAG, "%s: failed to parse text into command", __func__);
                    strlcpy(mesh_txt, "MALFORMED CMD\0", sizeof(mesh_txt));
                } else if (ret == ESP_OK){
                    /* Send the display message */
                        if (xQueueSend(display_queue, data, 100 / portTICK_PERIOD_MS) != pdTRUE) {
                            ESP_LOGW(TAG, "%s: Send to display queue fail", __func__);
                        }
                        
                        /* Format text into parsed command and handle errors */
                        uint8_t dest_mac[ESP_NOW_ETH_ALEN];
                        endpoint_desc_t ep_desc;
                        registry_log();
                        ret = registry_suffix_get_ep_by_name(parsed_cmd.dest_mac_alias, parsed_cmd.name, dest_mac, &ep_desc);

                        switch(ret){

                            case ESP_OK:
                            {
                                if((ep_desc.ep_type == EP_BINARY_SENSOR || ep_desc.ep_type == EP_ANALOG_SENSOR) && parsed_cmd.cmd == CMD_SET){
                                    strlcpy(mesh_txt, "SET SENSOR ERR\0", sizeof(mesh_txt));
                                    break;
                                }

                                /* Format command message*/
                                cmd_msg_t cmd_msg;
                                memset(&cmd_msg, 0, sizeof(cmd_msg));
                                cmd_msg.msg_type = MSG_CMD;
                                cmd_msg.cmd = parsed_cmd.cmd;
                                cmd_msg.ep_id = ep_desc.ep_id;
                                cmd_msg.has_arg = parsed_cmd.has_arg;
                                cmd_msg.value = parsed_cmd.value;

                                /* If commanded endpoint is on the router handle and creat report to send via mesh
                                * otherwise format send packet and send to appropriate device.
                                */
                                if(memcmp(dest_mac, ROUTER_MAC, ESP_NOW_ETH_ALEN) == 0){
                                    report_msg_t report_msg;
                                    board_handle_cmd(&cmd_msg, &report_msg);
                                    mesh_format_mesh_txt_report(&report_msg, &ep_desc, dest_mac, mesh_txt, sizeof(mesh_txt));
                                } else {
                                    if(espnow_queue_send_cmd(dest_mac, &cmd_msg) != ESP_OK){
                                        strlcpy(mesh_txt, "ESP_NOW SEND ERR\0", sizeof(mesh_txt));
                                    }
                                }
                                break;
                            }
                            case ESP_ERR_NOT_FOUND:
                            {
                                strlcpy(mesh_txt, "DEVICE/EP NOT FOUND\0", sizeof(mesh_txt));
                                break;
                            }
                            case ESP_ERR_INVALID_MAC:
                            {
                                strlcpy(mesh_txt, "MAC ALIAS NOT HEX \0", sizeof(mesh_txt));
                                break;
                            }
                            case ESP_ERR_INVALID_STATE:
                            {
                                strlcpy(mesh_txt, "DEVICE CONFIG ERR\0", sizeof(mesh_txt));
                                break;
                            }
                            case ESP_ERR_INVALID_RESPONSE:
                            {
                                strlcpy(mesh_txt, "AMBIGUIOUS MAC ALIAS\0", sizeof(mesh_txt));
                                break;
                            }
                            case ESP_ERR_INVALID_ARG:
                            {
                                strlcpy(mesh_txt, "INPUT ERR\0", sizeof(mesh_txt));
                                break;
                            }
                            default:
                            {
                                strlcpy(mesh_txt, "UKNOWN ERR\0", sizeof(mesh_txt));
                                break;
                            }
                        }
                }
                /* Send router report or error over mesh */
                if(strcmp(mesh_txt, "OK") != 0){
                    if (xQueueSend(mesh_send_queue, &mesh_txt, 100 / portTICK_PERIOD_MS) != pdTRUE) {
                        ESP_LOGW(TAG, "%s: Send to mesh send queue fail", __func__);
                    }
                }
            }
        }
        vTaskDelay(50);
    }
}

void mesh_send_task(void *pvParameters){

    uint8_t data[BUF_SIZE];

    while (1) {
        // Wait indefinitely for a message then write to UART to Meshtastic
        if (xQueueReceive(mesh_send_queue, &data, portMAX_DELAY) == pdTRUE) {
            ESP_LOGI("mesh_send_task", "msg: %s", (char *)data);
            uart_write_bytes(UART_PORT_NUM, (const char*) data, strlen((char *)data));
        }
        vTaskDelay(3000/portTICK_PERIOD_MS);
    }
}