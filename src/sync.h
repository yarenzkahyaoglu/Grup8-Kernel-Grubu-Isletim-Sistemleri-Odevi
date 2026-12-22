/*
 * sync.h - Kilit (mutex) ve bekleme katmanı
 *
 * Neden doğrudan pthread_mutex_lock kullanmıyoruz?
 *   Kilitlenme tespiti için "hangi iş parçacığı hangi kilidi bekliyor" ve
 *   "kilit şu an kimde" bilgisi gerekir; pthread bunu bize söylemez.
 *   Bu katman, kilitleri sarmalayarak bu bilgiyi ortak bir kayıtta tutar.
 *
 *   producer.c, consumer.c : sync_thread_register, sync_thread_finish
 *                            ve sync_should_stop
 *   buffer.c               : sync_lock, sync_unlock, sync_wait
 *   deadlock.c, metrics.c  : sync_snapshot, sync_set_victim
 *   main.c                 : sync_init, sync_request_stop, sync_destroy
 */
#ifndef SYNC_H
#define SYNC_H

#include <pthread.h>
#include <stdbool.h>

#define SYNC_MAX_THREADS 64   /* kayıtlı iş parçacığı üst sınırı */
#define SYNC_MAX_LOCKS   16   /* kayıtlı kilit üst sınırı        */
#define SYNC_NAME_LEN    16   /* "P1", "C10", "A" gibi adlar     */
#define SYNC_NONE        (-1) /* "sahibi yok" / "beklemiyor"     */

/* Kilit ve tampon fonksiyonlarının ortak dönüş değerleri */
typedef enum {
    SYNC_OK = 0,      /* işlem başarılı */
    SYNC_NOT_READY,   /* tampon dolu/boş (yalnızca *_locked fonksiyonları) */
    SYNC_STOPPED,     /* program kapanıyor, iş parçacığı döngüden çıkmalı */
    SYNC_VICTIM,      /* kilitlenme kurbanı seçildi: elindeki TÜM kilitleri
                         bırakmalı, sonra baştan denemeli */
    SYNC_ERROR        /* hatalı kullanım veya sistem hatası */
} SyncResult;

/* Bir iş parçacığının o anki durumu */
typedef enum {
    THREAD_RUNNING = 0,     /* çalışıyor veya sleep içinde */
    THREAD_WAIT_LOCK,       /* bir kilidin boşalmasını bekliyor */
    THREAD_WAIT_NOT_FULL,   /* tamponda yer açılmasını bekliyor */
    THREAD_WAIT_NOT_EMPTY,  /* tampona öğe gelmesini bekliyor */
    THREAD_FINISHED         /* işini bitirdi */
} ThreadState;

/* İzlenen kilit. Alanlara doğrudan erişmeyin, fonksiyonları kullanın. */
typedef struct {
    pthread_mutex_t mutex;
    int id;                 /* kayıttaki sıra numarası (0, 1, 2, ...) */
} SyncLock;

/* ---------- Başlatma ve kapatma (main.c) ---------- */

/* Kaydı hazırlar. Diğer bütün fonksiyonlardan önce bir kez çağrılır. */
SyncResult sync_init(void);

/* Kaydı temizler. Bütün iş parçacıkları join edildikten sonra çağrılır. */
void sync_destroy(void);

/*
 * Kapanışı başlatır. Kilit bekleyenler kısa sürede SYNC_STOPPED ile döner.
 * Tamponda bekleyenleri uyandırmak için ardından her tampon için
 * buffer_wake_all çağrılmalıdır.
 */
void sync_request_stop(void);

/* Kapanış başladıysa true. Üretici/tüketici döngüsünün koşuludur. */
bool sync_should_stop(void);

/* ---------- İş parçacığı kaydı (producer.c, consumer.c) ---------- */

/*
 * Çağıran iş parçacığını verilen adla ("P1", "C3") kaydeder. Her üretici ve
 * tüketici, fonksiyonunun İLK satırında bunu çağırmalıdır.
 * Dönüş: iş parçacığı numarası (0, 1, 2, ...), yer yoksa SYNC_NONE.
 */
int sync_thread_register(const char *name);

/* İş parçacığı bitmeden hemen önce çağırır; durumu THREAD_FINISHED olur. */
void sync_thread_finish(void);

