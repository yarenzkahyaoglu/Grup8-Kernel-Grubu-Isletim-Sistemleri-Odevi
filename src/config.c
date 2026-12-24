/*
 * config.c - Simülasyon yapılandırma dosyası ayrıştırıcısı
 *
 * PDF'te belirtilen biçim (// ve # yorumları ile boş satırlar atlanır):
 *   A[22]      // paylaşılan A tamponunun boyutu
 *   B[12]      // paylaşılan B tamponunun boyutu
 *   t:20       // çalışma süresi (saniye)
 *   mode:deadlock  // isteğe bağlı: Deney 3 için (varsayılan: normal)
 *   P1>A       // üretici P1, A tamponuna yazar
 *   A>C1       // tüketici C1, A tamponundan okur
 *   B>C3>A     // zincir tüketici C3, B'den okuyup A'ya yazar
 *   P1:2       // P1'in bekleme süresi (ms)
 *   C1:2       // C1'in bekleme süresi (ms)
 *
 * Bağlantı (>) ve bekleme süresi (:) satırları ayrı yazılır; dosyadaki
 * sıralama önemli değildir (3 geçişli okuma yapılır).
 */
#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONFIG_LINE_MAX     512
#define DEFAULT_INTERVAL_MS 0   /* Süresi yazılmayan iş parçacığı için (örn. C3) */

/* Baştaki ve sondaki boşlukları (CRLF '\r' dahil) kırpar */
static char *trim(char *s)
{
    while (*s != '\0' && isspace((unsigned char)*s))
        s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1]))
        s[--len] = '\0';
    return s;
}

/* Satır içi '//' veya '#' yorumundan sonrasını temizler */
static void strip_comment(char *s)
{
    char *slash = strstr(s, "//");
    char *hash  = strchr(s, '#');
    char *cut   = NULL;

    if (slash != NULL && hash != NULL)
        cut = (slash < hash) ? slash : hash;
    else if (slash != NULL)
        cut = slash;
    else
        cut = hash;

    if (cut != NULL)
        *cut = '\0';
}

/* Tampon ve iş parçacığı adlarının güvenli karakterlerden oluştuğunu denetler */
static bool is_valid_name(const char *s)
{
    size_t len = strlen(s);
    if (len == 0 || len >= SYNC_NAME_LEN)
        return false;

    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (isspace(c) || c == ':' || c == '>' || c == '=' ||
            c == '[' || c == ']' || c == '#' || c == '/') {
            return false;
        }
    }
    return true;
}

/* Yapılandırma anahtar kelimeleri tampon veya iş parçacığı adı olamaz */
static bool is_reserved_key(const char *s)
{
    return (strcmp(s, "t") == 0 ||
            strcmp(s, "duration") == 0 ||
            strcmp(s, "sure") == 0 ||
            strcmp(s, "mode") == 0);
}

static void copy_name(char dst[SYNC_NAME_LEN], const char *src)
{
    size_t len = strlen(src);
    memcpy(dst, src, len + 1);
}

/* İşaretsiz tam sayı ayrıştırır; isteğe bağlı sonek ("s" veya "ms") kabul eder */
static bool parse_int(const char *s, const char *opt_suffix,
                      int min_val, int *out_val)
{
    if (s == NULL || !isdigit((unsigned char)*s))
        return false;

    errno = 0;
    char *end = NULL;
    long val = strtol(s, &end, 10);
    if (end == s || errno != 0 || val < (long)min_val || val > (long)INT_MAX)
        return false;

    while (*end != '\0' && isspace((unsigned char)*end))
        end++;

    if (*end != '\0') {
        if (opt_suffix == NULL || strcmp(end, opt_suffix) != 0)
            return false;
    }

    *out_val = (int)val;
    return true;
}

static int find_buffer(const Config *cfg, const char *name)
{
    for (int i = 0; i < cfg->buffer_count; i++) {
        if (strcmp(cfg->buffers[i].name, name) == 0)
            return i;
    }
    return SYNC_NONE;
}

static int find_thread(const Config *cfg, const char *name)
{
    for (int i = 0; i < cfg->thread_count; i++) {
        if (strcmp(cfg->threads[i].name, name) == 0)
            return i;
    }
    return SYNC_NONE;
}

