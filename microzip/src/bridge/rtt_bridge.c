/* Minimal SEGGER-RTT-compatible host bridge -- target half.
 *
 * The control block layout below is the RTT wire format J-Link expects. Field
 * order and widths are load-bearing: J-Link scans target RAM for the "SEGGER
 * RTT" ID and then reads the ring descriptors at fixed offsets from it.
 *
 * Ownership rules, which are what make this safe without locks:
 *   up:   target writes WrOff, host writes RdOff
 *   down: host writes WrOff, target writes RdOff
 * Each side only ever advances its own offset, so a single reader and a single
 * writer per ring need no mutual exclusion -- only a barrier so the data write
 * is visible before the offset that publishes it.
 */

#include "rtt_bridge.h"

#include <string.h>

#if defined(__ARM_ARCH) && !defined(MZ_HOST_BUILD)
#define MZ_BARRIER() __asm volatile("dmb" ::: "memory")
#else
#define MZ_BARRIER() ((void)0)
#endif

typedef struct
{
    const char *sName;
    char *pBuffer;
    uint32_t SizeOfBuffer;
    uint32_t WrOff;         /* written by the target */
    volatile uint32_t RdOff; /* written by the host */
    uint32_t Flags;
} mz_rtt_up_t;

typedef struct
{
    const char *sName;
    char *pBuffer;
    uint32_t SizeOfBuffer;
    volatile uint32_t WrOff; /* written by the host */
    uint32_t RdOff;          /* written by the target */
    uint32_t Flags;
} mz_rtt_down_t;

typedef struct
{
    char acID[16];
    int32_t MaxNumUpBuffers;
    int32_t MaxNumDownBuffers;
    mz_rtt_up_t aUp[1];
    mz_rtt_down_t aDown[2];
} mz_rtt_cb_t;

/* The buffers live in ordinary SRAM, not DTCM: J-Link reads them over the
 * debug interface while the core runs, and DTCM is the one region the SVDF
 * state wants for itself (§8.2). */
static char up_buf[MZ_RTT_UP_BYTES];
static char pcm_buf[MZ_RTT_PCM_BYTES];
static char ctl_buf[MZ_RTT_CTL_BYTES];

/* Not static: the host resolves `_mz_rtt_cb` from the ELF and hands the
 * address straight to J-Link, which is more reliable than a RAM scan. */
mz_rtt_cb_t _mz_rtt_cb;

static uint32_t g_dropped;

const void *mz_rtt_control_block(void) { return &_mz_rtt_cb; }

void mz_rtt_init(void)
{
    memset(&_mz_rtt_cb, 0, sizeof(_mz_rtt_cb));

    _mz_rtt_cb.MaxNumUpBuffers = 1;
    _mz_rtt_cb.MaxNumDownBuffers = 2;

    _mz_rtt_cb.aUp[0].sName = "mztxt";
    _mz_rtt_cb.aUp[0].pBuffer = up_buf;
    _mz_rtt_cb.aUp[0].SizeOfBuffer = sizeof(up_buf);
    _mz_rtt_cb.aUp[0].Flags = 0; /* skip if full -- never stall the ASR task */

    _mz_rtt_cb.aDown[0].sName = "mzpcm";
    _mz_rtt_cb.aDown[0].pBuffer = pcm_buf;
    _mz_rtt_cb.aDown[0].SizeOfBuffer = sizeof(pcm_buf);

    _mz_rtt_cb.aDown[1].sName = "mzctl";
    _mz_rtt_cb.aDown[1].pBuffer = ctl_buf;
    _mz_rtt_cb.aDown[1].SizeOfBuffer = sizeof(ctl_buf);

    /* Publish the ID last: until it is present J-Link will not treat the
     * block as valid, so a half-initialized control block is never visible. */
    MZ_BARRIER();
    memcpy(_mz_rtt_cb.acID, "SEGGER RTT\0\0\0\0\0", 16);
    MZ_BARRIER();
}

/* ------------------------------------------------------------ down rings -- */

static uint32_t down_available(const mz_rtt_down_t *d)
{
    const uint32_t wr = d->WrOff;
    const uint32_t rd = d->RdOff;
    return (wr >= rd) ? (wr - rd) : (d->SizeOfBuffer - rd + wr);
}

static uint32_t down_read(mz_rtt_down_t *d, void *dst, uint32_t max)
{
    uint32_t rd = d->RdOff;
    const uint32_t wr = d->WrOff;
    uint8_t *out = (uint8_t *)dst;
    uint32_t n = 0;

    while (n < max && rd != wr)
    {
        uint32_t chunk = (wr > rd) ? (wr - rd) : (d->SizeOfBuffer - rd);
        if (chunk > max - n)
        {
            chunk = max - n;
        }
        memcpy(&out[n], &d->pBuffer[rd], chunk);
        n += chunk;
        rd += chunk;
        if (rd >= d->SizeOfBuffer)
        {
            rd = 0;
        }
    }
    MZ_BARRIER();
    d->RdOff = rd;
    return n;
}

uint32_t mz_rtt_pcm_available(void) { return down_available(&_mz_rtt_cb.aDown[0]); }

uint32_t mz_rtt_pcm_read(void *dst, uint32_t max)
{
    return down_read(&_mz_rtt_cb.aDown[0], dst, max);
}

bool mz_rtt_ctl_read(uint8_t *cmd)
{
    return down_read(&_mz_rtt_cb.aDown[1], cmd, 1) == 1;
}

/* -------------------------------------------------------------- up ring --- */

void mz_rtt_write(const char *text, uint32_t len)
{
    mz_rtt_up_t *u = &_mz_rtt_cb.aUp[0];
    const uint32_t rd = u->RdOff;
    uint32_t wr = u->WrOff;

    /* One byte is left unused so WrOff == RdOff always means empty. */
    uint32_t free_bytes = (rd > wr) ? (rd - wr - 1u) : (u->SizeOfBuffer - wr + rd - 1u);
    if (len > free_bytes)
    {
        ++g_dropped;
        return;
    }

    uint32_t n = 0;
    while (n < len)
    {
        uint32_t chunk = u->SizeOfBuffer - wr;
        if (chunk > len - n)
        {
            chunk = len - n;
        }
        memcpy(&u->pBuffer[wr], &text[n], chunk);
        n += chunk;
        wr += chunk;
        if (wr >= u->SizeOfBuffer)
        {
            wr = 0;
        }
    }
    MZ_BARRIER();
    u->WrOff = wr;
}

void mz_rtt_print(const char *text) { mz_rtt_write(text, (uint32_t)strlen(text)); }

uint32_t mz_rtt_dropped_messages(void) { return g_dropped; }
