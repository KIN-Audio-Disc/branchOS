#ifndef AP510_KIN_CATALOG_H
#define AP510_KIN_CATALOG_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "kin_catalog_format.h"

#define KIN_CATALOG_MUSIC_DIR "/MUSIC"
#define KIN_CATALOG_DIR "/.kin"
#define KIN_CATALOG_PATH KIN_CATALOG_DIR "/catalog.bin"

typedef enum {
    KIN_CATALOG_OK = 0,
    KIN_CATALOG_ERR_NO_VOLUME,
    KIN_CATALOG_ERR_NO_MUSIC_DIR,
    KIN_CATALOG_ERR_IO,
} kin_catalog_status_t;

kin_catalog_status_t kin_catalog_open(void);
kin_catalog_status_t kin_catalog_create(void);
uint32_t kin_catalog_count(void);
bool kin_catalog_get(uint32_t index, kin_catalog_record_t *out);
kin_catalog_status_t kin_catalog_put(const kin_catalog_record_t *record);
kin_catalog_status_t kin_catalog_remove(uint32_t id);
uint32_t kin_catalog_generation(void);
kin_catalog_status_t kin_catalog_last_status(void);

#endif
