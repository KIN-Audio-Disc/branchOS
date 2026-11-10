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

    while (live->running) {
        if (read_exact(live->sock_fd, &type, 1) != 0) {
            if (live->running) {
                live->connected = false;
                snprintf(live->diagnostics, sizeof(live->diagnostics),
                         "STATE socket-closed");
            }
            break;
        }
        if (type == KIN_LIVE_MSG_DIAG) {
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
        } else if (type == KIN_LIVE_MSG_CHUNK) {
            /* KDP v2 transport chunk: u16 LE length, then that many bytes of
             * the raw chunk exactly as shipped over BLE (6-byte v2 header +
             * payload). The length prefix is required because the v2 header
             * does not carry the payload length and the socket is a byte
             * stream; the chunk bytes themselves are unchanged. */
            uint8_t lenb[2];
            if (read_exact(live->sock_fd, lenb, 2) != 0) break;
            uint16_t chunk_len = (uint16_t)(lenb[0] | ((uint16_t)lenb[1] << 8));
            if (chunk_len < KDP_V2_CHUNK_HEADER_SIZE || chunk_len > KIN_LIVE_MAX_CHUNK) {
                /* Framing violation: cannot trust the stream any further. */
                snprintf(live->diagnostics, sizeof(live->diagnostics),
                         "STATE bad-chunk-len %u", (unsigned)chunk_len);
                break;
            }
            uint8_t chunk[KIN_LIVE_MAX_CHUNK];
            if (read_exact(live->sock_fd, chunk, chunk_len) != 0) break;

            /* Parse the v2 6-byte header (version=2, frame_seq, chunk_index,
             * chunk_count, flags FINAL/CHECKPOINT/RESYNC, reserved) and
             * reject version-mismatch or structurally invalid chunks cleanly
             * before they reach the client's reassembly. The payload bytes
             * were already consumed, so the stream stays in sync. */
            kdp_v2_chunk_header_t h;
            if (!kdp_v2_parse_chunk_header(chunk, chunk_len, &h)) {
                snprintf(live->diagnostics, sizeof(live->diagnostics),
                         "STATE bad-chunk v=%u", (unsigned)chunk[0]);
                continue;
            }
            queue_push(&live->queue, chunk, chunk_len);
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

    /* Spawn the bridge with the venv python that has bleak. When launched
     * from Finder, PATH is minimal and bare `python3` is the Homebrew/system
     * interpreter WITHOUT bleak, so the bridge would die on first scan and
     * the socket would never bind ("Couldn't start the connection helper").
     * KIN_LIVE_PYTHON is baked by CMake to the repo venv; fall back to
     * python3 only if the build didn't define it. */
#ifndef KIN_LIVE_PYTHON
#define KIN_LIVE_PYTHON "python3"
#endif
    /* Capture the child's stderr so a spawn failure (bad interpreter, missing
     * module, bind error) surfaces in diagnostics instead of a generic
     * "couldn't start". The parent reads it only if the socket never binds. */
    int err_pipe[2];
    if (pipe(err_pipe) != 0) {
        err_pipe[0] = err_pipe[1] = -1;
    }
    pid_t pid = fork();
    if (pid == 0) {
        /* Child: exec the bridge. */
        if (err_pipe[1] >= 0) {
            dup2(err_pipe[1], STDERR_FILENO);
            close(err_pipe[0]);
            close(err_pipe[1]);
        }
        execl(KIN_LIVE_PYTHON, KIN_LIVE_PYTHON, bridge_script, "--socket", socket_path,
              (char *)NULL);
        dprintf(STDERR_FILENO, "exec failed: %s\n", strerror(errno));
        _exit(127);
    }
    if (err_pipe[1] >= 0) {
        close(err_pipe[1]); /* parent only reads */
    }
    if (pid < 0) {
        snprintf(live->diagnostics, sizeof(live->diagnostics),
                 "STATE spawn-failed");
        if (err_pipe[0] >= 0) close(err_pipe[0]);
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
                if (err_pipe[0] >= 0) close(err_pipe[0]);
                return -1;
            }
            pthread_detach(thread);
            if (err_pipe[0] >= 0) close(err_pipe[0]);
            return 0;
        }
        close(fd);
        usleep(100 * 1000); /* 100 ms */
    }

    /* Socket never bound. Surface the child's stderr (real error) if any;
     * also reap the child so we don't leave a zombie holding diagnostics. */
    if (err_pipe[0] >= 0) {
        char buf[512];
        ssize_t n = read(err_pipe[0], buf, sizeof(buf) - 1);
        close(err_pipe[0]);
        if (n > 0) {
            buf[n] = '\0';
            snprintf(live->diagnostics, sizeof(live->diagnostics), "STATE bridge-failed: %s",
                     buf);
        } else {
            snprintf(live->diagnostics, sizeof(live->diagnostics),
                     "STATE bridge-connect-failed");
        }
    } else {
        snprintf(live->diagnostics, sizeof(live->diagnostics),
                 "STATE bridge-connect-failed");
    }
    if (live->pid > 0) {
        kill((pid_t)live->pid, SIGKILL);
        waitpid((pid_t)live->pid, NULL, 0);
        live->pid = -1;
    }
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

