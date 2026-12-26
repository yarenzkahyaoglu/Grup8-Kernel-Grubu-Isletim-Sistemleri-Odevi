/*
 * deadlock.c - Bekleme grafiği, DFS döngü tespiti, izleyici ve kurtarma
 *
 * İzleyici iş parçacığı 100 ms aralıkla çalışır:
 *   1. sync_snapshot() ile sistemin tek ana ait fotoğrafını çeker.
 *   2. Yalnızca kilit beklemelerinden (THREAD_WAIT_LOCK) bekleme grafiği kurar.
 *   3. DFS ile döngü arar.
 *   4. Döngü varsa kurban seçer ve sync_set_victim() ile vazgeçmesini ister.
 *   5. Bloke olan iş parçacıklarını ve en çok beklenen kilidi raporlar.
 *
 * Kapanışta 100 ms beklememek için CLOCK_MONOTONIC kullanan
 * pthread_cond_timedwait ile uyutulur.
 */
#define _POSIX_C_SOURCE 200809L

#include "deadlock.h"

#include <errno.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "common/utils.h"

#define MONITOR_INTERVAL_MS   100  /* tarama aralığı (ms) */
#define TERMINAL_SUMMARY_TICKS 50  /* 50 * 100 ms = 5 saniyede bir özet */

/* Üç renkli DFS düğüm durumları */
enum {
    COLOR_WHITE = 0,  /* henüz ziyaret edilmedi */
    COLOR_GRAY  = 1,  /* şu anki özyineleme yığınında (aktif yol) */
    COLOR_BLACK = 2   /* tüm komşularıyla birlikte işlendi */
};

/* ---------- İzleyici durumu (monitor_mutex ile korunur) ---------- */
static pthread_mutex_t monitor_mutex = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  monitor_cond;
static pthread_t       monitor_thread;
static bool            monitor_started = false;
static bool            monitor_stop    = false;

/* ---------- İstatistikler (stats_mutex ile korunur) ---------- */
static pthread_mutex_t stats_mutex = PTHREAD_MUTEX_INITIALIZER;
static DeadlockStats   stats_data;

/* ---------- Bekleme grafiği ve DFS ---------- */

void deadlock_build_graph(const SyncSnapshot *snap, WaitForGraph *graph)
{
    if (graph == NULL)
        return;
    memset(graph, 0, sizeof *graph);
    if (snap == NULL)
        return;

    int count = snap->thread_count;
    if (count < 0)
        count = 0;
    if (count > SYNC_MAX_THREADS)
        count = SYNC_MAX_THREADS;
    graph->node_count = count;

    for (int i = 0; i < count; i++) {
        const ThreadInfo *ti = &snap->threads[i];

        /* Yalnızca kilit beklemek kenar oluşturur; koşul beklemek sayılmaz */
        if (ti->state != THREAD_WAIT_LOCK)
            continue;

        int lock_id = ti->waiting_lock;
        if (lock_id < 0 || lock_id >= snap->lock_count)
            continue;

        int owner = snap->locks[lock_id].owner;
        if (owner >= 0 && owner < count)
            graph->adj[i][owner] = true;
    }
}

static bool dfs_visit(const WaitForGraph *graph, int u,
                      int *color, int *stack, int *stack_top,
                      int *cycle_nodes, int *cycle_len)
{
    color[u] = COLOR_GRAY;
    stack[(*stack_top)++] = u;

    for (int v = 0; v < graph->node_count; v++) {
        if (!graph->adj[u][v])
            continue;

        if (color[v] == COLOR_GRAY) {
            /* Geri kenar (back edge): v'den yığının tepesine kadar olan kısım
               tam döngüyü verir; döngüye girmeyen kuyruk düğümleri atlanır. */
            int start = 0;
            while (start < *stack_top && stack[start] != v)
                start++;

            int len = *stack_top - start;
            if (cycle_nodes != NULL) {
                for (int k = 0; k < len; k++)
                    cycle_nodes[k] = stack[start + k];
            }
            if (cycle_len != NULL)
                *cycle_len = len;
            return true;
        }

        if (color[v] == COLOR_WHITE) {
            if (dfs_visit(graph, v, color, stack, stack_top,
                          cycle_nodes, cycle_len)) {
                return true;
            }
        }
    }

    (*stack_top)--;
    color[u] = COLOR_BLACK;
    return false;
}

