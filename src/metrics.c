/*
 * metrics.c - Performans ölçümleri ve raporlama modülü
 *
 * Üretim/tüketim sayaçları _Atomic olduğu için kilit gerektirmez ve
 * üretici/tüketici hızını yavaşlatmadan yarış durumsuz (race-free) çalışır.
 * Kilit bekleme ve bloke süreleri ise sync katmanının CLOCK_MONOTONIC
 * ile tuttuğu SyncSnapshot kaydından alınır.
 */
#define _POSIX_C_SOURCE 200809L

#include "metrics.h"

#include <stdatomic.h>
#include <stdio.h>

#include "deadlock.h"

/* İş parçacığı başına üretilen ve tüketilen öğe sayaçları */
static _Atomic unsigned long produced_counts[SYNC_MAX_THREADS];
static _Atomic unsigned long consumed_counts[SYNC_MAX_THREADS];

/* Bütün sayaçları sıfırlar */
void metrics_init(void)
{
    for (int i = 0; i < SYNC_MAX_THREADS; i++) {
        atomic_store(&produced_counts[i], 0UL);
        atomic_store(&consumed_counts[i], 0UL);
    }
}

/* Başlangıç anını kaydeder */
void metrics_timer_start(MetricsTimer *timer)
{
    if (timer == NULL)
        return;
    clock_gettime(CLOCK_MONOTONIC, &timer->start);
}

/* Saniye ve nanosaniye farklarını ayrı alıp milisaniyeye çevirir */
double metrics_timer_elapsed_ms(const MetricsTimer *timer)
{
    if (timer == NULL)
        return 0.0;

    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);

    double sec = (double)(now.tv_sec - timer->start.tv_sec);
    double nsec = (double)(now.tv_nsec - timer->start.tv_nsec);
    return sec * 1000.0 + nsec / 1000000.0;
}

/* Her iş parçacığı yalnızca kendi sayacını artırır. Atomik toplama,
   sayaç rapor için okunurken de değerin tutarlı kalmasını sağlar. */
void metrics_record_produced(int thread_id)
{
    /* Kayıtsız iş parçacığı (SYNC_NONE) dizinin dışına yazmasın */
    if (thread_id < 0 || thread_id >= SYNC_MAX_THREADS)
        return;
    atomic_fetch_add(&produced_counts[thread_id], 1UL);
}

/* Tüketim sayacı; üretim sayacıyla aynı kurallar geçerlidir */
void metrics_record_consumed(int thread_id)
{
    if (thread_id < 0 || thread_id >= SYNC_MAX_THREADS)
        return;
    atomic_fetch_add(&consumed_counts[thread_id], 1UL);
}

/* İş parçacığı durumunu okunaklı Türkçe etikete çevirir */
static const char *state_label(ThreadState state)
{
    switch (state) {
    case THREAD_RUNNING:        return "Çalışıyor";
    case THREAD_WAIT_LOCK:      return "Kilit Bekliyor";
    case THREAD_WAIT_NOT_FULL:  return "Dolu (Bloke)";
    case THREAD_WAIT_NOT_EMPTY: return "Boş (Bloke)";
    case THREAD_FINISHED:       return "Bitti";
    default:                    return "Bilinmiyor";
    }
}

/*
 * Raporu dört bölümde yazar: tampon özeti (verim), kilit çekişmesi,
 * iş parçacığı bekleme süreleri ve kilitlenme sıklığı.
 * Bütün iş parçacıkları bittikten sonra çağrıldığı için sayılar değişmez.
 */
