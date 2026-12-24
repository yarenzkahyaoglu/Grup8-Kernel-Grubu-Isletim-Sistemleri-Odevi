/*
 * buffer.c - Paylaşılan sınırlı tampon (dairesel dizi)
 *
 * head okunacak, tail yazılacak yeri gösterir. İkisi de dizinin sonuna
 * gelince başa döner; bu yüzden öğeler hiçbir zaman kaydırılmaz.
 *
 *     kapasite 5:   [ 7 ][ 8 ][   ][   ][ 6 ]
 *                          tail ^         ^ head     sıra: 6, 7, 8
 */
#include "buffer.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- Kurma ve silme ---------- */

SyncResult buffer_init(Buffer *b, const char *name, int capacity)
{
    if (capacity < 1)
        return SYNC_ERROR;

    memset(b, 0, sizeof *b);
    snprintf(b->name, sizeof b->name, "%s", name);
    b->capacity = capacity;

    b->items = calloc((size_t)capacity, sizeof *b->items);
    if (b->items == NULL)
        return SYNC_ERROR;

    if (pthread_cond_init(&b->not_full, NULL) != 0)
        goto fail_items;
    if (pthread_cond_init(&b->not_empty, NULL) != 0)
        goto fail_not_full;
    if (sync_lock_init(&b->lock, name) != SYNC_OK)
        goto fail_not_empty;
    return SYNC_OK;

    /* Yarıda kalan kurulumda o ana kadar alınanlar ters sırada geri verilir */
fail_not_empty:
    pthread_cond_destroy(&b->not_empty);
fail_not_full:
    pthread_cond_destroy(&b->not_full);
fail_items:
    free(b->items);
    b->items = NULL;
    return SYNC_ERROR;
}

void buffer_destroy(Buffer *b)
{
    sync_lock_destroy(&b->lock);
    pthread_cond_destroy(&b->not_empty);
    pthread_cond_destroy(&b->not_full);
    free(b->items);
    b->items = NULL;
}

/* ---------- Kilit eldeyken çalışan temel işlemler ---------- */

SyncResult buffer_lock(Buffer *b)
{
    return sync_lock(&b->lock);
}

SyncResult buffer_unlock(Buffer *b)
{
    return sync_unlock(&b->lock);
}

bool buffer_is_full(const Buffer *b)
{
    return b->count == b->capacity;
}

bool buffer_is_empty(const Buffer *b)
{
    return b->count == 0;
}

SyncResult buffer_put_locked(Buffer *b, int item)
{
    if (buffer_is_full(b))
        return SYNC_NOT_READY;

    b->items[b->tail] = item;
    b->tail = (b->tail + 1) % b->capacity;   /* sona gelince başa dön */
    b->count++;
    b->total_put++;

    /* Bir öğe geldi: bekleyen bir tüketiciyi uyandırmak yeterli */
    pthread_cond_signal(&b->not_empty);
    return SYNC_OK;
}

SyncResult buffer_get_locked(Buffer *b, int *item)
{
    if (buffer_is_empty(b))
        return SYNC_NOT_READY;

    *item = b->items[b->head];
    b->head = (b->head + 1) % b->capacity;
    b->count--;
    b->total_get++;

    /* Bir yer açıldı: bekleyen bir üreticiyi uyandırmak yeterli */
    pthread_cond_signal(&b->not_full);
    return SYNC_OK;
}

/* ---------- Normal kullanım ---------- */

SyncResult buffer_put(Buffer *b, int item)
{
    SyncResult result = buffer_lock(b);
    if (result != SYNC_OK)
        return result;

    /* if değil while: uyandığımızda başka bir üretici yeri kapmış olabilir */
    while (result == SYNC_OK && buffer_is_full(b))
        result = sync_wait(&b->not_full, &b->lock, THREAD_WAIT_NOT_FULL);

    if (result == SYNC_OK)
        result = buffer_put_locked(b, item);

    buffer_unlock(b);
    return result;
}

SyncResult buffer_get(Buffer *b, int *item)
{
    SyncResult result = buffer_lock(b);
    if (result != SYNC_OK)
        return result;

    /* if değil while: uyandığımızda başka bir tüketici öğeyi almış olabilir */
    while (result == SYNC_OK && buffer_is_empty(b))
        result = sync_wait(&b->not_empty, &b->lock, THREAD_WAIT_NOT_EMPTY);

    if (result == SYNC_OK)
        result = buffer_get_locked(b, item);

    buffer_unlock(b);
    return result;
}

/* ---------- Kapanış ve doğrulama ---------- */
/*
 * Bu iki fonksiyonu main çağırır. main kayıtlı bir üretici/tüketici olmadığı
 * için sync_lock kullanamaz; mutex'i doğrudan alır.
 */

void buffer_wake_all(Buffer *b)
{
    pthread_mutex_lock(&b->lock.mutex);
    /* signal değil broadcast: kapanışta bekleyenlerin hepsi uyanmalı */
    pthread_cond_broadcast(&b->not_full);
    pthread_cond_broadcast(&b->not_empty);
    pthread_mutex_unlock(&b->lock.mutex);
}

void buffer_stats(Buffer *b, unsigned long *total_put,
                  unsigned long *total_get, int *count)
{
    pthread_mutex_lock(&b->lock.mutex);
    *total_put = b->total_put;
    *total_get = b->total_get;
    *count = b->count;
    pthread_mutex_unlock(&b->lock.mutex);
}