int kin_live_send_uplink(kin_live_t *live, const uint8_t *data, size_t len) {
    if (live == NULL || data == NULL || len == 0U || len > 8U ||
        live->sock_fd < 0 || !live->running) {
        return -1;
    }
    /* [type 'U'][u8 length][opcode + payload], one sendall per message. */
    uint8_t msg[9];
    msg[0] = KIN_LIVE_MSG_UPLINK;
    msg[1] = (uint8_t)len;
    memcpy(msg + 2, data, len);
    ssize_t n = write(live->sock_fd, msg, 2 + len);
    return n == (ssize_t)(2 + len) ? 0 : -1;
}

/* Push the client's pending uplink (docs/KDP_V2.md §3.4) back to the bridge
 * over the socket. Only called while the bridge reports a connected BLE link;
 * with no device the bridge stays downlink-only and the bytes stay queued in
 * the client. */
static void kin_live_flush_uplink(kin_live_t *live, kdp_v2_client_t *client) {
    uint8_t msg[KDP_V2_UPLINK_BTN_EVENT_LEN];

    /* Encoder state-sync (absolute position, lossy-ok): prefer the client's
     * encoder (it clears its dirty flag). The tab's diagnostic drain
     * (kin_mirror.c) may have already consumed the dirty flag during draw —
     * before the next poll — so also compare the client's current encoder
     * position with the last one actually written to the wire: state-sync
     * means a re-send is always correct and the wire must see every change. */
    size_t n = kdp_v2_client_encode_enc_state(client, msg);
    if (n == 0U && (client->enc_id != live->uplink_enc_id ||
                    client->enc_position != live->uplink_enc_pos)) {
        msg[0] = KDP_V2_UPLINK_OP_ENC_STATE;
        msg[1] = client->enc_id;
        msg[2] = (uint8_t)(client->enc_position & 0xFF);
        msg[3] = (uint8_t)(((uint16_t)client->enc_position >> 8) & 0xFF);
        n = KDP_V2_UPLINK_ENC_STATE_LEN;
    }
    if (n == KDP_V2_UPLINK_ENC_STATE_LEN &&
        kin_live_send_uplink(live, msg, n) == 0) {
        live->uplink_enc_id = msg[1];
        live->uplink_enc_pos = (int16_t)((uint16_t)msg[2] | ((uint16_t)msg[3] << 8));
    }

    /* Button events: a sequenced reliable stream; the client re-emits any
     * event not yet acknowledged by the device's INPUT_STATE echo (§3.5). */
    n = kdp_v2_client_encode_btn_event(client, msg);
    if (n > 0U) {
        kin_live_send_uplink(live, msg, n);
    }

    /* Resync control: request a CHECKPOINT|RESYNC answer after any loss. */
    if (kdp_v2_client_poll_resync(client)) {
        n = kdp_v2_client_encode_resync_request(msg);
        if (n > 0U) {
            kin_live_send_uplink(live, msg, n);
        }
    }
}

int kin_live_poll(kin_live_t *live, kdp_v2_client_t *client) {
    int fed = 0;
    uint8_t chunk[KIN_LIVE_MAX_CHUNK];
    int len;
    while ((len = queue_pop(&live->queue, chunk, sizeof(chunk))) > 0) {
        if ((size_t)len >= KDP_V2_CHUNK_HEADER_SIZE) {
            kdp_v2_client_feed_chunk(client, chunk, (size_t)len);
            fed++;
        }
    }
    /* Flush the client's pending uplink back to the device — but only while
     * the bridge reports a connected BLE link (no device / no link = the
     * mirror degrades to downlink-only and the uplink stays queued). */
    if (live->connected) {
        kin_live_flush_uplink(live, client);
    }
    return fed;
}

bool kin_live_is_connected(const kin_live_t *live) {
    return live->connected;
}
