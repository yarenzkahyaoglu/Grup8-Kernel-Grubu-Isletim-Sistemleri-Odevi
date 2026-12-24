/*
 * sync.c - Kilit (mutex) ve bekleme katmanı
 *
 * İki tür kilit vardır, karıştırmayın:
 *   1) SyncLock.mutex : tamponu koruyan asıl kilit
 *   2) registry_mutex : "kim neyi bekliyor, kilit kimde" kaydını koruyan
 *                       iç kilit. Çok kısa tutulur ve elindeyken asla başka
 *                       bir kilit beklenmez; bu yüzden kendisi kilitlenmeye
 *                       yol açamaz.
 *
 * Kayıttaki sahiplik bilgisi her zaman doğrudur:
 *   - Kilit alındıktan SONRA "sahibi benim" yazılır.
 *   - Kilit bırakılmadan ÖNCE "sahibi yok" yazılır.
 * Arada kayıt kısa süre "sahibi yok" diyebilir ama asla yanlış kişiyi
 * göstermez. Böylece bekleme grafiğinde sahte döngü oluşmaz.
 */
#include "sync.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "common/utils.h"

/* Kilit beklerken bu aralıkla uyanıp "kurban mıyım, program kapanıyor mu"
   diye bakılır. Kilit boşalırsa bu süre beklenmez, hemen alınır. */
#define LOCK_CHECK_MS 20

/* ---------- Ortak kayıt: hepsi registry_mutex ile korunur ---------- */
static pthread_mutex_t registry_mutex = PTHREAD_MUTEX_INITIALIZER;
static SyncSnapshot    registry;                       /* asıl kayıt */
static double          wait_start[SYNC_MAX_THREADS];   /* bekleyiş başlangıcı */
static bool            is_victim[SYNC_MAX_THREADS];    /* kurban seçildi mi */

/* Kapanış bayrağı. Kilitsiz okunup yazıldığı için atomik olmalıdır. */
static atomic_bool stop_requested;

/* Her iş parçacığının kendi numarası (_Thread_local: herkese ayrı kopya) */
static _Thread_local int my_id = SYNC_NONE;

/* Kendi adımız. Ad kayıttan sonra değişmediği için kilit gerekmez. */
static const char *my_name(void)
{
    return registry.threads[my_id].name;
}

static const char *lock_name(const SyncLock *lock)
{
    return registry.locks[lock->id].name;
}

/* ---------- Başlatma ve kapatma ---------- */

SyncResult sync_init(void)
{
    pthread_mutex_lock(&registry_mutex);
    memset(&registry, 0, sizeof registry);
    memset(is_victim, 0, sizeof is_victim);
    pthread_mutex_unlock(&registry_mutex);

    atomic_store(&stop_requested, false);
    return SYNC_OK;
}

void sync_destroy(void)
{
    pthread_mutex_lock(&registry_mutex);
    memset(&registry, 0, sizeof registry);
    pthread_mutex_unlock(&registry_mutex);
}

void sync_request_stop(void)
{
    atomic_store(&stop_requested, true);
}

bool sync_should_stop(void)
{
    return atomic_load(&stop_requested);
}

/* ---------- İş parçacığı kaydı ---------- */

int sync_thread_register(const char *name)
{
    pthread_mutex_lock(&registry_mutex);
    if (registry.thread_count < SYNC_MAX_THREADS) {
        my_id = registry.thread_count++;
        ThreadInfo *info = &registry.threads[my_id];
        snprintf(info->name, sizeof info->name, "%s", name);
        info->state = THREAD_RUNNING;
        info->waiting_lock = SYNC_NONE;
    } else {
        my_id = SYNC_NONE;
    }
    pthread_mutex_unlock(&registry_mutex);
    return my_id;
}

void sync_thread_finish(void)
{
    if (my_id == SYNC_NONE)
        return;
    pthread_mutex_lock(&registry_mutex);
    registry.threads[my_id].state = THREAD_FINISHED;
    pthread_mutex_unlock(&registry_mutex);
}

/* ---------- Kayıt yardımcıları (registry_mutex eldeyken çağrılır) ---------- */