bool deadlock_find_cycle(const WaitForGraph *graph,
                         int *cycle_nodes, int *cycle_len)
{
    if (cycle_len != NULL)
        *cycle_len = 0;
    if (graph == NULL || graph->node_count <= 0)
        return false;

    int n = graph->node_count;
    if (n > SYNC_MAX_THREADS)
        n = SYNC_MAX_THREADS;

    /* Sınırlandırılmış geçici kopya yerine doğrudan boyutu n olan güvenli DFS */
    WaitForGraph bounded;
    bounded.node_count = n;
    for (int i = 0; i < n; i++) {
        for (int j = 0; j < n; j++)
            bounded.adj[i][j] = graph->adj[i][j];
    }

    int color[SYNC_MAX_THREADS] = {0};
    int stack[SYNC_MAX_THREADS];
    int stack_top = 0;

    for (int i = 0; i < n; i++) {
        if (color[i] == COLOR_WHITE) {
            if (dfs_visit(&bounded, i, color, stack, &stack_top,
                          cycle_nodes, cycle_len)) {
                return true;
            }
        }
    }
    return false;
}

int deadlock_select_victim(const SyncSnapshot *snap,
                           const int *cycle_nodes, int cycle_len,
                           int last_victim_id)
{
    if (snap == NULL || cycle_nodes == NULL || cycle_len <= 0)
        return SYNC_NONE;

    int best_non_repeat = SYNC_NONE;
    int best_any = SYNC_NONE;

    for (int k = 0; k < cycle_len; k++) {
        int tid = cycle_nodes[k];
        if (tid < 0 || tid >= snap->thread_count)
            continue;

        const ThreadInfo *ti = &snap->threads[tid];
        if (ti->state != THREAD_WAIT_LOCK ||
            ti->waiting_lock < 0 || ti->waiting_lock >= snap->lock_count) {
            continue;
        }

        /* En kısa süredir bekleyen iş parçacığı (açlığı azaltır) */
        if (best_any == SYNC_NONE ||
            ti->waiting_ms < snap->threads[best_any].waiting_ms) {
            best_any = tid;
        }

        if (tid != last_victim_id) {
            if (best_non_repeat == SYNC_NONE ||
                ti->waiting_ms < snap->threads[best_non_repeat].waiting_ms) {
                best_non_repeat = tid;
            }
        }
    }

    /* Birden fazla aday varsa arka arkaya aynı iş parçacığını seçme */
    return (best_non_repeat != SYNC_NONE) ? best_non_repeat : best_any;
}

/* ---------- Raporlama yardımcıları ---------- */

/* Döngüyü "C1(A) -> C3(B) -> C1" biçiminde metne döker */
static void format_cycle(const SyncSnapshot *snap,
                         const int *cycle_nodes, int cycle_len,
                         char *buf, size_t buf_size)
{
    size_t pos = 0;
    buf[0] = '\0';

    for (int k = 0; k < cycle_len && pos < buf_size; k++) {
        int tid = cycle_nodes[k];
        int lid = snap->threads[tid].waiting_lock;
        const char *lname = (lid >= 0 && lid < snap->lock_count)
                                ? snap->locks[lid].name
                                : "?";
        int written = snprintf(buf + pos, buf_size - pos,
                               "%s(%s) -> ", snap->threads[tid].name, lname);
        if (written < 0 || (size_t)written >= buf_size - pos) {
            pos = buf_size - 1;
            break;
        }
        pos += (size_t)written;
    }

    if (cycle_len > 0 && pos < buf_size) {
        snprintf(buf + pos, buf_size - pos, "%s",
                 snap->threads[cycle_nodes[0]].name);
    }
}

/* Şu an en çok bekleyeni olan kilidi bulur (yoksa SYNC_NONE) */
static int find_most_waited_lock(const SyncSnapshot *snap)
{
    int best = SYNC_NONE;

    for (int i = 0; i < snap->lock_count; i++) {
        if (snap->locks[i].waiter_count <= 0)
            continue;
        if (best == SYNC_NONE ||
            snap->locks[i].waiter_count > snap->locks[best].waiter_count) {
            best = i;
        }
    }
    return best;
}

/*
 * Bloke olanları ve en çok beklenen kilidi özetler. Bir iş parçacığı kilit
 * beklerken de, dolu/boş tamponda beklerken de blokedir; bu yüzden ikisi de
 * listelenir. Kilit bekleyenlerin sayısı ayrıca verilir, çünkü kilitlenme
 * yalnızca onların arasında oluşabilir.
 */
