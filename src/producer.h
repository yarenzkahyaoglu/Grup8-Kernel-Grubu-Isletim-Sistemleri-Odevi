/*
 * producer.h - Üretici iş parçacığı modülü
 */
#ifndef PRODUCER_H
#define PRODUCER_H

/* pthread_create giriş noktası; arg olarak WorkerArgs * alır. */
void *producer_run(void *arg);

#endif /* PRODUCER_H */