/*
 * config.c - Simülasyon yapılandırma dosyası ayrıştırıcısı
 *
 * Desteklenen satır biçimleri (# ile başlayan yorumlar ve boş satırlar atlanır):
 *   t:10                  (çalışma süresi, saniye; duration:10 da kabul edilir)
 *   mode:deadlock         (veya mode:normal)
 *   A:5                   (tampon adı ve kapasitesi; buffer:A:5 de kabul edilir)
 *   P1>A:100              (üretici ve bekleme süresi ms)
 *   A>C1:150              (tüketici ve bekleme süresi ms)
 *   B>C3>A:200            (zincir tüketici ve bekleme süresi ms)
 */
#include "config.h"

#include <ctype.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CONFIG_LINE_MAX 512

static char *trim(char *s)
{
    while (*s != '\0' && isspace((unsigned char)*s))
        s++;
    size_t len = strlen(s);
    while (len > 0 && isspace((unsigned char)s[len - 1]))
        s[--len] = '\0';
    return s;
}

static void strip_comment(char *s)
{
    char *hash = strchr(s, '#');
    if (hash != NULL)
        *hash = '\0';
}

static bool is_valid_name(const char *s)
{
    size_t len = strlen(s);
    if (len == 0 || len >= SYNC_NAME_LEN)
        return false;
    for (size_t i = 0; i < len; i++) {
        unsigned char c = (unsigned char)s[i];
        if (isspace(c) || c == ':' || c == '>' || c == '=' || c == '#')
            return false;
    }
    return true;
}

static void copy_name(char dst[SYNC_NAME_LEN], const char *src)
{
    size_t len = strlen(src);
    memcpy(dst, src, len + 1);
}