void metrics_report(Buffer *buffers, int buffer_count, double elapsed_ms)
{
    SyncSnapshot snap;
    DeadlockStats dl_stats;

    sync_snapshot(&snap);
    deadlock_get_stats(&dl_stats);

     /* Süre 0 ise aşağıdaki oranlarda sıfıra bölme yapılmaz, 0 yazılır */
    double elapsed_sec = (elapsed_ms > 0.0) ? (elapsed_ms / 1000.0) : 0.0;

    /* 1) Tampon özeti */
    unsigned long sum_put = 0, sum_get = 0;
    int sum_count = 0;

    printf("\n=== PERFORMANS RAPORU (Süre: %.3f s) ===\n", elapsed_sec);
    printf("\nTampon Özeti:\n");
    printf("  %-8s %8s %10s %10s %8s %12s\n",
           "Tampon", "Kapasite", "Eklenen", "Çıkarılan", "Kalan", "Eklenen/sn");
    for (int i = 0; i < buffer_count; i++) {
        unsigned long put = 0, get = 0;
        int count = 0;

        buffer_stats(&buffers[i], &put, &get, &count);
        sum_put += put;
        sum_get += get;
        sum_count += count;

        /* Tamponun verimi: saniyede eklenen öğe sayısı */
        double rate = (elapsed_sec > 0.0) ? ((double)put / elapsed_sec) : 0.0;
        printf("  %-8s %8d %10lu %10lu %8d %12.2f\n",
               buffers[i].name, buffers[i].capacity, put, get, count, rate);
    }

    double put_tp = (elapsed_sec > 0.0) ? ((double)sum_put / elapsed_sec) : 0.0;
    double get_tp = (elapsed_sec > 0.0) ? ((double)sum_get / elapsed_sec) : 0.0;
    printf("  Toplam -> Eklenen: %lu (%.2f/sn), Çıkarılan: %lu (%.2f/sn), Kalan: %d\n",
           sum_put, put_tp, sum_get, get_tp, sum_count);

    /* 2) Kilit çekişme özeti */
    int most_contended = SYNC_NONE;
    printf("\nKilit Çekişme Özeti:\n");
    printf("  %-8s %12s %12s %13s\n",
           "Kilit", "Alınma", "Bekleme", "Bekl./Alınma");
    for (int i = 0; i < snap.lock_count; i++) {
        const LockInfo *li = &snap.locks[i];
        /* Alınma başına düşen bekleme. Kurban seçilenler bekleyip kilidi
           alamadan vazgeçtiği için Deney 3'te 1'i aşabilir. */
        double ratio = (li->acquire_count > 0)
                           ? ((double)li->contention_count /
                              (double)li->acquire_count)
                           : 0.0;
        printf("  %-8s %12lu %12lu %12.2f\n",
               li->name, li->acquire_count, li->contention_count, ratio);

        if (most_contended == SYNC_NONE ||
            li->contention_count > snap.locks[most_contended].contention_count) {
            most_contended = i;
        }
    }
    if (most_contended != SYNC_NONE && snap.locks[most_contended].contention_count > 0) {
        printf("  En çok çekişilen kilit: %s (%lu kez bekleme)\n",
               snap.locks[most_contended].name,
               snap.locks[most_contended].contention_count);
    } else {
        printf("  En çok çekişilen kilit: yok\n");
    }

    /* 3) İş parçacığı bazlı tablo */
    unsigned long sum_thread_prod = 0;
    unsigned long sum_thread_cons = 0;
    double sum_lock_wait = 0.0;
    double sum_cond_wait = 0.0;
    unsigned long sum_wait_count = 0;

    printf("\nİş Parçacığı Özeti:\n");
    printf("  %-8s %8s %8s %11s %11s %8s %10s %10s %s\n",
           "Ad", "Üretilen", "Tüketilen", "KilitBk(ms)", "Bloke(ms)",
           "BekSy", "OrtBk(ms)", "İşlem/sn", "Durum");

    for (int i = 0; i < snap.thread_count; i++) {
        const ThreadInfo *ti = &snap.threads[i];
        unsigned long prod = atomic_load(&produced_counts[i]);
        unsigned long cons = atomic_load(&consumed_counts[i]);

        /* Hâlâ aktif bekleyişteyse anlık süreyi de hesaba kat */
        double lock_wait = ti->lock_wait_ms;
        double cond_wait = ti->cond_wait_ms;
        if (ti->state == THREAD_WAIT_LOCK)
            lock_wait += ti->waiting_ms;
        else if (ti->state == THREAD_WAIT_NOT_FULL ||
                 ti->state == THREAD_WAIT_NOT_EMPTY)
            cond_wait += ti->waiting_ms;

        /* Ortalama bekleme: iki türün toplam süresi / bekleyiş sayısı */
        double total_wait = lock_wait + cond_wait;
        double avg_wait = (ti->wait_count > 0)
                              ? (total_wait / (double)ti->wait_count)
                              : 0.0;
        double ops_rate = (elapsed_sec > 0.0)
                              ? ((double)(prod + cons) / elapsed_sec)
                              : 0.0;

        sum_thread_prod += prod;
        sum_thread_cons += cons;
        sum_lock_wait += lock_wait;
        sum_cond_wait += cond_wait;
        sum_wait_count += ti->wait_count;

        printf("  %-8s %8lu %8lu %11.2f %11.2f %8lu %10.3f %10.2f %s\n",
               ti->name, prod, cons, lock_wait, cond_wait,
               ti->wait_count, avg_wait, ops_rate, state_label(ti->state));
    }

    printf("  Toplam -> Kilit bekleme: %.2f ms, Tampon bloke: %.2f ms\n",
           sum_lock_wait, sum_cond_wait);

    /* Deneyleri tek sayıyla karşılaştırmak için sistem geneli ortalama */
    double overall_avg = (sum_wait_count > 0)
                             ? ((sum_lock_wait + sum_cond_wait) /
                                (double)sum_wait_count)
                             : 0.0;
    printf("  Genel ortalama bekleme: %.3f ms (%lu bekleyiş)\n",
           overall_avg, sum_wait_count);

    if (sum_thread_prod == 0 && sum_thread_cons == 0 &&
        (sum_put > 0 || sum_get > 0)) {
        printf("  [Not] İş parçacığı sayaçları 0: producer.c/consumer.c içinde "
               "metrics_record_produced/consumed çağrıları eksik olabilir.\n");
    }

    /* 4) Kilitlenme izleyici özeti */
    printf("\nKilitlenme İzleme Özeti:\n");
    printf("  Tarama sayısı          : %lu (100 ms aralıkla)\n",
           dl_stats.check_count);
    printf("  Tespit edilen kilitlenme: %lu\n", dl_stats.detected_count);
    printf("  Kurtarılan kilitlenme  : %lu\n", dl_stats.recovered_count);
    /* Tarama başına en fazla bir döngü sayıldığı için 100 ms aralıkta
       ölçülebilecek en yüksek sıklık saniyede 10'dur. */
    double dl_rate = (elapsed_sec > 0.0)
                         ? ((double)dl_stats.detected_count / elapsed_sec)
                         : 0.0;
    printf("  Kilitlenme sıklığı     : %.2f /sn\n", dl_rate);
    if (dl_stats.max_waiters_seen > 0) {
        printf("  Anlık en çok beklenen kilit: %s (aynı anda %lu bekleyen)\n",
               dl_stats.max_waiters_lock_name, dl_stats.max_waiters_seen);
    } else {
        printf("  Anlık en çok beklenen kilit: taramalarda bekleyen görülmedi\n");
    }
    fflush(stdout);
}