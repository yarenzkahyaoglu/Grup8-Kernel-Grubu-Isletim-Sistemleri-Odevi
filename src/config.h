/*
 * config.h - Simülasyon yapılandırma (config) dosyası okuyucusu
 */
#ifndef CONFIG_H
#define CONFIG_H

#include <stdbool.h>

#include "sync.h"

typedef struct {
    char name[SYNC_NAME_LEN];
    int  capacity;
} BufferConfig;

typedef struct {
    char name[SYNC_NAME_LEN];
    int  in;           /* girdi tamponu indeksi, üreticiyse SYNC_NONE */
    int  out;          /* çıktı tamponu indeksi, son tüketiciyse SYNC_NONE */
    int  interval_ms;  /* her işlem sonrası bekleme süresi (ms) */
} ThreadConfig;

typedef struct {
    BufferConfig buffers[SYNC_MAX_LOCKS];
    int          buffer_count;
    ThreadConfig threads[SYNC_MAX_THREADS];
    int          thread_count;
    int          duration_sec;
    bool         deadlock_mode;
} Config;

/*
 * Verilen config dosyasını okur ve *out yapısını doldurur.
 * Hata durumunda satır numarasıyla birlikte stderr'e mesaj yazar ve -1 döner.
 * Başarılıysa 0 döner.
 */
int config_load(const char *path, Config *out);

#endif /* CONFIG_H */