static bool parse_int(const char *s, const char *opt_suffix,
                      int min_val, int *out_val)
{
    if (s == NULL || *s == '\0')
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
    if (!is_valid_name(name)) {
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
                      int interval_ms, const char *path, int line_no)
{
    if (!is_valid_name(name)) {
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
    tc->interval_ms = interval_ms;
    return 0;
}

/* Anahtar-değer ayırıcı (':' veya '=', yoksa ilk boşluk) bulur */
static char *find_kv_sep(char *s)
{
    for (char *p = s; *p != '\0'; p++) {
        if (*p == ':' || *p == '=')
            return p;
    }
    for (char *p = s; *p != '\0'; p++) {
        if (isspace((unsigned char)*p))
            return p;
    }
    return NULL;
}

static int parse_pass1_line(Config *cfg, char *line,
                            const char *path, int line_no)
{
    /* "buffer:A:5" veya "buffer A 5" biçimi */
    if (strncmp(line, "buffer", 6) == 0 &&
        (line[6] == ':' || isspace((unsigned char)line[6]))) {
        char *rest = line + 6;
        while (*rest == ':' || isspace((unsigned char)*rest))
            rest++;

        char *sep = find_kv_sep(rest);
        if (sep == NULL) {
            fprintf(stderr, "Hata (%s:%d): tampon tanımı eksik (örn. buffer:A:5)\n",
                    path, line_no);
            return -1;
        }
        *sep = '\0';
        char *name = trim(rest);
        char *cap_str = trim(sep + 1);
        int cap = 0;
        if (!parse_int(cap_str, NULL, 1, &cap)) {
            fprintf(stderr, "Hata (%s:%d): geçersiz tampon kapasitesi '%s'\n",
                    path, line_no, cap_str);
            return -1;
        }
        return add_buffer(cfg, name, cap, path, line_no);
    }

    char *sep = find_kv_sep(line);
    if (sep == NULL) {
        fprintf(stderr, "Hata (%s:%d): anlaşılamayan satır '%s'\n",
                path, line_no, line);
        return -1;
    }

    *sep = '\0';
    char *key = trim(line);
    char *val = trim(sep + 1);

    if (strcmp(key, "mode") == 0) {
        if (strcmp(val, "deadlock") == 0) {
            cfg->deadlock_mode = true;
            return 0;
        }
        if (strcmp(val, "normal") == 0) {
            cfg->deadlock_mode = false;
            return 0;
        }
        fprintf(stderr, "Hata (%s:%d): bilinmeyen mod '%s' (deadlock veya normal olmalı)\n",
                path, line_no, val);
        return -1;
    }

    if (strcmp(key, "t") == 0 || strcmp(key, "duration") == 0 ||
        strcmp(key, "sure") == 0) {
        int sec = 0;
        if (!parse_int(val, "s", 1, &sec)) {
            fprintf(stderr, "Hata (%s:%d): geçersiz süre '%s' (en az 1 saniye olmalı)\n",
                    path, line_no, val);
            return -1;
        }
        cfg->duration_sec = sec;
        return 0;
    }

    int cap = 0;
    if (!parse_int(val, NULL, 1, &cap)) {
        fprintf(stderr, "Hata (%s:%d): geçersiz tampon kapasitesi '%s'\n",
                path, line_no, val);
        return -1;
    }
    return add_buffer(cfg, key, cap, path, line_no);
}

static int parse_pass2_line(Config *cfg, char *line,
                            const char *path, int line_no)
{
    /* Bağlantı kısmı ile bekleme süresini ayır: "P1>A:100" veya "P1>A 100" */
    char *sep = strrchr(line, ':');
    if (sep == NULL) {
        for (char *p = line + strlen(line); p > line; p--) {
            if (isspace((unsigned char)p[-1])) {
                sep = p - 1;
                break;
            }
        }
    }
    if (sep == NULL) {
        fprintf(stderr, "Hata (%s:%d): bekleme süresi eksik (örn. P1>A:100)\n",
                path, line_no);
        return -1;
    }

    *sep = '\0';
    char *conn = trim(line);
    char *interval_str = trim(sep + 1);

    int interval_ms = 0;
    if (!parse_int(interval_str, "ms", 0, &interval_ms)) {
        fprintf(stderr, "Hata (%s:%d): geçersiz bekleme süresi '%s'\n",
                path, line_no, interval_str);
        return -1;
    }

    /* '>' işaretine göre parçalara ayır (en az 2, en fazla 3 parça) */
    char *parts[3];
    int count = 0;
    char *cur = conn;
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

        if (b0 != SYNC_NONE && b1 == SYNC_NONE) {
            /* A>C1 : tüketici */
            return add_thread(cfg, parts[1], b0, SYNC_NONE,
                              interval_ms, path, line_no);
        }
        if (b0 == SYNC_NONE && b1 != SYNC_NONE) {
            /* P1>A : üretici */
            return add_thread(cfg, parts[0], SYNC_NONE, b1,
                              interval_ms, path, line_no);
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
        return add_thread(cfg, parts[1], b_in, b_out,
                          interval_ms, path, line_no);
    }

    fprintf(stderr, "Hata (%s:%d): geçersiz bağlantı tanımı\n", path, line_no);
    return -1;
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
    int line_no = 0;

    /* 1. geçiş: süre, mod ve tamponlar */
    while (fgets(buf, sizeof buf, fp) != NULL) {
        line_no++;
        strip_comment(buf);
        char *line = trim(buf);
        if (*line == '\0' || strchr(line, '>') != NULL)
            continue;
        if (parse_pass1_line(out, line, path, line_no) != 0) {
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

    fclose(fp);

    if (out->buffer_count == 0) {
        fprintf(stderr, "Hata (%s): en az bir tampon tanımlanmalıdır\n", path);
        return -1;
    }
    if (out->thread_count == 0) {
        fprintf(stderr, "Hata (%s): en az bir üretici veya tüketici tanımlanmalıdır\n",
                path);
        return -1;
    }
    if (out->duration_sec <= 0) {
        fprintf(stderr, "Hata (%s): çalışma süresi (t:<saniye>) belirtilmelidir\n",
                path);
        return -1;
    }
    return 0;
}