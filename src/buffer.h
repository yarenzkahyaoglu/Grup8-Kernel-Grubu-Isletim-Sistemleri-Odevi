/*
 * buffer.h - Paylaşılan sınırlı tampon (bounded buffer)
 *
 * Tamsayı tutan dairesel bir dizidir. Her tamponun bir kilidi ve iki koşul
 * değişkeni vardır: not_full (yer açıldı) ve not_empty (öğe geldi).
 *
 * Üretici döngüsü örneği (producer.c):
 *     sync_thread_register("P1");
 *     while (!sync_should_stop()) {
 *         if (buffer_put(buf, value) != SYNC_OK) break;
 *         ... logla, bekle ...
 *     }
 *     sync_thread_finish();
 *
 * Zincir tüketici (B>C3>A): önce buffer_get(B), sonra buffer_put(A).
 * İki çağrı ayrı olduğu için iki kilit hiçbir zaman aynı anda tutulmaz.
 */
#ifndef BUFFER_H
#define BUFFER_H

#include "sync.h"

/* Alanlara doğrudan erişmeyin, aşağıdaki fonksiyonları kullanın. */
typedef struct {
    char            name[SYNC_NAME_LEN]; /* "A", "B" */
    int            *items;               /* dairesel dizi */
    int             capacity;            /* en fazla öğe sayısı */
    int             count;               /* şu anki öğe sayısı */
    int             head;                /* sıradaki okuma yeri */
    int             tail;                /* sıradaki yazma yeri */
    unsigned long   total_put;           /* toplam eklenen */
    unsigned long   total_get;           /* toplam çıkarılan */
    SyncLock        lock;                /* bütün alanları korur */
    pthread_cond_t  not_full;
    pthread_cond_t  not_empty;
} Buffer;

/* Tamponu kurar. sync_init'ten sonra çağrılır; capacity en az 1 olmalıdır. */
SyncResult buffer_init(Buffer *b, const char *name, int capacity);

/* Belleği ve kilidi geri verir. Bütün join'lerden sonra çağrılır. */
void buffer_destroy(Buffer *b);

/* ---------- Normal kullanım: kilidi kendileri alıp bırakır ---------- */

/*
 * Öğe ekler; tampon doluysa yer açılana kadar bekler.
 * SYNC_OK dışındaki her dönüşte öğe EKLENMEMİŞTİR.
 */
SyncResult buffer_put(Buffer *b, int item);

/*
 * En eski öğeyi çıkarıp *item'a yazar; tampon boşsa öğe gelene kadar bekler.
 * SYNC_OK dışındaki her dönüşte *item değişmez.
 */
SyncResult buffer_get(Buffer *b, int *item);

/* ---------- Kilit elle yönetilirken (mode:deadlock, Deney 3) ---------- */
/*
 * İki tamponun kilidini aynı anda tutmak için kullanılır:
 *     if (buffer_lock(first) != SYNC_OK) ...
 *     r = buffer_lock(second);
 *     if (r == SYNC_VICTIM) { buffer_unlock(first); baştan dene; }
 *     buffer_get_locked(first, &x);
 *     buffer_unlock(second);
 *     buffer_unlock(first);
 * Kilit eldeyken buffer_put / buffer_get ÇAĞRILMAZ; aynı kilidi ikinci kez
 * almaya çalışır ve SYNC_ERROR döner.
 */
SyncResult buffer_lock(Buffer *b);
SyncResult buffer_unlock(Buffer *b);

/* Beklemezler: tampon doluysa / boşsa hemen SYNC_NOT_READY dönerler. */
SyncResult buffer_put_locked(Buffer *b, int item);
SyncResult buffer_get_locked(Buffer *b, int *item);

/* Dolu/boş kontrolü. Doğru sonuç için kilit çağıranda olmalıdır. */
bool buffer_is_full(const Buffer *b);
bool buffer_is_empty(const Buffer *b);

/* ---------- Kapanış ve doğrulama (main.c) ---------- */

/* Tamponda bekleyen herkesi uyandırır. sync_request_stop'tan sonra çağrılır. */
void buffer_wake_all(Buffer *b);

/*
 * Sayaçları okur. Join'lerden sonra her tampon için şu eşitlik tutmalıdır:
 *     total_put == total_get + count
 */
void buffer_stats(Buffer *b, unsigned long *total_put,
                  unsigned long *total_get, int *count);

#endif /* BUFFER_H */
