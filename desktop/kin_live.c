/* SPDX-License-Identifier: BSD-3-Clause */
#include "kin_live.h"

#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>

#include "kdp_v2_decoder.h" /* KDP_V2_CHUNK_HEADER_SIZE */

/* ── queue (single-producer socket thread, single-consumer UI thread) ───── */

static int queue_push(kin_live_queue_t *q, const uint8_t *data, size_t len) {
    if (len == 0 || len > KIN_LIVE_MAX_CHUNK) return 0;
    uint32_t head = q->head;
    uint32_t tail = q->tail;
    if (head - tail >= KIN_LIVE_QUEUE_DEPTH) {
        /* Full: drop the oldest so latency stays low (BLE > render rate). */
        tail = head - KIN_LIVE_QUEUE_DEPTH + 1;
        q->tail = tail;
    }
    uint32_t slot = head % KIN_LIVE_QUEUE_DEPTH;
    q->ring[slot].len = (uint16_t)len;
    memcpy(q->ring[slot].data, data, len);
    __sync_synchronize();
    q->head = head + 1;
    return 1;
}

static int queue_pop(kin_live_queue_t *q, uint8_t *out, size_t cap) {
    uint32_t tail = q->tail;
    if (tail == q->head) return 0;
    uint32_t slot = tail % KIN_LIVE_QUEUE_DEPTH;
    size_t len = q->ring[slot].len;
    if (len > cap) len = cap;
    memcpy(out, q->ring[slot].data, len);
    __sync_synchronize();
    q->tail = tail + 1;
    return (int)len;
}

/* ── socket reader thread ───────────────────────────────────────────────── */

/*
 * The bridge sends length-delimited messages on a stream socket, but a
 * message may arrive split across read() calls. We reconstruct by reading
 * exactly one byte (type), then the rest of the message, using a small
 * in-thread buffer. This keeps the framing trivial and correct.
 */
static int read_exact(int fd, uint8_t *buf, size_t len) {
    size_t got = 0;
    while (got < len) {
        ssize_t n = read(fd, buf + got, len - got);
        if (n <= 0) return -1;
        got += (size_t)n;
    }
    return 0;
}

static void *socket_thread(void *arg) {
    kin_live_t *live = (kin_live_t *)arg;
    uint8_t type;
    uint8_t msg[KIN_LIVE_MAX_CHUNK];

    while (live->running) {
        if (read_exact(live->sock_fd, &type, 1) != 0) {
            if (live->running) {
                live->connected = false;
                snprintf(live->diagnostics, sizeof(live->diagnostics),
                         "STATE socket-closed");
            }
            break;
        }
        if (type == 'D') {
            /* Diagnostics: UTF-8 line, newline-terminated. */
            size_t dlen = 0;
            char line[256];
            int more = 1;
            while (more && dlen < sizeof(line) - 1) {
                uint8_t c;
                if (read_exact(live->sock_fd, &c, 1) != 0) {
                    more = 0;
                    break;
                }
                if (c == '\n') break;
                line[dlen++] = (char)c;
            }
            line[dlen] = '\0';
            if (dlen > 0) {
                snprintf(live->diagnostics, sizeof(live->diagnostics), "%s",
                         line);
                live->connected =
                    (strncmp(line, "STATE connected", 15) == 0);
            }
        } else if (type == 'K') {
            /* KDP chunk: read the payload length from the 4-byte header,
             * then the rest. The bridge sends [seq][idx][count][flags]
             * + payload in one message. */
            uint8_t hdr[KDP_V2_CHUNK_HEADER_SIZE];
            if (read_exact(live->sock_fd, hdr, KDP_V2_CHUNK_HEADER_SIZE) != 0) break;
            size_t payload_len = KIN_LIVE_MAX_CHUNK - KDP_V2_CHUNK_HEADER_SIZE;
            /* We cannot know the payload length a priori from the stream, so
             * use a fixed cap and read what is available; the bridge never
             * interleaves messages, so a single read of the remaining bytes
             * is the whole chunk. */
            uint8_t chunk[KIN_LIVE_MAX_CHUNK];
            memcpy(chunk, hdr, KDP_V2_CHUNK_HEADER_SIZE);
            size_t avail = 0;
            while (avail < payload_len) {
                ssize_t n = read(live->sock_fd, chunk + KDP_V2_CHUNK_HEADER_SIZE + avail,
                                 payload_len - avail);
                if (n <= 0) break;
                avail += (size_t)n;
            }
            queue_push(&live->queue, chunk, KDP_V2_CHUNK_HEADER_SIZE + avail);
        }
    }
    return NULL;
}

