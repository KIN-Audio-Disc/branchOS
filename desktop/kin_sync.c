#include "kin_sync.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>

/*
 * macOS enumerates two serial ports when the KIN player is connected:
 *
 *   /dev/cu.usbmodemXXXX        — native USB CDC ACM (the one we want)
 *   /dev/cu.usbmodemAP510DL...  — JLink debug serial (not our protocol)
 *
 * We prefer the native CDC port, detect the JLink port via failed PING,
 * and return detailed errors for every failure mode.
 */

const char *kin_device_error_string(kin_error_t err) {
    switch (err) {
    case KIN_OK:             return "OK";
    case KIN_ERR_OPEN:       return "Failed to open serial port";
    case KIN_ERR_TCGETATTR:  return "Failed to read serial port attributes";
    case KIN_ERR_TCSETATTR:  return "Failed to set serial port attributes";
    case KIN_ERR_NOT_RESPONDING: return "Device not responding (no reply to PING within 3s)";
    case KIN_ERR_WRONG_DEVICE:  return "Port responded but is not a KIN device (wrong reply to PING)";
    default:                 return "Unknown error";
    }
}

bool kin_device_scan(kin_device_t *devices, int max_count, int *count) {
    *count = 0;
    DIR *dir = opendir("/dev");
    if (!dir) return false;

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && *count < max_count) {
        if (strstr(entry->d_name, "cu.usbmodem") == NULL) continue;

        int is_numeric = 0;
        const char *p = entry->d_name + 11;
        while (*p) { if (*p >= '0' && *p <= '9') is_numeric = 1; p++; }

        kin_device_t *dev = &devices[*count];
        snprintf(dev->port_name, sizeof(dev->port_name), "/dev/%s", entry->d_name);
        dev->fd = -1;
        dev->connected = false;

        if (is_numeric && *count > 0 && !devices[0].connected) {
            kin_device_t tmp = devices[0];
            devices[0] = *dev;
            *dev = tmp;
        }
        (*count)++;
    }
    closedir(dir);
    return *count > 0;
}

kin_error_t kin_device_connect(kin_device_t *dev) {
    if (!dev) return KIN_ERR_OPEN;

    dev->fd = open(dev->port_name, O_RDWR | O_NOCTTY | O_NONBLOCK);
    if (dev->fd < 0) return KIN_ERR_OPEN;

    struct termios tty;
    memset(&tty, 0, sizeof(tty));
    if (tcgetattr(dev->fd, &tty) != 0) {
        close(dev->fd); dev->fd = -1;
        return KIN_ERR_TCGETATTR;
    }

    cfsetospeed(&tty, B115200);
    cfsetispeed(&tty, B115200);

    tty.c_cflag |= CLOCAL | CREAD;
    tty.c_cflag &= ~CSIZE;
    tty.c_cflag |= CS8;
    tty.c_cflag &= ~PARENB;
    tty.c_cflag &= ~CSTOPB;
    tty.c_cflag &= ~CRTSCTS;

    tty.c_lflag &= ~(ICANON | ECHO | ECHOE | ISIG);
    tty.c_iflag &= ~(IXON | IXOFF | IXANY | ICRNL);
    tty.c_oflag &= ~OPOST;

    tty.c_cc[VMIN] = 0;
    tty.c_cc[VTIME] = 10;

    if (tcsetattr(dev->fd, TCSANOW, &tty) != 0) {
        close(dev->fd); dev->fd = -1;
        return KIN_ERR_TCSETATTR;
    }
    tcflush(dev->fd, TCIOFLUSH);

    dev->connected = true;

    /* Verify this is actually our device. */
    if (!kin_device_ping(dev)) {
        kin_device_disconnect(dev);
        return KIN_ERR_NOT_RESPONDING;
    }
    return KIN_OK;
}

void kin_device_disconnect(kin_device_t *dev) {
    if (dev->fd >= 0) {
        close(dev->fd);
        dev->fd = -1;
    }
    dev->connected = false;
}

bool kin_device_send(kin_device_t *dev, const char *cmd) {
    if (!dev || !dev->connected || dev->fd < 0) return false;

    size_t len = strlen(cmd);
    size_t written = 0;
    while (written < len) {
        ssize_t n = write(dev->fd, cmd + written, len - written);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                usleep(100);
                continue;
            }
            return false;
        }
        written += (size_t)n;
    }

    ssize_t n = write(dev->fd, "\n", 1);
    if (n < 0 && errno != EAGAIN && errno != EWOULDBLOCK) return false;
    return true;
}

bool kin_device_receive_line(kin_device_t *dev, char *buf, int max_len, int timeout_ms) {
    if (!dev || !dev->connected || dev->fd < 0) return false;

    int pos = 0;
    while (pos < max_len - 1) {
        char c;
        ssize_t n = read(dev->fd, &c, 1);
        if (n < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                usleep(1000);
                if (--timeout_ms <= 0) return false;
                continue;
            }
            return false;
        }
        if (n == 0) {
            usleep(1000);
            if (--timeout_ms <= 0) return (pos > 0);
            continue;
        }
        if (c == '\n' || c == '\r') {
            if (pos > 0) break;
            continue;
        }
        buf[pos++] = c;
    }
    buf[pos] = '\0';
    return pos > 0;
}

bool kin_device_ping(kin_device_t *dev) {
    if (!kin_device_send(dev, "PING")) return false;
    char response[64];
    if (!kin_device_receive_line(dev, response, sizeof(response), 3000)) return false;
    if (strcmp(response, "OK") == 0) return true;
    return false;
}
