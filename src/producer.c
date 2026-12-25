/*
 * producer.c - Paylaşılan tampona öğe üreten iş parçacığı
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

void *producer_run(void *arg)
{
    const WorkerArgs *args = (const WorkerArgs *)arg;
    if (args == NULL || args->name == NULL)
        return NULL;

    int tid = sync_thread_register(args->name);
    if (tid == SYNC_NONE || args->out == NULL) {
        sync_thread_finish();
        return NULL;
    }

    while (!sync_should_stop()) {
        int item = atomic_fetch_add(&next_item, 1);

        log_event("%s, %s tamponu için %d öğesini üretti",
                  args->name, args->out->name, item);

        if (buffer_put(args->out, item) != SYNC_OK)
            break;

        metrics_record_produced(tid);

        sleep_ms(args->interval_ms);
    }

    sync_thread_finish();
    return NULL;
}