/* ── public API ─────────────────────────────────────────────────────────── */

int kin_live_start(kin_live_t *live, const char *socket_path,
                   const char *bridge_script) {
    memset(live, 0, sizeof(*live));
    live->pid = -1;
    live->sock_fd = -1;
    live->running = false;
    snprintf(live->socket_path, sizeof(live->socket_path), "%s", socket_path);
    snprintf(live->diagnostics, sizeof(live->diagnostics), "STATE idle");

    /* Spawn the bridge: python3 tools/kdp_ble_bridge.py --socket <path> */
    pid_t pid = fork();
    if (pid == 0) {
        /* Child: exec the bridge. */
        execlp("python3", "python3", bridge_script, "--socket", socket_path,
               (char *)NULL);
        _exit(127);
    }
    if (pid < 0) {
        snprintf(live->diagnostics, sizeof(live->diagnostics),
                 "STATE spawn-failed");
        return -1;
    }
    live->pid = (long)pid;

    /* Connect to the bridge's Unix socket (it binds before accepting). */
    struct sockaddr_un addr;
    memset(&addr, 0, sizeof(addr));
    addr.sun_family = AF_UNIX;
    snprintf(addr.sun_path, sizeof(addr.sun_path), "%s", socket_path);

    for (int attempt = 0; attempt < 100; attempt++) {
        int fd = socket(AF_UNIX, SOCK_STREAM, 0);
        if (fd < 0) break;
        if (connect(fd, (struct sockaddr *)&addr, sizeof(addr)) == 0) {
            live->sock_fd = fd;
            live->running = true;
            snprintf(live->diagnostics, sizeof(live->diagnostics),
                     "STATE bridge-connected");
            pthread_t thread;
            if (pthread_create(&thread, NULL, socket_thread, live) != 0) {
                close(fd);
                live->sock_fd = -1;
                return -1;
            }
            pthread_detach(thread);
            return 0;
        }
        close(fd);
        usleep(100 * 1000); /* 100 ms */
    }
    snprintf(live->diagnostics, sizeof(live->diagnostics),
             "STATE bridge-connect-failed");
    return -1;
}

void kin_live_stop(kin_live_t *live) {
    live->running = false;
    if (live->sock_fd >= 0) {
        close(live->sock_fd);
        live->sock_fd = -1;
    }
    live->connected = false;
    /* Reap the child so we don't leave zombies. */
    if (live->pid > 0) {
        kill((pid_t)live->pid, SIGTERM);
        waitpid((pid_t)live->pid, NULL, 0);
        live->pid = -1;
    }
}

int kin_live_poll(kin_live_t *live, kdp_v2_client_t *client) {
    int fed = 0;
    uint8_t chunk[KIN_LIVE_MAX_CHUNK];
    int len;
    while ((len = queue_pop(&live->queue, chunk, sizeof(chunk))) > 0) {
        if (len >= KDP_V2_CHUNK_HEADER_SIZE) {
            kdp_v2_client_feed_chunk(client, chunk, (size_t)len);
            fed++;
        }
    }
    return fed;
}

bool kin_live_is_connected(const kin_live_t *live) {
    return live->connected;
}