static void report_status(const SyncSnapshot *snap, bool to_terminal)
{
    int blocked_count = 0;
    int lock_wait_count = 0;
    char blocked_list[4096];   /* 64 iş parçacığının hepsi bloke olsa da sığar */
    size_t pos = 0;
    blocked_list[0] = '\0';

    for (int i = 0; i < snap->thread_count; i++) {
        const ThreadInfo *ti = &snap->threads[i];
        const char *reason;

        if (ti->state == THREAD_WAIT_LOCK) {
            lock_wait_count++;
            reason = "kilidi";
        } else if (ti->state == THREAD_WAIT_NOT_FULL) {
            reason = "dolu";
        } else if (ti->state == THREAD_WAIT_NOT_EMPTY) {
            reason = "boş";
        } else {
            continue;   /* çalışıyor veya bitti: bloke değil */
        }
        blocked_count++;

        /* Beklenen kilidin adı, tamponun adıyla aynıdır: "C1(B kilidi, 80ms)" */
        int lid = ti->waiting_lock;
        const char *lname = (lid >= 0 && lid < snap->lock_count)
                                ? snap->locks[lid].name
                                : "?";
        int written = snprintf(blocked_list + pos,
                               sizeof blocked_list - pos,
                               "%s%s(%s %s, %.0fms)",
                               (blocked_count > 1) ? ", " : "",
                               ti->name, lname, reason, ti->waiting_ms);
        if (written > 0 && (size_t)written < sizeof blocked_list - pos)
            pos += (size_t)written;
        else
            blocked_list[pos] = '\0';
    }

    int most_waited = find_most_waited_lock(snap);

    /* İstatistikte görülen en büyük anlık kuyruk sayısını güncelle */
    if (most_waited != SYNC_NONE) {
        unsigned long wc = (unsigned long)snap->locks[most_waited].waiter_count;
        pthread_mutex_lock(&stats_mutex);
        if (wc > stats_data.max_waiters_seen) {
            stats_data.max_waiters_seen = wc;
            snprintf(stats_data.max_waiters_lock_name,
                     sizeof stats_data.max_waiters_lock_name,
                     "%s", snap->locks[most_waited].name);
        }
        pthread_mutex_unlock(&stats_mutex);
    }

    /* Log dosyasına yalnızca bloke varsa veya özet anında yaz */
    if (blocked_count > 0 || to_terminal) {
        if (most_waited != SYNC_NONE) {
            log_event("[İZLEYİCİ] Bloke: %d [%s], Kilit bekleyen: %d, "
                      "En çok beklenen kilit: %s (%d bekleyen)",
                      blocked_count,
                      (blocked_count > 0) ? blocked_list : "-",
                      lock_wait_count,
                      snap->locks[most_waited].name,
                      snap->locks[most_waited].waiter_count);
        } else {
            log_event("[İZLEYİCİ] Bloke: %d [%s], Kilit bekleyen: %d, "
                      "En çok beklenen kilit: yok",
                      blocked_count,
                      (blocked_count > 0) ? blocked_list : "-",
                      lock_wait_count);
        }
    }

    if (to_terminal) {
        if (most_waited != SYNC_NONE) {
            printf("[İZLEYİCİ] Bloke: %d%s%s | Kilit bekleyen: %d | "
                   "En çok beklenen kilit: %s (%d bekleyen)\n",
                   blocked_count,
                   (blocked_count > 0) ? " -> " : "",
                   (blocked_count > 0) ? blocked_list : "",
                   lock_wait_count,
                   snap->locks[most_waited].name,
                   snap->locks[most_waited].waiter_count);
        } else {
            printf("[İZLEYİCİ] Bloke: %d%s%s | Kilit bekleyen: %d | "
                   "En çok beklenen kilit: yok\n",
                   blocked_count,
                   (blocked_count > 0) ? " -> " : "",
                   (blocked_count > 0) ? blocked_list : "",
                   lock_wait_count);
        }
        fflush(stdout);
    }
}

/* ---------- İzleyici uyku ve ana döngü ---------- */

/* 100 ms uyur; monitor_stop true olursa beklemeden erken döner.
   Dönüş: durdurma istendiyse true. */
static bool sleep_or_stop(int interval_ms)
{
    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_nsec += (long)interval_ms * 1000000L;
    while (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec++;
        deadline.tv_nsec -= 1000000000L;
    }

    pthread_mutex_lock(&monitor_mutex);
    while (!monitor_stop) {
        int rc = pthread_cond_timedwait(&monitor_cond, &monitor_mutex,
                                        &deadline);
        if (rc == ETIMEDOUT || rc != 0)
            break;
    }
    bool stopping = monitor_stop;
    pthread_mutex_unlock(&monitor_mutex);
    return stopping;
}

