#ifndef KIN_SYNC_H
#define KIN_SYNC_H

#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>

typedef enum {
    KIN_OK = 0,
    KIN_ERR_OPEN,
    KIN_ERR_TCGETATTR,
    KIN_ERR_TCSETATTR,
    KIN_ERR_NOT_RESPONDING,
    KIN_ERR_WRONG_DEVICE,
} kin_error_t;

typedef struct {
    int fd;
    char port_name[256];
    bool connected;
} kin_device_t;

bool kin_device_scan(kin_device_t *devices, int max_count, int *count);
kin_error_t kin_device_connect(kin_device_t *dev);
void kin_device_disconnect(kin_device_t *dev);
bool kin_device_send(kin_device_t *dev, const char *cmd);
bool kin_device_receive_line(kin_device_t *dev, char *buf, int max_len, int timeout_ms);
bool kin_device_ping(kin_device_t *dev);
void kin_device_flush_input(kin_device_t *dev);
const char *kin_device_error_string(kin_error_t err);

#endif
