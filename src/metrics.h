/*
 * metrics.h - Performans ölçümleri ve raporlama modülü
 *
 * İş parçacığı başına üretilen/tüketilen öğe sayısını, kilit bekleme ve
 * tampon bloke sürelerini takip eder.
 */
#ifndef METRICS_H
#define METRICS_H

#include "buffer.h"
#include "sync.h"

/* Sayaçları sıfırlar. İstenirse simülasyon başında çağrılabilir;
   çağrılmasa bile statik atomik sayaçlar 0 olarak başlar. */
void metrics_init(void);

/* Verilen iş parçacığının (sync_thread_register dönüşü) bir öğe ürettiğini
   veya tükettiğini atomik olarak kaydeder. */
void metrics_record_produced(int thread_id);
void metrics_record_consumed(int thread_id);

/*
 * Simülasyon sonunda tampon, kilit, kilitlenme ve iş parçacığı bazlı
 * performans tablosunu ekrana yazdırır (main.c tarafından çağrılır).
 */
void metrics_report(Buffer *buffers, int buffer_count, double elapsed_ms);

#endif /* METRICS_H */