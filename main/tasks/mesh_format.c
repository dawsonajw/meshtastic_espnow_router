#include <esp_check.h>
#include <esp_err.h>
#include <math.h>
#include <stdio.h>
#include "mesh_format.h"
#include "protocol.h"
#include "espnow_router_config.h"

#define UNIT_TXT_LEN 16

static const char *TAG = "mesh_format";

static const char *const units_table[UNIT_COUNT] = {
    [UNIT_NONE] = "",                     
    [UNIT_PERCENT] = "%",
    [UNIT_CELSIUS] = "C",
    [UNIT_FAHRENHEIT] = "F",
    [UNIT_VOLT] = "V",
    [UNIT_AMP] = "A",
    [UNIT_WATT] = "W",
    [UNIT_PASCAL] = "Pa",
    [UNIT_LUX] = "lx",
    [UNIT_METER] = "m",
    [UNIT_LITER] = "L",
    [UNIT_LITER_MIN] = "L/min",
    [UNIT_PPM] = "ppm",
    [UNIT_SECOND] = "s",
    [UNIT_DEGREE] = "deg",
    [UNIT_HERTZ] = "Hz"
};

static esp_err_t format_value_str(const int32_t value, const int8_t scale, unit_t unit, char *out_str, size_t buf_size){
    ESP_RETURN_ON_FALSE(out_str, ESP_ERR_INVALID_ARG, TAG, "%s: null argument", __func__);
    ESP_RETURN_ON_FALSE(scale >= -9 && scale <= 9, ESP_ERR_INVALID_ARG, TAG, "%s: invalid scale range", __func__);
    ESP_RETURN_ON_FALSE(unit < UNIT_COUNT, ESP_ERR_INVALID_ARG, TAG, "%s: invalid unit type", __func__);
    ESP_RETURN_ON_FALSE(units_table[unit], ESP_ERR_INVALID_ARG, TAG, "%s: invalid unit type", __func__);

    int64_t scale_factor = 1;

    for(int i = 0; i < abs(scale); i++){
        scale_factor *= 10;            
    }

    int64_t scaled_whole = 0;
    int64_t scaled_decimal = 0;

    const char *sign = (value < 0) ? "-" : "";

    if(scale >= 0){
        scaled_whole = llabs((int64_t)value) * scale_factor;

        int ret = snprintf(out_str, buf_size, "%s%" PRId64 "%s", sign, scaled_whole, units_table[unit]);
        if(ret < 0 || (size_t)ret >= buf_size){
            return ESP_ERR_INVALID_SIZE;
        }
    } else {
        scaled_whole = llabs((int64_t)value) / scale_factor;
        scaled_decimal = llabs((int64_t)value) % scale_factor;

        int ret = snprintf(out_str, buf_size, "%s%" PRId64 ".%0*" PRId64 "%s", sign, scaled_whole, abs(scale), scaled_decimal, units_table[unit]);
        if(ret < 0 || (size_t)ret >= buf_size){
            return ESP_ERR_INVALID_SIZE;
        }
    }
    
    return ESP_OK;
}

esp_err_t mesh_format_espnow_cmd(const char *txt_msg, parsed_cmd_t *cmd){
    /* txt_msg command is assumed to be on the form: 
    * <Short_Name>: !dest_mac_alias(4-12 digits).ep_name(1-10 characters)space[get/set]space[optional sign value(1-10 digits +)]
    * <Short_Name>: !list for router to list connected devices and endpoints
    * returns ESP_ERR_NOT_FOUND for "not a command, ignore"
    * returns ESP_ERR_INVALID_ARG for malformed command
    */

    ESP_RETURN_ON_FALSE(txt_msg && cmd, ESP_ERR_INVALID_ARG, TAG, "%s: null argument", __func__);

    char cmd_type_str[16];
    int num_char1 = -1;
    int num_char3 = -1;
    int num_char4 = -1;
    int32_t value = 0;
    /* Checks for router command first, currently list */
    int ret = sscanf(txt_msg, " %*4[^:]: %n!%15s %n", &num_char1, cmd_type_str, &num_char3);
    
    if(ret == 1 && num_char1 > 0 && txt_msg[num_char1] == '!' && strcasecmp(cmd_type_str, "list") == 0 && num_char3 > 0 && txt_msg[num_char3]  == '\0'){
        *cmd->dest_mac_alias = '\0';
        *cmd->name = '\0';
        cmd->mesh_cmd = MESH_CMD_LIST;
        cmd->cmd = CMD_INVALID;
        cmd->has_arg = false;
        cmd->value = value;

    } else{ /* Checks for endpoint command; return errors handled here */
        memset(cmd_type_str, 0, sizeof(cmd_type_str));
        num_char1 = -1;
        num_char3 = -1;
        num_char4 = -1;
        value = 0;
        ret = sscanf(txt_msg, " %*4[^:]: %n!%12[0-9a-fA-F].%9s %3s %n %"SCNd32" %n", &num_char1, cmd->dest_mac_alias, cmd->name, cmd_type_str, &num_char3, &value, &num_char4);
        
        if(!(num_char1 > 0 && txt_msg[num_char1] == '!')){
            return ESP_ERR_NOT_FOUND;
        }
        ESP_RETURN_ON_FALSE((ret == 3 && num_char3 > 0 && txt_msg[num_char3] == '\0')|| (ret == 4 && num_char4 > 0 && txt_msg[num_char4] == '\0'), ESP_ERR_INVALID_ARG, TAG, "%s: invalid number of arguments", __func__);
        ESP_RETURN_ON_FALSE(strlen(cmd->dest_mac_alias) >= 4, ESP_ERR_INVALID_ARG, TAG, "%s: invalid mac alias", __func__);
        ESP_RETURN_ON_FALSE(strcmp(cmd_type_str, "get") == 0 || strcmp(cmd_type_str, "set") == 0, ESP_ERR_INVALID_ARG, TAG, "%s: invalid command type", __func__);
        
        cmd->cmd = (strcmp(cmd_type_str, "get") == 0) ? CMD_GET : CMD_SET;
        ESP_RETURN_ON_FALSE((cmd->cmd == CMD_GET && ret == 3)||(cmd->cmd == CMD_SET), ESP_ERR_INVALID_ARG, TAG, "%s: get takes no value", __func__);
        cmd->mesh_cmd = MESH_CMD_EP;
        cmd->has_arg = (ret == 4);
        cmd->value = value;
    }
    
    return ESP_OK;
}

