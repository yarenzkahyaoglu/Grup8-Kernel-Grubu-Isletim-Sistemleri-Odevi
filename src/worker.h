/*
 * worker.h - main'in her üretici ve tüketici iş parçacığına verdiği bilgiler
 *
 * main.c bu yapıyı config'e göre doldurur ve pthread_create ile
 * producer_run veya consumer_run fonksiyonuna gönderir.
 *
 *     P1>A    : in = NULL,  out = &A   (üretici)
 *     A>C1    : in = &A,    out = NULL (tüketici)
 *     B>C3>A  : in = &B,    out = &A   (zincir tüketici)
 */
#ifndef WORKER_H
#define WORKER_H

#include "buffer.h"

typedef struct {
    const char *name;           /* "P1", "C3" */
    Buffer     *in;             /* öğe alınan tampon, yoksa NULL */
    Buffer     *out;            /* öğe eklenen tampon, yoksa NULL */
    int         interval_ms;    /* her öğeden sonra beklenecek süre (ms) */
    bool        deadlock_mode;  /* config'te mode:deadlock satırı var mı */
} WorkerArgs;

#endif /* WORKER_H */
