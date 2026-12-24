/*
 * deadlock.h - Bekleme grafiği, DFS döngü tespiti, izleyici ve kurtarma
 *
 * Bekleme grafiği (Wait-For Graph) kenar kuralı:
 *   threads[i].state == THREAD_WAIT_LOCK ve
 *   locks[threads[i].waiting_lock].owner == j  =>  kenar: i -> j
 *
 * Dolu/boş tamponda bekleyen iş parçacıkları (THREAD_WAIT_NOT_FULL ve
 * THREAD_WAIT_NOT_EMPTY) blokedir ama grafiğe kenar olarak eklenmez;
 * böylece sahte kilitlenme alarmı üretilmez.
 */
#ifndef DEADLOCK_H
#define DEADLOCK_H

#include <stdbool.h>

#include "sync.h"

/* İş parçacıkları arasındaki yönlü bekleme grafiği (komşuluk matrisi) */
typedef struct {
    int  node_count;
    bool adj[SYNC_MAX_THREADS][SYNC_MAX_THREADS];
} WaitForGraph;

/* İzleyici iş parçacığının topladığı özet istatistikler */
typedef struct {
    unsigned long check_count;                      /* yapılan tarama sayısı */
    unsigned long detected_count;                   /* bulunan döngü sayısı */
    unsigned long recovered_count;                  /* işaretlenen kurban */
    unsigned long max_waiters_seen;                 /* görülen en büyük sıra */
    char max_waiters_lock_name[SYNC_NAME_LEN];      /* o kilidin adı */
} DeadlockStats;

/* ---------- Grafik ve DFS arayüzü (iş parçacığı olmadan test edilebilir) ---------- */

/* SyncSnapshot fotoğrafından yönlü bekleme grafiğini üretir */
void deadlock_build_graph(const SyncSnapshot *snap, WaitForGraph *graph);

/*
 * Üç renkli DFS ile grafikte yönlü döngü arar.
 * Döngü varsa true döner ve yalnızca döngüye ait düğüm numaralarını
 * cycle_nodes[0 .. *cycle_len - 1] içine sırayla yazar.
 * (cycle_nodes dizisi en az SYNC_MAX_THREADS elemanlık olmalıdır.)
 */
bool deadlock_find_cycle(const WaitForGraph *graph,
                         int *cycle_nodes, int *cycle_len);

/*
 * Bulunan döngü içinden kurtarma için kurban seçer.
 * Açlığı azaltmak için en kısa süredir bekleyen ve (mümkünse) bir önceki
 * kurban olmayan iş parçacığını tercih eder. Geçerli aday yoksa SYNC_NONE.
 */
int deadlock_select_victim(const SyncSnapshot *snap,
                           const int *cycle_nodes, int cycle_len,
                           int last_victim_id);

/* ---------- 100 ms izleyici iş parçacığı (main.c tarafından çağrılır) ---------- */

/* İzleyiciyi başlatır. Başarılıysa 0, hata varsa -1 döner. */
int deadlock_start(void);

/* İzleyiciyi hemen uyandırıp güvenli şekilde sonlandırır (join). */
void deadlock_stop(void);

/* İzleme istatistiklerinin tutarlı bir kopyasını verir. */
void deadlock_get_stats(DeadlockStats *out);

#endif /* DEADLOCK_H */