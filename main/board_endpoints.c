#include <driver/gpio.h>
#include <esp_check.h>
#include <esp_err.h>
#include "board_endpoints.h"
#include "protocol.h"
#include "espnow_router_config.h"

static const char *TAG = "board_endpoints";

#if(BOARD_TYPE == BASIC_LED_BOARD)
    // Define uart controlled GPIO pin; for now turns on LED 
    #define CONTROLLED_GPIO GPIO_NUM_27
    static const ep_local_config_t board_eps[] = {
        { .pin = CONTROLLED_GPIO, .ep_desc = {.ep_id = 0, .ep_type = EP_BINARY_ACTUATOR, 
            .unit = UNIT_NONE, .scale = 0, .name = "led"}},
    };
#else
    #error "Unknown BOARD_TYPE: set it in espnow_router_config.h"
#endif
#define BOARD_EP_COUNT(arr) (sizeof(arr) / sizeof((arr)[0]))

static int32_t board_ep_values[BOARD_EP_COUNT(board_eps)];

_Static_assert(BOARD_EP_COUNT(board_eps) <= ANNOUNCE_MAX_EPS, "board endpoints must be less than or equal to ANNOUNCE_MAX_EPS");

/* Returns the table index, or -1 if this board has no endpoint with that id */
static int board_get_index_by_id(uint8_t ep_id){

    for (int i = 0; i < board_ep_count(); i++){
        if (board_eps[i].ep_desc.ep_id == ep_id){
            return i;
        }
    }
    
    return -1;
}

esp_err_t board_init(void){

    for (int i = 0; i < board_ep_count(); i++) {
        ESP_RETURN_ON_FALSE(board_eps[i].ep_desc.ep_type != EP_INVALID &&
                        board_eps[i].ep_desc.ep_type < EP_TYPE_COUNT, ESP_ERR_INVALID_STATE, 
                        TAG, "%s: endpoint %d: invalid type %d", __func__, i, board_eps[i].ep_desc.ep_type);
        ESP_RETURN_ON_FALSE(board_eps[i].ep_desc.scale >= -9 && board_eps[i].ep_desc.scale <= 9, ESP_ERR_INVALID_ARG, TAG, "%s: invalid scale range", __func__);
        ESP_RETURN_ON_FALSE(board_eps[i].ep_desc.unit < UNIT_COUNT, ESP_ERR_INVALID_ARG, TAG, "%s: invalid unit type", __func__);
        for (int j = i + 1; j < board_ep_count(); j++) {
            ESP_RETURN_ON_FALSE(board_eps[i].ep_desc.ep_id != board_eps[j].ep_desc.ep_id, 
                ESP_ERR_INVALID_STATE, TAG, "%s: %d and %d have same ep_id.", __func__, i, j);
        }
    }
    
    for(int i = 0; i < board_ep_count(); i++ ) {
        switch (board_eps[i].ep_desc.ep_type){
            case EP_BINARY_SENSOR:
                return ESP_ERR_NOT_SUPPORTED;
            case EP_ANALOG_SENSOR:
                return ESP_ERR_NOT_SUPPORTED;
            case EP_BINARY_ACTUATOR:
                /* Configure controlled GPIO pin */
                ESP_RETURN_ON_ERROR(gpio_reset_pin(board_eps[i].pin), TAG, "%s: endpoint %d: pin %d not reset", __func__, i, board_eps[i].pin);
                /* Set the GPIO as a push/pull output */
                ESP_RETURN_ON_ERROR(gpio_set_direction(board_eps[i].pin, GPIO_MODE_OUTPUT), TAG, "%s: endpoint %d: pin %d direction not set", __func__, i, board_eps[i].pin);
                ESP_RETURN_ON_ERROR(gpio_set_level(board_eps[i].pin, 0), TAG, "%s: endpoint %d: pin %d level not set", __func__, i, board_eps[i].pin);
                board_ep_values[i] = 0;
                break;
            case EP_LEVEL_ACTUATOR:
                return ESP_ERR_NOT_SUPPORTED;
            default:
                return ESP_ERR_INVALID_STATE;
        }
    }

    return ESP_OK;
}