static int add_buffer(Config *cfg, const char *name, int capacity,
                      const char *path, int line_no)
{
    if (!is_valid_name(name) || is_reserved_key(name)) {
        fprintf(stderr, "Hata (%s:%d): geçersiz tampon adı '%s'\n",
                path, line_no, name);
        return -1;
    }
    if (find_buffer(cfg, name) != SYNC_NONE) {
        fprintf(stderr, "Hata (%s:%d): '%s' tamponu birden fazla tanımlanmış\n",
                path, line_no, name);
        return -1;
    }
    if (cfg->buffer_count >= SYNC_MAX_LOCKS) {
        fprintf(stderr, "Hata (%s:%d): en fazla %d tampon tanımlanabilir\n",
                path, line_no, SYNC_MAX_LOCKS);
        return -1;
    }

    BufferConfig *bc = &cfg->buffers[cfg->buffer_count++];
    copy_name(bc->name, name);
    bc->capacity = capacity;
    return 0;
}

static int add_thread(Config *cfg, const char *name, int in_idx, int out_idx,
                      const char *path, int line_no)
{
    if (!is_valid_name(name) || is_reserved_key(name)) {
        fprintf(stderr, "Hata (%s:%d): geçersiz iş parçacığı adı '%s'\n",
                path, line_no, name);
        return -1;
    }
    if (find_buffer(cfg, name) != SYNC_NONE) {
        fprintf(stderr, "Hata (%s:%d): '%s' adı zaten bir tampona ait\n",
                path, line_no, name);
        return -1;
    }
    if (find_thread(cfg, name) != SYNC_NONE) {
        fprintf(stderr, "Hata (%s:%d): '%s' iş parçacığı birden fazla tanımlanmış\n",
                path, line_no, name);
        return -1;
    }
    if (cfg->thread_count >= SYNC_MAX_THREADS) {
        fprintf(stderr, "Hata (%s:%d): en fazla %d iş parçacığı tanımlanabilir\n",
                path, line_no, SYNC_MAX_THREADS);
        return -1;
    }

    ThreadConfig *tc = &cfg->threads[cfg->thread_count++];
    copy_name(tc->name, name);
    tc->in = in_idx;
    tc->out = out_idx;
    tc->interval_ms = DEFAULT_INTERVAL_MS;
    return 0;
}

/* Satır tampona sığmadıysa hata verir */
static int check_line_length(FILE *fp, const char *buf,
                             const char *path, int line_no)
{
    if (strchr(buf, '\n') == NULL) {
        int next_ch = fgetc(fp);
        if (next_ch != EOF) {
            ungetc(next_ch, fp);
            fprintf(stderr, "Hata (%s:%d): satır çok uzun (en fazla %d karakter)\n",
                    path, line_no, CONFIG_LINE_MAX - 2);
            return -1;
        }
    }
    return 0;
}

/* A[22] biçimindeki tampon satırını ayrıştırır */
static int parse_buffer_line(Config *cfg, char *line,
                             const char *path, int line_no)
{
    char *lbr = strchr(line, '[');
    char *rbr = strchr(line, ']');

    if (lbr == NULL || rbr == NULL || rbr < lbr ||
        strchr(lbr + 1, '[') != NULL || strchr(rbr + 1, ']') != NULL) {
        fprintf(stderr, "Hata (%s:%d): geçersiz tampon tanımı (örn. A[22])\n",
                path, line_no);
        return -1;
    }
    if (*trim(rbr + 1) != '\0') {
        fprintf(stderr, "Hata (%s:%d): tampon tanımından sonra fazladan metin var\n",
                path, line_no);
        return -1;
    }

    *lbr = '\0';
    *rbr = '\0';
    char *name = trim(line);
    char *cap_str = trim(lbr + 1);

    int cap = 0;
    if (!parse_int(cap_str, NULL, 1, &cap)) {
        fprintf(stderr, "Hata (%s:%d): geçersiz tampon kapasitesi '%s' (en az 1 olmalı)\n",
                path, line_no, cap_str);
        return -1;
    }
    return add_buffer(cfg, name, cap, path, line_no);
}