/* ---------- Kilit işlemleri ---------- */

/* Kilidi kurar ve kayda ekler. name: logda görünecek ad, örn. "A". */
SyncResult sync_lock_init(SyncLock *lock, const char *name);
void       sync_lock_destroy(SyncLock *lock);

/*
 * Kilidi alır, gerekirse bekler. Yalnızca SYNC_OK dönerse kilit bizdedir.
 *   SYNC_STOPPED : kilit alınmadı, program kapanıyor
 *   SYNC_VICTIM  : kilit alınmadı, eldeki diğer kilitler bırakılmalı
 *   SYNC_ERROR   : kayıtsız iş parçacığı veya kilit zaten bizde
 * "Kilidi aldı / bıraktı" logunu bu katman yazar, çağıranın yazması gerekmez.
 */
SyncResult sync_lock(SyncLock *lock);

/* Kilidi bırakır. Kilidi yalnızca sahibi bırakabilir. */
SyncResult sync_unlock(SyncLock *lock);

/*
 * Koşul değişkeninde bekler. Kilit çağırandayken çağrılır; beklerken kilit
 * bırakılır, dönüşte SYNC_STOPPED olsa bile YENİDEN çağırandadır.
 * Sebepsiz uyanma olabileceği için her zaman while döngüsünde kullanılır.
 *   reason: THREAD_WAIT_NOT_FULL veya THREAD_WAIT_NOT_EMPTY
 * Başka bir kilit de eldeyken çağrılmamalıdır.
 */
SyncResult sync_wait(pthread_cond_t *cond, SyncLock *lock, ThreadState reason);

/* ---------- İzleme (deadlock.c, metrics.c) ---------- */

/* Bir iş parçacığının anlık bilgisi */
typedef struct {
    char        name[SYNC_NAME_LEN];
    ThreadState state;
    int         waiting_lock;   /* THREAD_WAIT_LOCK ise beklenen kilidin,
                                   tamponda bekliyorsa o tamponun kilidinin
                                   numarası; beklemiyorsa SYNC_NONE */
    double      waiting_ms;     /* şu anki bekleyiş kaç ms'dir sürüyor */
    double      lock_wait_ms;   /* biten kilit bekleyişlerinin toplamı */
    double      cond_wait_ms;   /* biten dolu/boş tampon bekleyişleri toplamı */
    unsigned long wait_count;   /* biten bekleyiş sayısı (ortalama için) */
} ThreadInfo;

/* Bir kilidin anlık bilgisi */
typedef struct {
    char name[SYNC_NAME_LEN];
    int  owner;                    /* sahibin numarası veya SYNC_NONE */
    int  waiter_count;             /* şu an bu kilidi bekleyen sayısı */
    unsigned long acquire_count;   /* toplam kaç kez alındı */
    unsigned long contention_count;/* kaç kez beklemek gerekti (çekişme) */
} LockInfo;

/* Sistemin tek bir andaki fotoğrafı. Dizi sırası = numara. */
typedef struct {
    int        thread_count;
    int        lock_count;
    ThreadInfo threads[SYNC_MAX_THREADS];
    LockInfo   locks[SYNC_MAX_LOCKS];
} SyncSnapshot;

/*
 * Tutarlı bir fotoğraf çeker (bütün alanlar aynı ana aittir).
 * Bekleme grafiği kenarı şöyle bulunur:
 *   threads[i].state == THREAD_WAIT_LOCK ve
 *   locks[threads[i].waiting_lock].owner == j   =>   kenar: i -> j
 * Yalnızca THREAD_WAIT_LOCK kenar oluşturur. Boş tamponda bekleyen bir
 * tüketici blokedir ama tek başına kilitlenme sayılmaz.
 */
void sync_snapshot(SyncSnapshot *out);

/*
 * thread_id'yi kurban seçer; onun sync_lock çağrısı SYNC_VICTIM ile döner.
 * lock_id, fotoğrafta beklediği kilittir. Fotoğraftan sonra durum değişmiş
 * ve artık o kilidi beklemiyorsa hiçbir şey yapmaz ve false döner.
 */
bool sync_set_victim(int thread_id, int lock_id);

#endif /* SYNC_H */
