/*
 * mesh_format.h - Meshtastic <-> ESP-NOW router message formatter
 * Turns text commands into parsed_cmd_t for use to produce cmd_msg_t
 * Turns report_msg_t into text reports
*/
#ifndef MESH_FORMAT_H
#define MESH_FORMAT_H

#include <esp_err.h>
#include <stddef.h>
#include "protocol.h"

#define MAC_ALIAS_LEN 13 /* 12 hex digits + null terminator */

typedef enum { 
    MESH_CMD_INVALID = 0, 
    MESH_CMD_EP= 1, 
    MESH_CMD_LIST = 2, 
    MESH_CMD_TYPE_COUNT,
} mesh_cmd_t; // Message Types

typedef struct {
    char dest_mac_alias[MAC_ALIAS_LEN];
    char    name[EP_NAME_LEN];
    uint8_t cmd;                /* cmd_id_t */
    uint8_t mesh_cmd;           /* mesh_cmd_t */
    uint8_t has_arg;            /* SET only: 0 = toggle, 1 = use value */
    int32_t value;
} parsed_cmd_t;

esp_err_t mesh_format_espnow_cmd(const char *txt_msg, parsed_cmd_t *cmd);
esp_err_t mesh_format_mesh_txt_report(const report_msg_t *report_msg, const endpoint_desc_t *ep_desc,
                                         const uint8_t *mac, char *txt_msg, size_t buf_size);      
esp_err_t mesh_format_list_ep(const endpoint_desc_t *ep_desc, char *txt_msg, size_t buf_size);

#endif