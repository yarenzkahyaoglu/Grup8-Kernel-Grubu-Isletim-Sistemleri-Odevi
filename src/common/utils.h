/*
 * utils.h - Bütün modüllerin kullandığı ortak yardımcılar: zaman ve log
 */
#ifndef UTILS_H
#define UTILS_H

/*
 * Milisaniye cinsinden geçen zaman. Sistem saati değişse bile geri gitmez;
 * bu yüzden süre ölçmek için kullanılır (iki değerin farkı alınır).
 */
double time_now_ms(void);

/*
 * Çağıran iş parçacığını verilen süre (ms) kadar uyutur. 0 veya negatif
 * değerde beklemez. Elde kilit varken çağrılırsa kilit bırakılmaz.
 */
void sleep_ms(int ms);

/*
 * Log dosyasını açar ve log saatini sıfırlar. İş parçacıkları başlamadan
 * önce çağrılır. path NULL ise veya hiç çağrılmazsa log ekrana yazılır.
 * Dönüş: başarılıysa 0, dosya açılamazsa -1.
 */
int log_open(const char *path);

/* Log dosyasını kapatır. Bütün join'lerden sonra çağrılır. */
void log_close(void);

/*
 * printf gibi kullanılır, satır sonunu kendisi ekler:
 *     log_event("%s, %d öğesini üretti", "P1", 42);
 *     [    12.345 ms] P1, 42 öğesini üretti
 * Aynı anda birçok iş parçacığı çağırabilir, satırlar birbirine karışmaz.
 */
void log_event(const char *format, ...) __attribute__((format(printf, 1, 2)));

#endif /* UTILS_H */