/* Bekleyişin başladığını yazar ve süreyi başlatır */
static void wait_begin(int lock_id, ThreadState reason)
{
    registry.threads[my_id].state = reason;
    registry.threads[my_id].waiting_lock = lock_id;
    wait_start[my_id] = time_now_ms();
    is_victim[my_id] = false;
}

/* Bekleyişi bitirir ve geçen süreyi ilgili toplama ekler */
static void wait_end(void)
{
    ThreadInfo *info = &registry.threads[my_id];
    double elapsed = time_now_ms() - wait_start[my_id];

    if (info->state == THREAD_WAIT_LOCK)
        info->lock_wait_ms += elapsed;
    else
        info->cond_wait_ms += elapsed;
    info->wait_count++;
    info->state = THREAD_RUNNING;
    info->waiting_lock = SYNC_NONE;
    is_victim[my_id] = false;
}

/* Kilit şu an çağıran iş parçacığında mı? (registry_mutex'i kendisi alır) */
static bool owned_by_me(const SyncLock *lock)
{
    pthread_mutex_lock(&registry_mutex);
    bool mine = (my_id != SYNC_NONE &&
                 registry.locks[lock->id].owner == my_id);
    pthread_mutex_unlock(&registry_mutex);
    return mine;
}

/* ---------- Kilit işlemleri ---------- */

SyncResult sync_lock_init(SyncLock *lock, const char *name)
{
    if (pthread_mutex_init(&lock->mutex, NULL) != 0)
        return SYNC_ERROR;

    pthread_mutex_lock(&registry_mutex);
    bool has_room = registry.lock_count < SYNC_MAX_LOCKS;
    if (has_room) {
        lock->id = registry.lock_count++;
        LockInfo *info = &registry.locks[lock->id];
        snprintf(info->name, sizeof info->name, "%s", name);
        info->owner = SYNC_NONE;
    }
    pthread_mutex_unlock(&registry_mutex);

    if (!has_room) {
        pthread_mutex_destroy(&lock->mutex);
        return SYNC_ERROR;
    }
    return SYNC_OK;
}

void sync_lock_destroy(SyncLock *lock)
{
    pthread_mutex_destroy(&lock->mutex);
}

/*
 * Kilit doluyken bekleme döngüsü. Sınırsız pthread_mutex_lock yerine kısa
 * süreli pthread_mutex_timedlock kullanılır; aksi hâlde kilitlenen iş
 * parçacığı kurban seçildiğini hiçbir zaman öğrenemezdi.
 */
static SyncResult wait_for_mutex(SyncLock *lock)
{
    for (;;) {
        struct timespec deadline;
        clock_gettime(CLOCK_REALTIME, &deadline);  /* timedlock bunu ister */
        deadline.tv_nsec += LOCK_CHECK_MS * 1000000L;
        if (deadline.tv_nsec >= 1000000000L) {
            deadline.tv_sec++;
            deadline.tv_nsec -= 1000000000L;
        }

        int rc = pthread_mutex_timedlock(&lock->mutex, &deadline);
        if (rc == 0)
            return SYNC_OK;
        if (rc != ETIMEDOUT)
            return SYNC_ERROR;

        /* Süre doldu, kilit hâlâ başkasında: vazgeçmemiz istendi mi? */
        if (sync_should_stop())
            return SYNC_STOPPED;
        pthread_mutex_lock(&registry_mutex);
        bool victim = is_victim[my_id];
        pthread_mutex_unlock(&registry_mutex);
        if (victim)
            return SYNC_VICTIM;
    }
}

