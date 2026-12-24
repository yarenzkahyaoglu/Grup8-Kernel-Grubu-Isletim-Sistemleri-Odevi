/*
 * consumer.c - Normal tüketici, zincir tüketici ve mode:deadlock (Deney 3)
 */
#include "consumer.h"

#include <stdbool.h>
#include <stddef.h>

#include "buffer.h"
#include "common/utils.h"
#include "metrics.h"
#include "sync.h"
#include "worker.h"

/*
 * mode:deadlock (Deney 3) akışı:
 * Zincir tüketici önce girdi tamponunun, ardından çıktı tamponunun kilidini
 * aynı anda alır. Karşılıklı kilitlenmede izleyici birini SYNC_VICTIM
 * işaretler; kurban elindeki kilidi bırakıp kısa bekleyerek yeniden dener.
 */
static void run_deadlock_chain(const WorkerArgs *args, int tid)
{
    while (!sync_should_stop()) {
        SyncResult r = buffer_lock(args->in);
        if (r == SYNC_VICTIM) {
            sleep_ms(20);
            continue;
        }
        if (r != SYNC_OK)
            break;

        /* İlk kilit eldeyken kısa bekleme, ters sıradaki zincir tüketiciyle
           kilitlenmenin gözlemlenebilmesini sağlar */
        sleep_ms(20);
        if (sync_should_stop()) {
            buffer_unlock(args->in);
            break;
        }

        r = buffer_lock(args->out);
        if (r == SYNC_VICTIM) {
            buffer_unlock(args->in);
            sleep_ms(30);
            continue;
        }
        if (r != SYNC_OK) {
            buffer_unlock(args->in);
            break;
        }

        int item = 0;
        bool transferred = false;
        if (!buffer_is_empty(args->in) && !buffer_is_full(args->out)) {
            if (buffer_get_locked(args->in, &item) == SYNC_OK &&
                buffer_put_locked(args->out, item) == SYNC_OK) {
                transferred = true;
            }
        }

        buffer_unlock(args->out);
        buffer_unlock(args->in);

        if (transferred) {
            metrics_record_consumed(tid);
            metrics_record_produced(tid);
            log_event("%s, %s tamponundan %d öğesini alıp %s tamponuna aktardı",
                      args->name, args->in->name, item, args->out->name);
            sleep_ms(args->interval_ms);
        } else {
            /* Tampon boş veya doluysa işlemciyi yormadan kısa bekle */
            sleep_ms(10);
        }
    }
}

void *consumer_run(void *arg)
{
    const WorkerArgs *args = (const WorkerArgs *)arg;
    if (args == NULL || args->name == NULL)
        return NULL;

    int tid = sync_thread_register(args->name);
    if (tid == SYNC_NONE || args->in == NULL) {
        sync_thread_finish();
        return NULL;
    }

    if (args->deadlock_mode && args->out != NULL && args->in != args->out) {
        run_deadlock_chain(args, tid);
        sync_thread_finish();
        return NULL;
    }

    while (!sync_should_stop()) {
        int item = 0;
        if (buffer_get(args->in, &item) != SYNC_OK)
            break;

        metrics_record_consumed(tid);

        if (args->out != NULL) {
            log_event("%s, %s tamponundan %d öğesini aldı",
                      args->name, args->in->name, item);

            if (buffer_put(args->out, item) != SYNC_OK)
                break;

            metrics_record_produced(tid);
            log_event("%s, %s tamponuna %d öğesini aktardı",
                      args->name, args->out->name, item);
        } else {
            log_event("%s, %s tamponundan %d öğesini tüketti",
                      args->name, args->in->name, item);
        }

        sleep_ms(args->interval_ms);
    }

    sync_thread_finish();
    return NULL;
}