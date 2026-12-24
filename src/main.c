/*
 * main.c - Programın giriş noktası
 *
 * Kullanım: ./uygulama <config dosyası> [log dosyası]
 *
 * Akış:
 *   1. Config dosyasını oku
 *   2. Logu, senkronizasyon kaydını ve tamponları kur
 *   3. Kilitlenme izleyicisini, ardından üretici ve tüketicileri başlat
 *   4. Config'teki t saniye kadar bekle
 *   5. Kapanışı başlat, uyuyanları uyandır, hepsini join ile bekle
 *   6. Sayıları doğrula, performans sonuçlarını yazdır, belleği geri ver
 */
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#include "buffer.h"
#include "common/utils.h"
#include "config.h"
#include "consumer.h"
#include "deadlock.h"
#include "metrics.h"
#include "producer.h"
#include "sync.h"
#include "worker.h"

#define DEFAULT_LOG_PATH "calisma.log"

/*
 * Programın bütün durumu. Diziler büyük olduğu için ve iş parçacıkları
 * adreslerini kullandığı için yığında (stack) değil, static tutulur.
 */
static Config     config;
static Buffer     buffers[SYNC_MAX_LOCKS];
static WorkerArgs worker_args[SYNC_MAX_THREADS];
static pthread_t  threads[SYNC_MAX_THREADS];

/* İlk count tamponu geri verir */
static void destroy_buffers(int count)
{
    for (int i = 0; i < count; i++)
        buffer_destroy(&buffers[i]);
}

/* Config'teki bütün tamponları kurar. Dönüş: başarılıysa 0, değilse -1. */
static int create_buffers(void)
{
    for (int i = 0; i < config.buffer_count; i++) {
        const BufferConfig *bc = &config.buffers[i];
        if (buffer_init(&buffers[i], bc->name, bc->capacity) != SYNC_OK) {
            fprintf(stderr, "Hata: %s tamponu kurulamadı\n", bc->name);
            destroy_buffers(i);      /* kurulmuş olanları geri ver */
            return -1;
        }
    }
    return 0;
}

/* Config'teki tampon numarasını adrese çevirir (SYNC_NONE ise NULL) */
static Buffer *buffer_at(int index)
{
    return index == SYNC_NONE ? NULL : &buffers[index];
}

/*
 * Üretici ve tüketicileri başlatır.
 * Dönüş: başlatılabilen iş parçacığı sayısı. config.thread_count'tan azsa
 * hata olmuştur; çağıran, başlayanları yine de kapatmalıdır.
 */
static int start_workers(void)
{
    for (int i = 0; i < config.thread_count; i++) {
        const ThreadConfig *tc = &config.threads[i];
        WorkerArgs *args = &worker_args[i];

        args->name = tc->name;
        args->in = buffer_at(tc->in);
        args->out = buffer_at(tc->out);
        args->interval_ms = tc->interval_ms;
        args->deadlock_mode = config.deadlock_mode;

        /* Girdi tamponu olmayan üreticidir, diğerleri tüketicidir */
        void *(*run)(void *) = (args->in == NULL) ? producer_run : consumer_run;

        int rc = pthread_create(&threads[i], NULL, run, args);
        if (rc != 0) {
            fprintf(stderr, "Hata: %s başlatılamadı: %s\n",
                    tc->name, strerror(rc));
            return i;
        }
    }
    return config.thread_count;
}

/* Belirtilen süre kadar bekler; sleep erken dönerse kalan süreyi tamamlar */
static void wait_seconds(int seconds)
{
    unsigned int remaining = (unsigned int)seconds;

    while (remaining > 0)
        remaining = sleep(remaining);
}

/* Başlatılmış iş parçacıklarını düzgün biçimde kapatır */
static void stop_workers(int started)
{
    /* Sıra önemli: önce bayrak, sonra uyandırma. Tersi olsaydı uyanan iş
       parçacığı bayrağı görmeden yeniden uyuyabilirdi. */
    sync_request_stop();
    for (int i = 0; i < config.buffer_count; i++)
        buffer_wake_all(&buffers[i]);

    for (int i = 0; i < started; i++)
        pthread_join(threads[i], NULL);
}

/*
 * Doğruluk denetimi: her tamponda eklenen = çıkarılan + kalan olmalıdır.
 * Tutmazsa öğe kaybolmuş veya iki kez alınmış, yani yarış durumu vardır.
 */
static bool verify_buffers(void)
{
    bool all_ok = true;

    printf("\nTampon denetimi (eklenen = çıkarılan + kalan)\n");
    for (int i = 0; i < config.buffer_count; i++) {
        unsigned long total_put, total_get;
        int count;

        buffer_stats(&buffers[i], &total_put, &total_get, &count);
        bool ok = (total_put == total_get + (unsigned long)count);
        printf("  %s: %lu = %lu + %d  %s\n", buffers[i].name,
               total_put, total_get, count, ok ? "DOĞRU" : "HATALI");
        all_ok = all_ok && ok;
    }
    return all_ok;
}

/*
 * Kurulumu bitmiş sistemi çalıştırır: başlat, bekle, kapat, raporla.
 * Dönüş: her şey yolundaysa true.
 */
static bool run_simulation(void)
{
    /* İzleyici önce başlar, ilk andaki kilitlenmeyi de görebilsin */
    if (deadlock_start() != 0) {
        fprintf(stderr, "Hata: kilitlenme izleyicisi başlatılamadı\n");
        return false;
    }

    double start = time_now_ms();
    int started = start_workers();
    bool all_started = (started == config.thread_count);

    if (all_started) {
        printf("%d iş parçacığı, %d tampon, %d saniye çalışıyor...\n",
               config.thread_count, config.buffer_count, config.duration_sec);
        wait_seconds(config.duration_sec);
    }
    double elapsed_ms = time_now_ms() - start;

    stop_workers(started);
    deadlock_stop();

    if (!all_started)
        return false;

    bool ok = verify_buffers();
    metrics_report(buffers, config.buffer_count, elapsed_ms);
    return ok;
}

int main(int argc, char *argv[])
{
    if (argc < 2 || argc > 3) {
        fprintf(stderr, "Kullanım: %s <config dosyası> [log dosyası]\n",
                argv[0]);
        return EXIT_FAILURE;
    }
    const char *log_path = (argc == 3) ? argv[2] : DEFAULT_LOG_PATH;

    /* Hata mesajını satır numarasıyla birlikte config_load yazar */
    if (config_load(argv[1], &config) != 0)
        return EXIT_FAILURE;

    if (log_open(log_path) != 0) {
        fprintf(stderr, "Hata: %s log dosyası açılamadı\n", log_path);
        return EXIT_FAILURE;
    }

    /* Her adım yalnızca bir önceki başarılıysa yapılır, sonra ters sırada
       geri alınır */
    bool ok = false;
    if (sync_init() == SYNC_OK) {
        if (create_buffers() == 0) {
            ok = run_simulation();
            destroy_buffers(config.buffer_count);
        }
        sync_destroy();
    }
    log_close();

    if (ok)
        printf("\nAyrıntılı log: %s\n", log_path);
    return ok ? EXIT_SUCCESS : EXIT_FAILURE;
}
