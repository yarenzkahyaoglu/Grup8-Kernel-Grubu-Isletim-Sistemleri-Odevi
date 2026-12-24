/*
 * consumer.h - Tüketici ve zincir tüketici iş parçacığı modülü
 */
#ifndef CONSUMER_H
#define CONSUMER_H

/* pthread_create giriş noktası; arg olarak WorkerArgs * alır. */
void *consumer_run(void *arg);

#endif /* CONSUMER_H */