esp_err_t mesh_format_mesh_txt_report(const report_msg_t *report_msg, const endpoint_desc_t *ep_desc,
                                         const uint8_t *mac, char *txt_msg, size_t buf_size){
    
    ESP_RETURN_ON_FALSE(ep_desc && report_msg && mac && txt_msg, ESP_ERR_INVALID_ARG, TAG, "%s: null argument", __func__);
    ESP_RETURN_ON_FALSE(buf_size > 0, ESP_ERR_INVALID_SIZE, TAG, "%s: buffer size too small", __func__);
    ESP_RETURN_ON_FALSE(ep_desc->ep_type > 0 && ep_desc->ep_type < EP_TYPE_COUNT, ESP_ERR_INVALID_ARG, TAG, "%s: invalid endpoint type", __func__);

    const char *ok = (report_msg->ok == 1) ? "ok" : "err";
    int sp_ret;

    if(ep_desc->ep_type == EP_BINARY_SENSOR || ep_desc->ep_type == EP_BINARY_ACTUATOR){
        const char *bin_state = (report_msg->value >= 1) ? "on" : "off";

        sp_ret = snprintf(txt_msg, buf_size, "%02X%02X.%s %s %s", mac[4], mac[5], ep_desc->name, bin_state, ok);

    } else if(ep_desc->ep_type == EP_ANALOG_SENSOR || ep_desc->ep_type == EP_LEVEL_ACTUATOR){

        // Sized based on maximum value size (10 digits) + maximum scale size (10 digits) + sign (1) + unit (5) + padding(6)
        char value_str[64];
        esp_err_t ret = format_value_str(report_msg->value, ep_desc->scale, ep_desc->unit, value_str, sizeof(value_str));
        if( ret != ESP_OK){
            return ret;
        }
        sp_ret = snprintf(txt_msg, buf_size, "%02X%02X.%s %s %s", mac[4], mac[5], ep_desc->name, value_str, ok);

    } else{
        return ESP_ERR_NOT_SUPPORTED;
    }

    ESP_RETURN_ON_FALSE(sp_ret > 0 && (size_t)sp_ret < buf_size, ESP_ERR_INVALID_SIZE, TAG, "%s: buffer size too small", __func__);

    return ESP_OK;
}

esp_err_t mesh_format_list_ep(const endpoint_desc_t *ep_desc, char *txt_msg, size_t buf_size){
    ESP_RETURN_ON_FALSE(ep_desc && txt_msg, ESP_ERR_INVALID_ARG, TAG, "%s: null argument", __func__);
    ESP_RETURN_ON_FALSE(buf_size > 0, ESP_ERR_INVALID_SIZE, TAG, "%s: buffer size too small", __func__);
    ESP_RETURN_ON_FALSE(ep_desc->ep_type > 0 && ep_desc->ep_type < EP_TYPE_COUNT, ESP_ERR_INVALID_ARG, TAG, "%s: invalid endpoint type", __func__);
    ESP_RETURN_ON_FALSE(ep_desc->unit < UNIT_COUNT, ESP_ERR_INVALID_ARG, TAG, "%s: invalid unit type", __func__);
    ESP_RETURN_ON_FALSE(units_table[ep_desc->unit], ESP_ERR_INVALID_ARG, TAG, "%s: invalid unit type", __func__);

    int sp_ret = -1;

    switch(ep_desc->ep_type)
    {
        case(EP_BINARY_SENSOR):
        {
            sp_ret = snprintf(txt_msg, buf_size, ".%s get r(on/off)", ep_desc->name);
            break;
        }
        case(EP_ANALOG_SENSOR):
        {
            sp_ret = snprintf(txt_msg, buf_size, ".%s get r(value %s)", ep_desc->name, units_table[ep_desc->unit]);
            break;
        }
        case(EP_BINARY_ACTUATOR):
        {
            sp_ret = snprintf(txt_msg, buf_size, ".%s get r(on/off)/set [0/1]", ep_desc->name);
            break;
        }
        case(EP_LEVEL_ACTUATOR):
        {
            sp_ret = snprintf(txt_msg, buf_size, ".%s get r(value %s)/set int32", ep_desc->name, units_table[ep_desc->unit]);
            break;
        }
        default:
        {
            return ESP_ERR_NOT_SUPPORTED;
        }
    }

    ESP_RETURN_ON_FALSE(sp_ret > 0 && (size_t)sp_ret < buf_size, ESP_ERR_INVALID_SIZE, TAG, "%s: buffer size too small", __func__);
    
    return ESP_OK;
    
}