#include "kin_sync.h"

/* CDC line protocol constants (version, INFO reply header, command names).
 * Single source: tools/cdc_protocol.py generated into src/cdc_protocol_ids.h
 * (docs/AUDIT_ARCH_DRAFT.md finding F-08). The INFO reply version is asserted
 * in kin_device_connect so a firmware/tool protocol split fails loudly. */
#include "../src/cdc_protocol_ids.h"

/* No catalog-layout constants here any more. This file used to include
 * ../src/kin_catalog_format.h (generated from tools/catalog_format.py) for the
 * KINCAT magic, header/record sizes and field offsets. Both files are deleted
 * with the dialect, and nothing in this device API used those constants: the
 * transport below is CDC lines only. A catalogue is a pica v3 pack now
 * (src/catalog_mount.c reads it), and it is provisioned on the host by
 * tools/catalog_ingest.py + tools/kin_provision.py, not written by the desktop. */

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

/*
 * We communicate over the KIN Music Player's native USB CDC ACM port
 * (0xCAFE:0x4002, interface "KIN Sync").  On macOS the port appears as
 * /dev/cu.usbmodembranchOS-0001*, which we match against to find the
 * device (the USB serial string set in src/usb/usb_descriptors.c).
 *
 * An on-board J-Link probe also provides a debug serial port
 * (/dev/cu.usbmodem0011600035...) but that carries SWO/ITM trace, not
 * the CDC protocol.
 */

const char *kin_device_error_string(kin_error_t err) {
    switch (err) {
    case KIN_OK:             return "OK";
    case KIN_ERR_OPEN:       return "Failed to open serial port";
    case KIN_ERR_TCGETATTR:  return "Failed to read serial port attributes";
    case KIN_ERR_TCSETATTR:  return "Failed to set serial port attributes";
    case KIN_ERR_NOT_RESPONDING: return "Device not responding (no reply to PING within 3s)";
    case KIN_ERR_WRONG_DEVICE:  return "Port responded but is not a KIN device (bad PING, or INFO header/CDC protocol version mismatch)";
    default:                 return "Unknown error";
    }
}

bool kin_device_scan(kin_device_t *devices, int max_count, int *count) {
    *count = 0;
    DIR *dir = opendir("/dev");
    if (!dir) return false;

    struct dirent *entry;
    while ((entry = readdir(dir)) != NULL && *count < max_count) {
        if (strstr(entry->d_name, "branchOS-0001") == NULL) continue;
        /* Skip tty.* ports — macOS creates two nodes (cu. and tty.) for every
         * CDC ACM device, but the tty.* port waits for carrier detect and
         * won't pass data on a device that has no modem lines. */
        if (strncmp(entry->d_name, "tty.", 4) == 0) continue;

        kin_device_t *dev = &devices[*count];
        snprintf(dev->port_name, sizeof(dev->port_name), "/dev/%s", entry->d_name);
        dev->fd = -1;
        dev->connected = false;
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

    /* Assert DTR. macOS AppleUSBCDC doesn't always set DTR on a non-blocking
     * open; without it the driver may not poll the CDC IN endpoint and any
     * replies the device sends (e.g. "OK" to PING) never reach the host. */
    int dtr_flag = TIOCM_DTR;
    ioctl(dev->fd, TIOCMSET, &dtr_flag);

    dev->connected = true;

    /* Verify this is actually our device. */
    if (!kin_device_ping(dev)) {
        kin_device_disconnect(dev);
        return KIN_ERR_NOT_RESPONDING;
    }

    /* Assert the CDC protocol version from the INFO reply against the
     * single-sourced constant (tools/cdc_protocol.py -> cdc_protocol_ids.h).
     * The reply must match CDC_REPLY_INFO byte-for-byte; any prefix/model/
     * version drift fails the connect instead of being guessed past. */
    if (!kin_device_send(dev, CDC_CMD_INFO)) {
        kin_device_disconnect(dev);
        return KIN_ERR_WRONG_DEVICE;
    }
    char info[64];
    if (!kin_device_receive_line(dev, info, sizeof(info), 3000) ||
        strcmp(info, CDC_REPLY_INFO) != 0) {
        kin_device_disconnect(dev);
        return KIN_ERR_WRONG_DEVICE;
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

void kin_device_flush_input(kin_device_t *dev) {
    if (dev && dev->fd >= 0) {
        tcflush(dev->fd, TCIFLUSH);
    }
}

bool kin_device_ping(kin_device_t *dev) {
    if (!kin_device_send(dev, CDC_CMD_PING)) return false;
    char response[64];
    if (!kin_device_receive_line(dev, response, sizeof(response), 3000)) return false;
    if (strcmp(response, "OK") == 0) return true;
    return false;
}
