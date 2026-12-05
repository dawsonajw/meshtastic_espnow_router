#include <string.h>
#include <esp_log.h>
#include <esp_wifi.h>
#include <esp_mac.h>
#include <esp_now.h>
#include <esp_crc.h>
#include <esp_check.h>
#include <esp_err.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include <freertos/queue.h>
#include <inttypes.h>
#include "tasks/espnow_router.h"
#include "tasks/device_registry.h"
#include "tasks/mesh_format.h"
#include "board_endpoints.h"
#include "espnow_config.h"
#include "espnow_router_config.h"

extern QueueHandle_t mesh_send_queue;
extern QueueHandle_t espnow_send_queue;
extern QueueHandle_t espnow_recv_queue;
extern QueueHandle_t display_queue;
extern QueueHandle_t action_queue;

static const char *TAG = "espnow_router";

static esp_err_t build_announce_msg(send_packet_t *send_packet)
{
    ESP_RETURN_ON_FALSE(send_packet, ESP_ERR_INVALID_ARG, TAG, "%s: null argument", __func__);
    
    memset(send_packet, 0, sizeof(send_packet_t));
    size_t out_size = 0;
    
    ESP_RETURN_ON_ERROR(board_announce((announce_msg_t *) (send_packet->msg), sizeof(send_packet->msg), &out_size), TAG, "%s: build announce failed", __func__);

    memcpy(send_packet->dest_mac, BROADCAST_MAC, ESP_NOW_ETH_ALEN);
    send_packet->len = out_size;

    return ESP_OK;
}

static esp_err_t build_report_msg(report_msg_t report_msg, send_packet_t *send_packet){
    ESP_RETURN_ON_FALSE(send_packet, ESP_ERR_INVALID_ARG, TAG, "%s: null argument", __func__);
    
    memset(send_packet, 0, sizeof(send_packet_t));
    *(report_msg_t *) send_packet->msg =  report_msg;
    memcpy(send_packet->dest_mac, ROUTER_MAC, ESP_NOW_ETH_ALEN);
    send_packet->len = sizeof(report_msg);
    
    return ESP_OK;
}

static esp_err_t build_discover_msg(send_packet_t *send_packet)
{
    ESP_RETURN_ON_FALSE(send_packet, ESP_ERR_INVALID_ARG, TAG, "%s: null argument", __func__);
    
    memset(send_packet, 0, sizeof(send_packet_t));
    *send_packet->msg = MSG_DISCOVER;
    memcpy(send_packet->dest_mac, BROADCAST_MAC, ESP_NOW_ETH_ALEN);
    send_packet->len = sizeof(discover_msg_t);

    return ESP_OK;
}

/* WiFi should start before using ESPNOW */
void wifi_init(void)
{
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());
    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));
    ESP_ERROR_CHECK(esp_wifi_set_storage(WIFI_STORAGE_RAM));
    ESP_ERROR_CHECK(esp_wifi_set_mode(ESPNOW_WIFI_MODE));
    ESP_ERROR_CHECK(esp_wifi_start());
    ESP_ERROR_CHECK(esp_wifi_set_channel(ESPNOW_CHANNEL, WIFI_SECOND_CHAN_NONE));

#if CONFIG_ESPNOW_ENABLE_LONG_RANGE
    ESP_ERROR_CHECK(esp_wifi_set_protocol(ESPNOW_WIFI_IF, 
        WIFI_PROTOCOL_11B|WIFI_PROTOCOL_11G|WIFI_PROTOCOL_11N|WIFI_PROTOCOL_LR));
#endif
}

/* ESPNOW sending callback function */
void espnow_send_cb(const esp_now_send_info_t *tx_info, esp_now_send_status_t status)
{
    if (tx_info == NULL) {
        ESP_LOGE("espnow_send_cb", "Send cb arg error");
        return;
    }

    if (status == ESP_NOW_SEND_SUCCESS) {
        ESP_LOGI("espnow_send_cb", "Send success to " MACSTR, MAC2STR(tx_info->des_addr));
    } else {
        ESP_LOGW("espnow_send_cb", "Send failed to " MACSTR, MAC2STR(tx_info->des_addr));
    }
}