SyncResult sync_lock(SyncLock *lock)
{
    /* Kayıtsız iş parçacığı veya aynı kilidi ikinci kez alma: hatalı kullanım */
    if (my_id == SYNC_NONE || owned_by_me(lock))
        return SYNC_ERROR;

    LockInfo *info = &registry.locks[lock->id];
    SyncResult result = SYNC_OK;

    /* Önce beklemeden dene. Kilit doluysa bu bir kaynak çekişmesidir. */
    bool waited = (pthread_mutex_trylock(&lock->mutex) != 0);
    if (waited) {
        pthread_mutex_lock(&registry_mutex);
        wait_begin(lock->id, THREAD_WAIT_LOCK);
        info->waiter_count++;
        info->contention_count++;
        pthread_mutex_unlock(&registry_mutex);

        result = wait_for_mutex(lock);
    }

    /* Bekleyişin bitişi ve yeni sahip tek adımda yazılır */
    pthread_mutex_lock(&registry_mutex);
    if (waited) {
        wait_end();
        info->waiter_count--;
    }
    if (result == SYNC_OK) {
        info->owner = my_id;
        info->acquire_count++;
    }
    pthread_mutex_unlock(&registry_mutex);

    if (result == SYNC_OK)
        log_event("%s, %s kilidini aldı", my_name(), lock_name(lock));
    else if (result == SYNC_VICTIM)
        log_event("%s, %s kilidini beklemekten vazgeçti (kilitlenme kurbanı)",
                  my_name(), lock_name(lock));
    return result;
}

SyncResult sync_unlock(SyncLock *lock)
{
    if (!owned_by_me(lock))
        return SYNC_ERROR;

    /* Log, kilit hâlâ bizdeyken yazılır. Sonra yazılsaydı yeni sahibin
       "aldı" satırı bizim "bıraktı" satırımızdan önce görünebilirdi. */
    log_event("%s, %s kilidini bıraktı", my_name(), lock_name(lock));

    pthread_mutex_lock(&registry_mutex);
    registry.locks[lock->id].owner = SYNC_NONE;
    pthread_mutex_unlock(&registry_mutex);

    pthread_mutex_unlock(&lock->mutex);
    return SYNC_OK;
}

SyncResult sync_wait(pthread_cond_t *cond, SyncLock *lock, ThreadState reason)
{
    if (!owned_by_me(lock))
        return SYNC_ERROR;

    /* Bayrağa kilit eldeyken bakılır. buffer_wake_all da aynı kilidi aldığı
       için kapanış sinyali "baktım" ile "uyudum" arasında kaçırılamaz. */
    if (sync_should_stop())
        return SYNC_STOPPED;

    log_event("%s, %s tamponu %s olduğu için bekliyor (kilidi bıraktı)",
              my_name(), lock_name(lock),
              reason == THREAD_WAIT_NOT_FULL ? "dolu" : "boş");

    /* pthread_cond_wait kilidi bırakacak: sahipliği önceden sil */
    pthread_mutex_lock(&registry_mutex);
    registry.locks[lock->id].owner = SYNC_NONE;
    wait_begin(lock->id, reason);
    pthread_mutex_unlock(&registry_mutex);

    /* Kilidi bırakıp uyur, uyanınca kilidi yeniden almış olarak döner */
    int rc = pthread_cond_wait(cond, &lock->mutex);

    pthread_mutex_lock(&registry_mutex);
    wait_end();
    registry.locks[lock->id].owner = my_id;
    pthread_mutex_unlock(&registry_mutex);

    log_event("%s uyandı, %s kilidini yeniden aldı",
              my_name(), lock_name(lock));

    if (rc != 0)
        return SYNC_ERROR;
    return sync_should_stop() ? SYNC_STOPPED : SYNC_OK;
}

/* ---------- İzleme ---------- */

void sync_snapshot(SyncSnapshot *out)
{
    /* Kayıt tek seferde kopyalandığı için bütün alanlar aynı ana aittir */
    pthread_mutex_lock(&registry_mutex);
    *out = registry;
    double now = time_now_ms();
    for (int i = 0; i < out->thread_count; i++) {
        bool waiting = (out->threads[i].waiting_lock != SYNC_NONE);
        out->threads[i].waiting_ms = waiting ? now - wait_start[i] : 0.0;
    }
    pthread_mutex_unlock(&registry_mutex);
}

bool sync_set_victim(int thread_id, int lock_id)
{
    bool marked = false;

    pthread_mutex_lock(&registry_mutex);
    if (thread_id >= 0 && thread_id < registry.thread_count) {
        const ThreadInfo *info = &registry.threads[thread_id];
        /* Fotoğraftan bu yana kilidi almış olabilir, yeniden denetle */
        if (info->state == THREAD_WAIT_LOCK && info->waiting_lock == lock_id) {
            is_victim[thread_id] = true;
            marked = true;
        }
    }
    pthread_mutex_unlock(&registry_mutex);
    return marked;
}
