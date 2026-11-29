/* ESPNOW Example

   This example code is in the Public Domain (or CC0 licensed, at your option.)

   Unless required by applicable law or agreed to in writing, this
   software is distributed on an "AS IS" BASIS, WITHOUT WARRANTIES OR
   CONDITIONS OF ANY KIND, either express or implied.
*/

#ifndef ESPNOW_CONFIG_H
#define ESPNOW_CONFIG_H

#define ESPNOW_WIFI_MODE WIFI_MODE_STA
#define ESPNOW_WIFI_IF   WIFI_IF_STA
#define ESPNOW_CHANNEL   1
#define ESPNOW_SEND_DELAY 1000  // ms between sends
#define CONFIG_ESPNOW_ENABLE_LONG_RANGE 1

// Data type definitions
#define ESPNOW_DATA_BROADCAST 0
#define ESPNOW_DATA_UNICAST   1

#define CONFIG_ESPNOW_PMK "pmk4779874676932"
#define CONFIG_ESPNOW_LMK "lmk8686458277271"

/* ESPNOW packet structure with CRC and sequence number */
typedef struct {
    uint8_t type;           // Broadcast or unicast
    uint8_t state;          // State indicator
    uint16_t seq_num;       // Sequence number
    uint16_t crc;           // CRC16 value
    uint32_t magic;         // Magic number for device identification
    uint8_t from_router;    // Distinguish router messages from device message 
    uint8_t payload[0];     // Flexible array for actual data
} __attribute__((packed)) espnow_data_t;

// Max payload per packet: 250-byte ESP-NOW v1 limit (works on v1 and v2) minus our header
#define ESPNOW_MAX_PAYLOAD (ESP_NOW_MAX_DATA_LEN - sizeof(espnow_data_t))

/* Parameters for sending ESPNOW data */
typedef struct {
    bool unicast;                       // Send unicast or broadcast
    uint8_t state;                      //Indicate that if has received broadcast ESPNOW data or not.
    uint32_t magic;                     //Magic number which is used to determine which device to send unicast ESPNOW data.
    uint16_t count;                     //Total count of unicast ESPNOW data to be sent.
    uint16_t delay;                     //Delay between sending two ESPNOW data, unit: ms.
    int len;                            //Length of ESPNOW data to be sent, unit: byte.
    uint8_t *buffer;                    //Buffer pointing to ESPNOW data.
    uint8_t dest_mac[ESP_NOW_ETH_ALEN]; //MAC address of destination device.
} espnow_send_param_t;

/* Structures to pass data and length through queue */
typedef struct {
    uint8_t recv_mac[ESP_NOW_ETH_ALEN];
    int8_t rssi;
    int len;
    uint8_t packet[ESP_NOW_MAX_DATA_LEN]; // espnow_data_t + one message type
} recv_packet_t;

typedef struct {
    uint8_t dest_mac[ESP_NOW_ETH_ALEN];
    int len;
    uint8_t msg[ESPNOW_MAX_PAYLOAD];    // One message type 
} send_packet_t;

#endif