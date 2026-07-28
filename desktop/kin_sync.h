#ifndef KIN_SYNC_H
#define KIN_SYNC_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef struct {
    int fd;
    char port_name[256];
    bool connected;
} kin_device_t;

bool kin_device_scan(kin_device_t *devices, int max_count, int *count);
bool kin_device_connect(kin_device_t *dev);
void kin_device_disconnect(kin_device_t *dev);
bool kin_device_send(kin_device_t *dev, const char *cmd);
bool kin_device_receive_line(kin_device_t *dev, char *buf, int max_len, int timeout_ms);
bool kin_device_ping(kin_device_t *dev);

#endif