/* Parse ESPNOW data and extract state, sequence, magic number */
int espnow_data_parse(uint8_t *data, uint16_t data_len, 
                            uint8_t *state, uint16_t *seq, uint32_t *magic, uint8_t *from_router)
{
    espnow_data_t *buf = (espnow_data_t *)data;
    uint16_t crc, crc_cal = 0;

    if (data_len < sizeof(espnow_data_t)) {
        ESP_LOGE("espnow_data_parse", "Receive ESPNOW data too short, len:%d", data_len);
        return -1;
    }

    *state = buf->state;
    *seq = buf->seq_num;
    *magic = buf->magic;
    *from_router = buf->from_router;
    
    // Save the received CRC
    crc = buf->crc;
    
    // Zero out CRC field before calculating
    buf->crc = 0;
    
    // Calculate CRC over entire packet with CRC field set to 0
    crc_cal = esp_crc16_le(UINT16_MAX, (uint8_t const *)buf, data_len);

    if (crc_cal == crc) {
        buf->crc = crc;  // Restore CRC
        return buf->type;
    }

    ESP_LOGW("espnow_data_parse", "CRC mismatch! Calculated: 0x%04x, Received: 0x%04x, len: %d", 
             crc_cal, crc, data_len);
    buf->crc = crc;  // Restore CRC even on failure
    return -1;
}

/* ESPNOW receiving callback function */
void espnow_recv_cb(const esp_now_recv_info_t *recv_info, 
                          const uint8_t *data, int len)
{
    if(recv_info == NULL || data == NULL){
        ESP_LOGE(TAG, "%s: null argument", __func__);
        return;
    }
    
    recv_packet_t recv_packet;
    memset(&recv_packet, 0, sizeof(recv_packet_t));

    if(len < 0 || len < sizeof(espnow_data_t) || len > sizeof(recv_packet.packet)){
        ESP_LOGE(TAG, "%s: bad len", __func__);
        return;
    }

    memcpy(recv_packet.recv_mac, recv_info->src_addr, ESP_NOW_ETH_ALEN);
    recv_packet.rssi = recv_info->rx_ctrl->rssi;
    recv_packet.len = len;
    memcpy(recv_packet.packet, data, len);

    // Send recv_packet receive queue for processing
    if (xQueueSend(espnow_recv_queue, &recv_packet, 0) != pdTRUE) {
        ESP_LOGW("espnow_recv_cb", "Send receive queue fail");
    }
}

/* Prepare ESPNOW data to be sent */
void espnow_data_prepare(espnow_send_param_t *send_param)
{
    espnow_data_t *buf = (espnow_data_t *)send_param->buffer;

    assert(send_param->len >= sizeof(espnow_data_t));

    buf->type = send_param->unicast ? ESPNOW_DATA_UNICAST : ESPNOW_DATA_BROADCAST;
    buf->state = send_param->state;
    buf->seq_num = send_param->count;
    buf->magic = send_param->magic;
    buf->from_router = IS_ROUTER;
    buf->crc = 0;
    buf->crc = esp_crc16_le(UINT16_MAX, (uint8_t const *)buf, send_param->len);
}

