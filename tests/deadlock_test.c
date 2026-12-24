/*
 * deadlock_test.c - Gerçek iş parçacığı olmadan bekleme grafiği,
 * DFS döngü tespiti ve kurban seçimi birim testleri.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "../src/deadlock.h"

static int passed = 0;
static int failed = 0;

static void check(const char *name, bool condition)
{
    if (condition) {
        printf("[GEÇTİ] %s\n", name);
        passed++;
    } else {
        printf("[KALDI] %s\n", name);
        failed++;
    }
}

int main(void)
{
    int cycle[SYNC_MAX_THREADS];
    int len = 0;

    /* Test 1: İki düğümlü basit döngü (0 -> 1 -> 0) */
    WaitForGraph g1;
    memset(&g1, 0, sizeof g1);
    g1.node_count = 2;
    g1.adj[0][1] = true;
    g1.adj[1][0] = true;
    check("2 düğümlü döngü tespit edildi",
          deadlock_find_cycle(&g1, cycle, &len) && len == 2);

    /* Test 2: Kuyruklu 3 düğümlü döngü (0 -> 1 -> 2 -> 3 -> 1)
       0 düğümü döngünün dışında kalmalı, yalnızca [1,2,3] dönmeli */
    WaitForGraph g2;
    memset(&g2, 0, sizeof g2);
    g2.node_count = 4;
    g2.adj[0][1] = true;
    g2.adj[1][2] = true;
    g2.adj[2][3] = true;
    g2.adj[3][1] = true;
    bool has_zero = false;
    bool found2 = deadlock_find_cycle(&g2, cycle, &len);
    for (int i = 0; i < len; i++) {
        if (cycle[i] == 0)
            has_zero = true;
    }
    check("Kuyruklu döngüde sadece [1,2,3] (uzunluk 3) bulundu",
          found2 && len == 3 && !has_zero);

    /* Test 3: Döngüsüz elmas grafiği (sahte alarm vermemeli) */
    WaitForGraph g3;
    memset(&g3, 0, sizeof g3);
    g3.node_count = 4;
    g3.adj[0][1] = true;
    g3.adj[0][2] = true;
    g3.adj[1][3] = true;
    g3.adj[2][3] = true;
    check("Döngüsüz elmas grafiğinde alarm yok",
          !deadlock_find_cycle(&g3, cycle, &len));

    /* Test 4: Bağlantısız grafik (döngü ikinci bileşende: 4 -> 5 -> 4) */
    WaitForGraph g4;
    memset(&g4, 0, sizeof g4);
    g4.node_count = 6;
    g4.adj[0][1] = true;
    g4.adj[4][5] = true;
    g4.adj[5][4] = true;
    check("Bağlantısız grafikte ikinci bileşendeki döngü bulundu",
          deadlock_find_cycle(&g4, cycle, &len) && len == 2);

    /* Test 5: SyncSnapshot üzerinde bloke (koşul) vs kilitlenme ayrımı */
    SyncSnapshot snap;
    memset(&snap, 0, sizeof snap);
    snap.thread_count = 3;
    snap.lock_count = 2;

    strcpy(snap.locks[0].name, "A");
    strcpy(snap.locks[1].name, "B");
    snap.locks[0].owner = 0;  /* C1, A'yı tutuyor */
    snap.locks[1].owner = 1;  /* C2, B'yi tutuyor */

    strcpy(snap.threads[0].name, "C1");
    snap.threads[0].state = THREAD_WAIT_NOT_EMPTY; /* sadece bloke */
    snap.threads[0].waiting_lock = 1;

    strcpy(snap.threads[1].name, "C2");
    snap.threads[1].state = THREAD_WAIT_LOCK;
    snap.threads[1].waiting_lock = 0;
    snap.threads[1].waiting_ms = 250.0;

    strcpy(snap.threads[2].name, "P1");
    snap.threads[2].state = THREAD_RUNNING;
    snap.threads[2].waiting_lock = SYNC_NONE;

    WaitForGraph g5;
    deadlock_build_graph(&snap, &g5);
    check("Koşul değişkeninde bloke olan iş parçacığı kilitlenme sayılmadı",
          !deadlock_find_cycle(&g5, cycle, &len));

    /* Şimdi C1 de gerçek kilit beklesin (B'yi 40 ms'dir bekliyor) */
    snap.threads[0].state = THREAD_WAIT_LOCK;
    snap.threads[0].waiting_ms = 40.0;

    deadlock_build_graph(&snap, &g5);
    bool found5 = deadlock_find_cycle(&g5, cycle, &len);
    int victim = deadlock_select_victim(&snap, cycle, len, SYNC_NONE);
    check("Gerçek karşılıklı beklemede döngü bulundu ve en az bekleyen (C1) kurban seçildi",
          found5 && len == 2 && victim == 0);

    printf("\nToplam: %d geçti, %d kaldı\n", passed, failed);
    return (failed == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}