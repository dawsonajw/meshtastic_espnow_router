#ifndef ESPNOW_ROUTER_CONFIG_H
#define ESPNOW_ROUTER_CONFIG_H

#include <esp_now.h>

// Onboard LED parameters
#define BLINK_GPIO 2
#define BLINK_PERIOD 250

// Define UART parameters
#define UART_PORT_NUM      UART_NUM_2  // Use UART1
#define UART_BAUD_RATE     115200      // Set baud rate
#define TXD_PIN            17 // TX pin
#define RXD_PIN            16 // RX pin
#define BUF_SIZE           (256 * 2)        // Buffer size
#define MESH_MSG_SIZE       200

#define QUEUE_SIZE 5 // Size of espnow_recv_queue, espnow_send_queue, display_queue
#define LIST_EPS_PER_MSG 4
/* size mesh_send_queue to handle worst case of sending list of REGISTRY_MAX_DEVICES each with ANNOUNCE_MAX_EPS
   while also leaving room (16) for reports.  */
#define MESH_QUEUE_SIZE (((ANNOUNCE_MAX_EPS + LIST_EPS_PER_MSG - 1) / LIST_EPS_PER_MSG) * REGISTRY_MAX_DEVICES + 16) 
#define MESH_SEND_DELAY 2000  // ms between sends; if this number is too low Meshtastic messages will be combined before being sent

// Configure Router vs Device
#define BASIC_LED_BOARD 1
#define BOARD_TYPE BASIC_LED_BOARD
#define IS_ROUTER 1
//#define ROUTER_MAC {0x28, 0x05, 0xa5, 0x09, 0x74, 0x08}; 
#define ROUTER_MAC "\x28\x05\xa5\x09\x74\x08" // D1 MAC
#define BROADCAST_MAC "\xFF\xFF\xFF\xFF\xFF\xFF"

_Static_assert(sizeof(CONFIG_ESPNOW_PMK) == ESP_NOW_KEY_LEN + 1, "ESPNOW PMK must be exactly 16 characters (set in menuconfig)");
_Static_assert(sizeof(CONFIG_ESPNOW_LMK) == ESP_NOW_KEY_LEN + 1, "ESPNOW LMK must be exactly 16 characters (set in menuconfig)");

#endif