static void *monitor_main(void *arg)
{
    (void)arg;
    int last_victim_id = SYNC_NONE;
    unsigned long tick = 0;

    for (;;) {
        if (sleep_or_stop(MONITOR_INTERVAL_MS))
            break;

        tick++;

        SyncSnapshot snap;
        WaitForGraph graph;
        int cycle_nodes[SYNC_MAX_THREADS];
        int cycle_len = 0;

        sync_snapshot(&snap);

        pthread_mutex_lock(&stats_mutex);
        stats_data.check_count++;
        pthread_mutex_unlock(&stats_mutex);

        deadlock_build_graph(&snap, &graph);
        bool has_cycle = deadlock_find_cycle(&graph, cycle_nodes, &cycle_len);

        if (has_cycle) {
            char cycle_text[512];
            format_cycle(&snap, cycle_nodes, cycle_len,
                         cycle_text, sizeof cycle_text);

            pthread_mutex_lock(&stats_mutex);
            stats_data.detected_count++;
            pthread_mutex_unlock(&stats_mutex);

            int victim = deadlock_select_victim(&snap, cycle_nodes, cycle_len,
                                                last_victim_id);
            int lock_id = (victim != SYNC_NONE)
                              ? snap.threads[victim].waiting_lock
                              : SYNC_NONE;

            log_event("[KİLİTLENME!] Döngü tespit edildi: %s", cycle_text);
            printf("[KİLİTLENME!] Döngü tespit edildi: %s\n", cycle_text);

            /* Kurbanı işaretle; fotoğraftan sonra durum değiştiyse false döner */
            if (victim != SYNC_NONE && lock_id != SYNC_NONE &&
                sync_set_victim(victim, lock_id)) {
                last_victim_id = victim;

                pthread_mutex_lock(&stats_mutex);
                stats_data.recovered_count++;
                pthread_mutex_unlock(&stats_mutex);

                log_event("[KURTARMA] Kurban: %s (%s kilidini beklemekten vazgeçip elindeki kilidi bırakacak)",
                          snap.threads[victim].name, snap.locks[lock_id].name);
                printf("[KURTARMA] Kurban: %s (%s kilidini beklemekten vazgeçip elindeki kilidi bırakacak)\n",
                       snap.threads[victim].name, snap.locks[lock_id].name);
            } else {
                log_event("[KURTARMA] Durum değişti, kurban işaretlenmedi");
            }
            report_status(&snap, true);
        } else {
            report_status(&snap, (tick % TERMINAL_SUMMARY_TICKS) == 0);
        }
    }
    return NULL;
}

/* ---------- Dışa açık başlatma, durdurma ve istatistik ---------- */

int deadlock_start(void)
{
    pthread_mutex_lock(&monitor_mutex);
    if (monitor_started) {
        pthread_mutex_unlock(&monitor_mutex);
        return 0;
    }

    pthread_mutex_lock(&stats_mutex);
    memset(&stats_data, 0, sizeof stats_data);
    pthread_mutex_unlock(&stats_mutex);

    pthread_condattr_t attr;
    if (pthread_condattr_init(&attr) != 0) {
        pthread_mutex_unlock(&monitor_mutex);
        return -1;
    }
    if (pthread_condattr_setclock(&attr, CLOCK_MONOTONIC) != 0 ||
        pthread_cond_init(&monitor_cond, &attr) != 0) {
        pthread_condattr_destroy(&attr);
        pthread_mutex_unlock(&monitor_mutex);
        return -1;
    }
    pthread_condattr_destroy(&attr);

    monitor_stop = false;
    if (pthread_create(&monitor_thread, NULL, monitor_main, NULL) != 0) {
        pthread_cond_destroy(&monitor_cond);
        pthread_mutex_unlock(&monitor_mutex);
        return -1;
    }

    monitor_started = true;
    pthread_mutex_unlock(&monitor_mutex);
    return 0;
}

void deadlock_stop(void)
{
    pthread_mutex_lock(&monitor_mutex);
    if (!monitor_started) {
        pthread_mutex_unlock(&monitor_mutex);
        return;
    }
    monitor_stop = true;
    pthread_cond_signal(&monitor_cond);
    pthread_mutex_unlock(&monitor_mutex);

    pthread_join(monitor_thread, NULL);

    pthread_mutex_lock(&monitor_mutex);
    pthread_cond_destroy(&monitor_cond);
    monitor_started = false;
    pthread_mutex_unlock(&monitor_mutex);
}

void deadlock_get_stats(DeadlockStats *out)
{
    if (out == NULL)
        return;
    pthread_mutex_lock(&stats_mutex);
    *out = stats_data;
    pthread_mutex_unlock(&stats_mutex);
}