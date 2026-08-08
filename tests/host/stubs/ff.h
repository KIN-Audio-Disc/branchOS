/* SPDX-License-Identifier: BSD-3-Clause */
/*
 * Host stub for FatFs ff.h — used only when compiling src/audio_player.c on
 * the host test bench. audio_player.c uses the read/seek/tell/size/close
 * subset of the FatFs API; the host test (tests/test_audio_player.c)
 * implements these functions against a single in-memory "file" backed by an
 * embedded MP3 byte array, so no real FAT filesystem is needed.
 *
 * The FIL struct is opaque to audio_player.c (it only ever holds a static
 * FIL), so the stub keeps a minimal shape.
 */
#ifndef TEST_FF_H
#define TEST_FF_H

#include <stdint.h>

typedef uint8_t BYTE;
typedef unsigned int UINT;
typedef uint32_t DWORD;

typedef struct {
    uint32_t _opaque[4];
} FIL;

typedef enum {
    FR_OK = 0,
    FR_DISK_ERR,
    FR_INT_ERR,
    FR_NOT_READY,
    FR_NO_FILE,
    FR_NO_PATH,
    FR_INVALID_NAME,
    FR_DENIED,
    FR_EXIST,
    FR_INVALID_OBJECT,
    FR_WRITE_PROTECTED,
    FR_INVALID_DRIVE,
    FR_NOT_ENABLED,
    FR_NO_FILESYSTEM,
    FR_MKFS_ABORTED,
    FR_TIMEOUT,
    FR_LOCKED,
    FR_NOT_ENOUGH_CORE,
    FR_TOO_MANY_OPEN_FILES,
    FR_INVALID_PARAMETER
} FRESULT;

#define FA_READ 0x01U

FRESULT f_open(FIL *fp, const char *path, BYTE mode);
FRESULT f_read(FIL *fp, void *buf, UINT btr, UINT *br);
FRESULT f_lseek(FIL *fp, DWORD ofs);
DWORD f_tell(FIL *fp);
DWORD f_size(FIL *fp);
FRESULT f_close(FIL *fp);

#endif /* TEST_FF_H */