/* Router task to receive ESPNOW data and forward to your existing queues */
void espnow_recv_task_router(void *pvParameter)
{
    recv_packet_t recv_packet;
    
    while (1) {
        // Receive recv_packet from queue
        if (xQueueReceive(espnow_recv_queue, &recv_packet, portMAX_DELAY) == pdTRUE) {
            uint8_t state;
            uint16_t seq;
            uint32_t magic;
            uint8_t from_router;
            
            int ret = espnow_data_parse(recv_packet.packet, recv_packet.len, &state, &seq, &magic, &from_router);

            if(ret == -1){
                ESP_LOGE(TAG, "%s: Receive error data or CRC mismatch", __func__);
            } else {
                ESP_LOGI(TAG, "%s: Receive %dth message from: "MACSTR", len: %d, Router: %d", __func__, seq, MAC2STR(recv_packet.recv_mac), recv_packet.len, from_router);

                /* Router only accept messages from devices*/
                if(!from_router){
                    
                    int payload_len = recv_packet.len - sizeof(espnow_data_t);

                    if(payload_len < 1){
                        ESP_LOGE(TAG, "%s: bad payload len", __func__);
                        continue;
                    }

                    uint8_t msg_type = *((espnow_data_t *)recv_packet.packet)->payload;

                    switch(msg_type){
                        case MSG_INVALID:
                            ESP_LOGE(TAG, "%s: invalid message type", __func__);
                            break;
                        case MSG_ANNOUNCE:
                        {
                            
                            if(payload_len < sizeof(announce_msg_t)){
                                ESP_LOGE(TAG, "%s: invalid announce message", __func__);
                                break;
                            }
                            announce_msg_t *ann = (announce_msg_t *)((espnow_data_t *)recv_packet.packet)->payload;
                            uint8_t ep_count = ann->ep_count;
                            if(payload_len < (sizeof(announce_msg_t) +  ep_count * sizeof(endpoint_desc_t))){
                                ESP_LOGE(TAG, "%s: invalid announce message", __func__);
                                break;
                            }

                            if(registry_update(recv_packet.recv_mac, (announce_msg_t *)((espnow_data_t *)recv_packet.packet)->payload, recv_packet.rssi) != ESP_OK){
                                ESP_LOGE(TAG, "%s: registry update failed", __func__);
                                break;
                            } else {
                                registry_log();
                            }

                            if (esp_now_is_peer_exist(recv_packet.recv_mac) == false) {
                                esp_now_peer_info_t peer;
                                memset(&peer, 0, sizeof(esp_now_peer_info_t));
                                peer.channel = ESPNOW_CHANNEL;
                                peer.ifidx = ESPNOW_WIFI_IF;
                                peer.encrypt = true;
                                memcpy(peer.lmk, CONFIG_ESPNOW_LMK, ESP_NOW_KEY_LEN);
                                memcpy(peer.peer_addr, recv_packet.recv_mac, ESP_NOW_ETH_ALEN);
                                if(esp_now_add_peer(&peer) != ESP_OK){
                                    ESP_LOGE(TAG, "%s: add peer failed", __func__);
                                    break;
                                }
                                ESP_LOGI(TAG, "%s: Added "MACSTR" to router peer list.", __func__, MAC2STR(recv_packet.recv_mac));
                            }

                            /* Temporary test command*/
                            
                            send_packet_t send_packet;
                            memset(&send_packet, 0, sizeof(send_packet));
                            cmd_msg_t cmd_msg;
                            memset(&cmd_msg, 0, sizeof(cmd_msg));
                            cmd_msg.msg_type = MSG_CMD;
                            cmd_msg.cmd = CMD_SET;
                            cmd_msg.ep_id = 0;
                            cmd_msg.has_arg = 0;
                            cmd_msg.value = 0;
                            *(cmd_msg_t *)send_packet.msg = cmd_msg;
                            memcpy(send_packet.dest_mac, recv_packet.recv_mac, ESP_NOW_ETH_ALEN);
                            send_packet.len = sizeof(cmd_msg);
                            if (xQueueSend(espnow_send_queue, &send_packet, 100 / portTICK_PERIOD_MS) != pdTRUE) {
                                ESP_LOGW(TAG, "%s: Send to espnow send queue fail", __func__);
                                break;
                            }
                            
                            break;
                        }
                        case MSG_CMD:
                        {
                            /* Device will never send an command message to router*/
                            ESP_LOGI(TAG, "%s: command message not supported on router", __func__);
                            break;
                        }
                        case MSG_REPORT:
                        {
                            if(payload_len < sizeof(report_msg_t)){
                                ESP_LOGE(TAG, "%s: invalid report message", __func__);
                                break;
                            }
                            const report_msg_t *report_msg = (report_msg_t *)((espnow_data_t *)recv_packet.packet)->payload;
                            ESP_LOGI(TAG, "%s: From " MACSTR " report_msg: .ep_id %d .ok %d .value %" PRId32, __func__, MAC2STR(recv_packet.recv_mac), report_msg->ep_id, report_msg->ok, report_msg->value);

                            endpoint_desc_t ep_desc;
                            memset(&ep_desc, 0, sizeof(ep_desc));

                            if(registry_get_ep_by_id(recv_packet.recv_mac, report_msg->ep_id, &ep_desc) != ESP_OK){
                                ESP_LOGW(TAG, "%s: unable to find device endpoint", __func__);
                            }

                            char txt_msg[MESH_MSG_SIZE];
                            if(mesh_format_mesh_txt_report(report_msg, &ep_desc, recv_packet.recv_mac, txt_msg, sizeof(txt_msg)) != ESP_OK){
                                ESP_LOGW(TAG, "%s: unable to form report text message", __func__);
                            }

                            if (xQueueSend(mesh_send_queue, txt_msg, 100 / portTICK_PERIOD_MS) != pdTRUE) {
                                ESP_LOGW(TAG, "%s: Send to espnow send queue fail", __func__);
                            }

                            break;
                        }
                        case MSG_DISCOVER:
                        {
                            /* Device will never send an discover message to router*/
                            ESP_LOGI(TAG, "%s: discover message not supported on router", __func__);
                            break;
                        }
                        default:
                            ESP_LOGE(TAG, "%s: invalid message type", __func__);
                            break;
                    }
                }
            }
        }
    }
}

