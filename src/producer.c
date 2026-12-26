/*
 * producer.c - Paylaşılan tampona öğe üreten iş parçacığı
 * Her üretici kapanışa kadar şu adımları tekrarlar:
 *   1. Benzersiz bir tamsayı üretir ve loglar.
 *   2. Tampona ekler; tampon doluysa yer açılana kadar bekler.
 *   3. Config'teki süre kadar uyur (P1:2 -> 2 ms).
 * Kilit işlemlerini tampon katmanı yaptığı için burada kilit kullanılmaz.
 */
#include "producer.h"

#include <stdatomic.h>
#include <stddef.h>

#include "buffer.h"
#include "common/utils.h"
#include "metrics.h"
#include "sync.h"
#include "worker.h"

/* Tüm üreticiler arasında yarış durumsuz benzersiz öğe numarası */
static _Atomic int next_item = 1;

void *producer_run(void *arg)   //arg main'i doldurduğu için WorkerArgs
{
    const WorkerArgs *args = (const WorkerArgs *)arg;
    if (args == NULL || args->name == NULL)
        return NULL;

    int tid = sync_thread_register(args->name);
    if (tid == SYNC_NONE || args->out == NULL) {
        sync_thread_finish();
        return NULL;
    }

    while (!sync_should_stop()) {   //2 kullanıcı aynı sayıyı almaz
        int item = atomic_fetch_add(&next_item, 1);

        log_event("%s, %s tamponu için %d öğesini üretti", args->name, args->out->name, item);      //eklemeden önce log'lama

        if (buffer_put(args->out, item) != SYNC_OK)
            break;

        metrics_record_produced(tid);

        sleep_ms(args->interval_ms);    //üretim için ara, kilit yok şu an
    }

    sync_thread_finish();
    return NULL;
}