esp_err_t board_announce(announce_msg_t *ann, size_t buf_size, size_t *out_size){

    ESP_RETURN_ON_FALSE(ann && out_size, ESP_ERR_INVALID_ARG, TAG, "%s: null argument", __func__);
    
    size_t size_req = (sizeof(announce_msg_t) + board_ep_count() *sizeof(endpoint_desc_t));
    ESP_RETURN_ON_FALSE(buf_size >= size_req, ESP_ERR_INVALID_SIZE, TAG, "%s: buffer undersized", __func__);
    
    ann->msg_type = MSG_ANNOUNCE;
    ann->ep_count = board_ep_count();

    for(int i = 0; i < board_ep_count(); i++){
        ann->eps[i] = board_eps[i].ep_desc;
    }
    *out_size = size_req;

    return ESP_OK;
}

/* Look up the index; if it's negative, return ESP_ERR_NOT_FOUND; otherwise copy that entry and return ESP_OK */
esp_err_t board_get_ep_by_id(uint8_t ep_id, ep_local_config_t *out){

    ESP_RETURN_ON_FALSE(out, ESP_ERR_INVALID_ARG, TAG, "%s: null argument", __func__);

    int i = board_get_index_by_id(ep_id);
    if  (i < 0){
        return ESP_ERR_NOT_FOUND;
    } else {
        *out = board_eps[i];
        return ESP_OK;
    }
}

uint8_t  board_ep_count(void){
    
    return (uint8_t) BOARD_EP_COUNT(board_eps);
}

esp_err_t board_handle_cmd(const cmd_msg_t *cmd_msg, report_msg_t *report_msg){
    
    ESP_RETURN_ON_FALSE(cmd_msg && report_msg, ESP_ERR_INVALID_ARG, TAG, "%s: null argument", __func__);
    
    esp_err_t ret = ESP_OK;
    report_msg->msg_type = MSG_REPORT;
    report_msg->ep_id = cmd_msg->ep_id;
    report_msg->ok = 0;
    report_msg->value = 0;
    int ep_index = board_get_index_by_id(cmd_msg->ep_id);

    if(ep_index < 0){
        ESP_LOGW(TAG, "%s: unable to locate ep_id", __func__);
        return ESP_ERR_NOT_FOUND;
    }
    
    switch (board_eps[ep_index].ep_desc.ep_type){
        case EP_BINARY_SENSOR:
            report_msg->ok = 0;
            return ESP_ERR_NOT_SUPPORTED;
        case EP_ANALOG_SENSOR:
            return ESP_ERR_NOT_SUPPORTED;
        case EP_BINARY_ACTUATOR:

            switch(cmd_msg->cmd){
                case CMD_GET:
                {
                    report_msg->ok = 1;
                    report_msg->value = board_ep_values[ep_index];
                    break;
                }
                case CMD_SET:
                {
                    if(cmd_msg->has_arg){
                        ESP_RETURN_ON_FALSE((cmd_msg->value == 0 || cmd_msg->value == 1), ESP_ERR_INVALID_ARG, TAG, "%s: invalid cmd_msg value", __func__);
                        ret = gpio_set_level(board_eps[ep_index].pin, cmd_msg->value);
                        if(ret != ESP_OK){
                            ESP_LOGW(TAG, "%s: unable to set gpio pin %d to %d", __func__, board_eps[ep_index].pin, cmd_msg->value);
                        } else {
                            board_ep_values[ep_index] = cmd_msg->value;
                            report_msg->ok = 1;
                            report_msg->value = board_ep_values[ep_index];
                        }
                        break;
                    } else {
                        ret = gpio_set_level(board_eps[ep_index].pin, !board_ep_values[ep_index]);
                        if(ret != ESP_OK){
                            ESP_LOGW(TAG, "%s: unable to toggle gpio pin %d", __func__, board_eps[ep_index].pin);
                            break;
                        } else {
                            board_ep_values[ep_index] = !board_ep_values[ep_index];
                            report_msg->ok = 1;
                            report_msg->value = board_ep_values[ep_index];
                        }
                    }
                    break;
                }
                default:
                    ESP_LOGE(TAG, "%s: invalid command type", __func__);
                    ret = ESP_ERR_INVALID_STATE;
                    break;
            }
            break;
        case EP_LEVEL_ACTUATOR:
            return ESP_ERR_NOT_SUPPORTED;
        default:
            return ESP_ERR_INVALID_STATE;
    }
    
   return ret;
}