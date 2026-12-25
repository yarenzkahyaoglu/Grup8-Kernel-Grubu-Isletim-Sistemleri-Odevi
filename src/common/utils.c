/*
 * utils.c - Zaman ölçümü ve satırları karışmayan log
 */
#include "utils.h"

#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <time.h>

/* Log satırlarını ve aşağıdaki iki değişkeni korur */
static pthread_mutex_t log_mutex = PTHREAD_MUTEX_INITIALIZER;
static FILE  *log_file  = NULL;   /* NULL ise ekrana yazılır */
static double log_start = -1.0;   /* logun sıfır anı; -1: henüz başlamadı */

double time_now_ms(void)
{
    struct timespec now;

    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec * 1000.0 + (double)now.tv_nsec / 1000000.0;
}

void sleep_ms(int ms)
{
    struct timespec remaining;

    if (ms <= 0)
        return;
    remaining.tv_sec = ms / 1000;
    remaining.tv_nsec = (long)(ms % 1000) * 1000000L;

    /* Uyku bir sinyalle bölünürse kalan süre kadar yeniden uyunur */
    while (nanosleep(&remaining, &remaining) == -1 && errno == EINTR)
        ;
}

int log_open(const char *path)
{
    int result = 0;

    pthread_mutex_lock(&log_mutex);
    log_start = time_now_ms();
    if (path != NULL) {
        log_file = fopen(path, "w");
        if (log_file == NULL)
            result = -1;
        else
            /* Her satır hemen diske gitsin: program Ctrl+C ile kesilse bile
               o ana kadarki log kaybolmaz */
            setvbuf(log_file, NULL, _IOLBF, BUFSIZ);
    }
    pthread_mutex_unlock(&log_mutex);
    return result;
}

void log_close(void)
{
    pthread_mutex_lock(&log_mutex);
    if (log_file != NULL) {
        fclose(log_file);
        log_file = NULL;
    }
    pthread_mutex_unlock(&log_mutex);
}

void log_event(const char *format, ...)
{
    va_list args;

    /* Satırın tamamı kilit altında yazılır, araya başka satır giremez.
       Zaman da kilit altında okunur, böylece log zaman sırasında olur. */
    pthread_mutex_lock(&log_mutex);
    FILE *out = (log_file != NULL) ? log_file : stdout;
    double now = time_now_ms();
    if (log_start < 0)
        log_start = now;

    fprintf(out, "[%10.3f ms] ", now - log_start);
    va_start(args, format);
    vfprintf(out, format, args);
    va_end(args);
    fputc('\n', out);
    pthread_mutex_unlock(&log_mutex);
}