/* 1. geçiş: tampon tanımları (A[22]), süre (t:20) ve mod (mode:deadlock) */
static int parse_pass1_line(Config *cfg, bool *has_duration, bool *has_mode,
                            char *line, const char *path, int line_no)
{
    if (strchr(line, '[') != NULL || strchr(line, ']') != NULL)
        return parse_buffer_line(cfg, line, path, line_no);

    char *colon = strchr(line, ':');
    if (colon == NULL) {
        fprintf(stderr, "Hata (%s:%d): anlaşılamayan satır '%s'\n",
                path, line_no, line);
        return -1;
    }

    *colon = '\0';
    char *key = trim(line);
    char *val = trim(colon + 1);

    if (*key == '\0') {
        fprintf(stderr, "Hata (%s:%d): ':' öncesinde ad eksik\n",
                path, line_no);
        return -1;
    }

    if (strcmp(key, "mode") == 0) {
        if (*has_mode) {
            fprintf(stderr, "Hata (%s:%d): mode birden fazla tanımlanmış\n",
                    path, line_no);
            return -1;
        }
        if (strcmp(val, "deadlock") == 0) {
            cfg->deadlock_mode = true;
            *has_mode = true;
            return 0;
        }
        if (strcmp(val, "normal") == 0) {
            cfg->deadlock_mode = false;
            *has_mode = true;
            return 0;
        }
        fprintf(stderr, "Hata (%s:%d): bilinmeyen mod '%s' (deadlock veya normal olmalı)\n",
                path, line_no, val);
        return -1;
    }

    if (strcmp(key, "t") == 0 || strcmp(key, "duration") == 0 ||
        strcmp(key, "sure") == 0) {
        if (*has_duration) {
            fprintf(stderr, "Hata (%s:%d): çalışma süresi (t) birden fazla tanımlanmış\n",
                    path, line_no);
            return -1;
        }
        int sec = 0;
        if (!parse_int(val, "s", 1, &sec)) {
            fprintf(stderr, "Hata (%s:%d): geçersiz süre '%s' (en az 1 saniye olmalı)\n",
                    path, line_no, val);
            return -1;
        }
        cfg->duration_sec = sec;
        *has_duration = true;
        return 0;
    }

    /* Diğer key:val satırları iş parçacığı süresidir; 3. geçişte işlenir */
    return 0;
}

/* 2. geçiş: üretici (P1>A), tüketici (A>C1) ve zincir (B>C3>A) bağlantıları */
static int parse_pass2_line(Config *cfg, char *line,
                            const char *path, int line_no)
{
    char *parts[3];
    int count = 0;
    char *cur = line;

    for (;;) {
        if (count >= 3) {
            fprintf(stderr, "Hata (%s:%d): bağlantıda en fazla 3 parça olabilir (örn. B>C3>A)\n",
                    path, line_no);
            return -1;
        }
        char *gt = strchr(cur, '>');
        if (gt != NULL)
            *gt = '\0';
        parts[count++] = trim(cur);
        if (gt == NULL)
            break;
        cur = gt + 1;
    }

    if (count == 2) {
        int b0 = find_buffer(cfg, parts[0]);
        int b1 = find_buffer(cfg, parts[1]);

        if (b0 == SYNC_NONE && b1 != SYNC_NONE) {
            /* P1>A : üretici */
            return add_thread(cfg, parts[0], SYNC_NONE, b1, path, line_no);
        }
        if (b0 != SYNC_NONE && b1 == SYNC_NONE) {
            /* A>C1 : tüketici */
            return add_thread(cfg, parts[1], b0, SYNC_NONE, path, line_no);
        }
        if (b0 != SYNC_NONE && b1 != SYNC_NONE) {
            fprintf(stderr, "Hata (%s:%d): iki tampon doğrudan bağlanamaz (%s>%s)\n",
                    path, line_no, parts[0], parts[1]);
            return -1;
        }
        fprintf(stderr, "Hata (%s:%d): tanımsız tampon ('%s' veya '%s')\n",
                path, line_no, parts[0], parts[1]);
        return -1;
    }

    if (count == 3) {
        /* B>C3>A : zincir tüketici */
        int b_in = find_buffer(cfg, parts[0]);
        int b_out = find_buffer(cfg, parts[2]);

        if (b_in == SYNC_NONE) {
            fprintf(stderr, "Hata (%s:%d): tanımsız girdi tamponu '%s'\n",
                    path, line_no, parts[0]);
            return -1;
        }
        if (b_out == SYNC_NONE) {
            fprintf(stderr, "Hata (%s:%d): tanımsız çıktı tamponu '%s'\n",
                    path, line_no, parts[2]);
            return -1;
        }
        return add_thread(cfg, parts[1], b_in, b_out, path, line_no);
    }

    fprintf(stderr, "Hata (%s:%d): geçersiz bağlantı tanımı\n", path, line_no);
    return -1;
}