/* Device task to receive ESPNOW data and forward to your existing queues */
void espnow_recv_task_device(void *pvParameter)
{
    recv_packet_t recv_packet;
    
    while (1) {
        // Receive recv_packet from queue
        if (xQueueReceive(espnow_recv_queue, &recv_packet, portMAX_DELAY) == pdTRUE) {
            uint8_t state;
            uint16_t seq;
            uint32_t magic;
            uint8_t from_router;
            
            int ret = espnow_data_parse(recv_packet.packet, recv_packet.len, &state, &seq, &magic, &from_router);

            if(ret == -1){
                ESP_LOGE(TAG, "%s: Receive error data or CRC mismatch", __func__);
            } else {
                ESP_LOGI(TAG, "%s: Receive %dth message from: "MACSTR", len: %d, Router: %d", __func__, seq, MAC2STR(recv_packet.recv_mac), recv_packet.len, from_router);
                
                /* Devices only accept messages from their router*/
                if(from_router && memcmp(recv_packet.recv_mac, ROUTER_MAC, ESP_NOW_ETH_ALEN) ==0){
                    
                    int payload_len = recv_packet.len - sizeof(espnow_data_t);

                    if(payload_len < 1){
                        ESP_LOGE(TAG, "%s: bad len", __func__);
                        continue;
                    }

                    uint8_t msg_type = *((espnow_data_t *)recv_packet.packet)->payload;

                    switch(msg_type){
                        case MSG_INVALID:
                            ESP_LOGE(TAG, "%s: invalid message type", __func__);
                            break;
                        case MSG_ANNOUNCE:
                            /* Router will never send an announce message to a device */
                            break;
                        case MSG_CMD:
                        {
                            // After receiving command from router, reply with report
                            if(payload_len < sizeof(cmd_msg_t)){
                                ESP_LOGE(TAG, "%s: invalid command message", __func__);
                                break;
                            }
                            send_packet_t send_packet;
                            report_msg_t report_msg;
                            const cmd_msg_t *cmd_msg = (cmd_msg_t *)((espnow_data_t *)recv_packet.packet)->payload;

                            if(board_handle_cmd(cmd_msg, &report_msg) != ESP_OK){
                                ESP_LOGW(TAG, "%s: Handle cmd message failed", __func__);
                            }
                            if(build_report_msg(report_msg, &send_packet) != ESP_OK){
                                ESP_LOGW(TAG, "%s: Build report message failed", __func__);
                                break;
                            }
                            if (xQueueSend(espnow_send_queue, &send_packet, 100 / portTICK_PERIOD_MS) != pdTRUE) {
                                ESP_LOGW(TAG, "%s: Send to espnow send queue fail", __func__);
                            }

                            break;
                        }
                        case MSG_REPORT:
                            ESP_LOGI(TAG, "%s: report message not supported", __func__);
                            break;
                        case MSG_DISCOVER:
                        {
                            // After receiving discover from router, broadcast announce message once
                            send_packet_t send_packet;
                            if(build_announce_msg(&send_packet) != ESP_OK){
                                ESP_LOGW(TAG, "%s: Build announce message failed", __func__);
                                break;
                            }

                            if (xQueueSend(espnow_send_queue, &send_packet, 100 / portTICK_PERIOD_MS) != pdTRUE) {
                                ESP_LOGW(TAG, "%s: Send to espnow send queue fail", __func__);
                                break;
                            }
                            char msg_data[BUF_SIZE];
                            snprintf(msg_data, sizeof(msg_data), "DISCOVER_MSG Recv; ANNOUNCE_MSG queued");

                            if (xQueueSend(display_queue, msg_data, 100 / portTICK_PERIOD_MS) != pdTRUE) {
                                ESP_LOGW(TAG, "%s: Send to display queue fail", __func__);
                            }

                            break;
                        }
                        default:
                            ESP_LOGE(TAG, "%s: invalid message type", __func__);
                            break;
                    }
                }
            }
        }
    }
}

