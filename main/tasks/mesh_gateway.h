#ifndef MESH_GATEWAY_H
#define MESH_GATEWAY_H

void mesh_recv_task(void *pvParameters);
void mesh_send_task(void *pvParameters);

#endif