/* 3. geçiş: iş parçacığı bekleme süreleri (P1:2, C1:2 vb.) */
static int parse_pass3_line(Config *cfg, bool has_interval[SYNC_MAX_THREADS],
                            char *line, const char *path, int line_no)
{
    char *colon = strchr(line, ':');
    if (colon == NULL)
        return 0;

    *colon = '\0';
    char *key = trim(line);
    char *val = trim(colon + 1);

    if (is_reserved_key(key))
        return 0;

    int tidx = find_thread(cfg, key);
    if (tidx == SYNC_NONE) {
        fprintf(stderr, "Hata (%s:%d): '%s' için tanımsız iş parçacığı adı\n",
                path, line_no, key);
        return -1;
    }
    if (has_interval[tidx]) {
        fprintf(stderr, "Hata (%s:%d): '%s' bekleme süresi birden fazla tanımlanmış\n",
                path, line_no, key);
        return -1;
    }

    int interval_ms = 0;
    if (!parse_int(val, "ms", 0, &interval_ms)) {
        fprintf(stderr, "Hata (%s:%d): geçersiz bekleme süresi '%s' (0 veya pozitif tam sayı olmalı)\n",
                path, line_no, val);
        return -1;
    }

    cfg->threads[tidx].interval_ms = interval_ms;
    has_interval[tidx] = true;
    return 0;
}

int config_load(const char *path, Config *out)
{
    if (path == NULL || out == NULL)
        return -1;

    memset(out, 0, sizeof *out);

    FILE *fp = fopen(path, "r");
    if (fp == NULL) {
        fprintf(stderr, "Hata: '%s' config dosyası açılamadı\n", path);
        return -1;
    }

    char buf[CONFIG_LINE_MAX];
    bool has_duration = false;
    bool has_mode = false;
    bool has_interval[SYNC_MAX_THREADS] = {0};
    int line_no = 0;

    /* 1. geçiş: tamponlar, süre ve mod */
    while (fgets(buf, sizeof buf, fp) != NULL) {
        line_no++;
        if (check_line_length(fp, buf, path, line_no) != 0) {
            fclose(fp);
            return -1;
        }
        strip_comment(buf);
        char *line = trim(buf);
        if (*line == '\0' || strchr(line, '>') != NULL)
            continue;
        if (parse_pass1_line(out, &has_duration, &has_mode,
                             line, path, line_no) != 0) {
            fclose(fp);
            return -1;
        }
    }

    /* 2. geçiş: üretici ve tüketici bağlantıları */
    rewind(fp);
    line_no = 0;
    while (fgets(buf, sizeof buf, fp) != NULL) {
        line_no++;
        strip_comment(buf);
        char *line = trim(buf);
        if (*line == '\0' || strchr(line, '>') == NULL)
            continue;
        if (parse_pass2_line(out, line, path, line_no) != 0) {
            fclose(fp);
            return -1;
        }
    }

    /* 3. geçiş: iş parçacığı bekleme süreleri */
    rewind(fp);
    line_no = 0;
    while (fgets(buf, sizeof buf, fp) != NULL) {
        line_no++;
        strip_comment(buf);
        char *line = trim(buf);
        if (*line == '\0' || strchr(line, '>') != NULL ||
            strchr(line, '[') != NULL || strchr(line, ']') != NULL) {
            continue;
        }
        if (parse_pass3_line(out, has_interval, line, path, line_no) != 0) {
            fclose(fp);
            return -1;
        }
    }

    bool read_error = (ferror(fp) != 0);
    fclose(fp);

    if (read_error) {
        fprintf(stderr, "Hata: '%s' config dosyası okunurken I/O hatası oluştu\n",
                path);
        return -1;
    }

    if (out->buffer_count == 0) {
        fprintf(stderr, "Hata (%s): en az bir tampon tanımlanmalıdır (örn. A[22])\n",
                path);
        return -1;
    }
    if (!has_duration || out->duration_sec <= 0) {
        fprintf(stderr, "Hata (%s): çalışma süresi (örn. t:20) belirtilmelidir\n",
                path);
        return -1;
    }
    if (out->thread_count < 3) {
        fprintf(stderr, "Hata (%s): yapılandırmada en az 3 iş parçacığı bulunmalıdır (şu an: %d)\n",
                path, out->thread_count);
        return -1;
    }

    for (int i = 0; i < out->thread_count; i++) {
        if (!has_interval[i]) {
            fprintf(stderr,
                    "Uyarı (%s): '%s' için bekleme süresi belirtilmemiş, varsayılan %d ms kullanılacak.\n",
                    path, out->threads[i].name, DEFAULT_INTERVAL_MS);
        }
    }
    return 0;
}