/* Router task to send ESPNOW data from queue */
void espnow_send_task_router(void *pvParameter)
{
    espnow_send_param_t *send_param = (espnow_send_param_t *)pvParameter;
    // After turning on, add discover broadcast to send queue
    send_packet_t send_packet;
    if(build_discover_msg(&send_packet) != ESP_OK){
        ESP_LOGW(TAG, "%s: Build discover message failed", __func__);
    }
    else{
        if (xQueueSend(espnow_send_queue, &send_packet, 100 / portTICK_PERIOD_MS) != pdTRUE) {
            ESP_LOGW(TAG, "%s: Send to espnow send queue fail", __func__);
        }
    }
    
    while (1) {
        // Wait for messages from your existing espnow_send_queue
        if (xQueueReceive(espnow_send_queue, &send_packet, portMAX_DELAY) == pdTRUE) {
            
            if(send_packet.len <= 0 || send_packet.len > sizeof(send_packet.msg)){
                ESP_LOGE(TAG, "%s: bad len", __func__);
                continue;
            }
            
            // Update send parameters
            send_param->len = sizeof(espnow_data_t) + send_packet.len;
            memcpy(send_param->buffer + sizeof(espnow_data_t), send_packet.msg, send_packet.len);
            send_param->count++;
            memcpy(send_param->dest_mac, send_packet.dest_mac, ESP_NOW_ETH_ALEN);
            send_param->unicast = memcmp(send_packet.dest_mac, BROADCAST_MAC, ESP_NOW_ETH_ALEN) != 0;
            espnow_data_prepare(send_param);

            if (esp_now_send(send_param->dest_mac, send_param->buffer, send_param->len) != ESP_OK) {
                ESP_LOGE(TAG, "%s: Send error", __func__);
            }
            else{
                 ESP_LOGI(TAG, "%s: Sent message to "MACSTR" message %d", __func__, MAC2STR(send_param->dest_mac), send_param->count);
            }
            vTaskDelay(send_param->delay / portTICK_PERIOD_MS); 
        }
    }
}

/* Device task to send ESPNOW data from queue */
void espnow_send_task_device(void *pvParameter)
{
    espnow_send_param_t *send_param = (espnow_send_param_t *)pvParameter;

    // After turning on, add announce broadcast to send queue
    send_packet_t send_packet;
    if(build_announce_msg(&send_packet) != ESP_OK){
        ESP_LOGW(TAG, "%s: Build announce message failed", __func__);
    }
    else{
        if (xQueueSend(espnow_send_queue, &send_packet, 100 / portTICK_PERIOD_MS) != pdTRUE) {
            ESP_LOGW(TAG, "%s: Send to espnow send queue fail", __func__);
        }
    }

    while (1) {
        // Wait for messages from your existing espnow_send_queue
        if (xQueueReceive(espnow_send_queue, &send_packet, portMAX_DELAY) == pdTRUE) {
            
            if(send_packet.len <= 0 || send_packet.len > sizeof(send_packet.msg)){
                ESP_LOGE(TAG, "%s: bad len", __func__);
                continue;
            }
            
            // Update send parameters
            send_param->len = sizeof(espnow_data_t) + send_packet.len;
            memcpy(send_param->buffer + sizeof(espnow_data_t), send_packet.msg, send_packet.len);
            send_param->count++;
            memcpy(send_param->dest_mac, send_packet.dest_mac, ESP_NOW_ETH_ALEN);
            send_param->unicast = memcmp(send_packet.dest_mac, BROADCAST_MAC, ESP_NOW_ETH_ALEN) != 0;
            espnow_data_prepare(send_param);

            if (esp_now_send(send_param->dest_mac, send_param->buffer, send_param->len) != ESP_OK) {
                ESP_LOGE(TAG, "%s: Send error", __func__);
            }
            else{
                 ESP_LOGI(TAG, "%s: Sent message to "MACSTR" message %d", __func__, MAC2STR(send_param->dest_mac), send_param->count);
            }
            vTaskDelay(send_param->delay / portTICK_PERIOD_MS); 
        }
    }
}

/* Deinitialize ESPNOW */
void espnow_deinit(espnow_send_param_t *send_param)
{
    esp_now_deinit();
    free(send_param->buffer);
    free(send_param);
    vQueueDelete(espnow_send_queue);
    vQueueDelete(espnow_recv_queue);
}

/* Initialize ESPNOW */
esp_err_t espnow_init(void)
{
    espnow_send_param_t *send_param;

    espnow_send_queue = xQueueCreate(10, sizeof(send_packet_t));
    if (espnow_send_queue == NULL) {
        ESP_LOGE("espnow_init", "Create send queue fail");
        return ESP_FAIL;
    }

    espnow_recv_queue = xQueueCreate(10, sizeof(recv_packet_t));
    if (espnow_recv_queue == NULL) {
        ESP_LOGE("espnow_init", "Create receive queue fail");
        vQueueDelete(espnow_send_queue);
        return ESP_FAIL;
    }

    /* Initialize ESPNOW and register sending and receiving callback function. */
    ESP_ERROR_CHECK(esp_now_init());
    ESP_ERROR_CHECK(esp_now_register_send_cb(espnow_send_cb));
    ESP_ERROR_CHECK(esp_now_register_recv_cb(espnow_recv_cb));

    /* Set primary master key. */
    ESP_ERROR_CHECK(esp_now_set_pmk((uint8_t *)CONFIG_ESPNOW_PMK));

    /* Add broadcast peer information to peer list. */
    esp_now_peer_info_t peer;
    memset(&peer, 0, sizeof(esp_now_peer_info_t));
    peer.channel = ESPNOW_CHANNEL;
    peer.ifidx = ESPNOW_WIFI_IF;
    peer.encrypt = false;
    memcpy(peer.peer_addr, BROADCAST_MAC, ESP_NOW_ETH_ALEN);
    ESP_ERROR_CHECK(esp_now_add_peer(&peer));
    
    // If Device, add Router to peer list
    if(!IS_ROUTER){
        peer.encrypt = true;
        memcpy(peer.lmk, CONFIG_ESPNOW_LMK, ESP_NOW_KEY_LEN);
        memcpy(peer.peer_addr, ROUTER_MAC, ESP_NOW_ETH_ALEN);
        ESP_ERROR_CHECK(esp_now_add_peer(&peer));
    }

    /* Initialize sending parameters. */
    send_param = malloc(sizeof(espnow_send_param_t));
    if (send_param == NULL) {
        ESP_LOGE("espnow_init", "Malloc send parameter fail");
        vQueueDelete(espnow_send_queue);
        vQueueDelete(espnow_recv_queue);
        esp_now_deinit();
        return ESP_FAIL;
    }
    memset(send_param, 0, sizeof(espnow_send_param_t));
    send_param->unicast = false;
    send_param->state = 0;
    send_param->magic = esp_random();
    send_param->count = 0;
    send_param->delay = ESPNOW_SEND_DELAY;
    send_param->len = sizeof(espnow_data_t);  // Start with header only
    send_param->buffer = malloc(ESP_NOW_MAX_DATA_LEN);  // Max ESP-NOW packet size
    if (send_param->buffer == NULL) {
        ESP_LOGE("espnow_init", "Malloc send buffer fail");
        free(send_param);
        vQueueDelete(espnow_send_queue);
        vQueueDelete(espnow_recv_queue);
        esp_now_deinit();
        return ESP_FAIL;
    }
    memcpy(send_param->dest_mac, "\xFF\xFF\xFF\xFF\xFF\xFF", ESP_NOW_ETH_ALEN);
    espnow_data_prepare(send_param);

    // Increase stack sizes to prevent overflow

    if(IS_ROUTER){
        xTaskCreate(espnow_send_task_router, "espnow_send_task", 4096, send_param, 4, NULL);
        xTaskCreate(espnow_recv_task_router, "espnow_recv_task", 4096, NULL, 4, NULL);
    }else{
        xTaskCreate(espnow_send_task_device, "espnow_send_task", 4096, send_param, 4, NULL);
        xTaskCreate(espnow_recv_task_device, "espnow_recv_task", 4096, NULL, 4, NULL);
    }

    return ESP_OK;
}
