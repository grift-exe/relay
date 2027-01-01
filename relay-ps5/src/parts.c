/* That a PS5 update has to be installed through its list, with the addresses changed to our own server, was learned from
 * PatchDL, Copyright (C) 2026 Knutwurst, https://github.com/knutwurst/ps5-patchdl (GPL-3.0-or-later). */
#include "parts.h"
#include "names.h"

#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define LIST_MAX   (1024 * 1024)
#define PARTS_MAX  1024
#define ONE_URL    1024

int parts_is_list(const char *url)
{
    if (!names_ours(url)) return 0;
    size_t len = strcspn(url, "?#");
    return len > 5 && !strncmp(url + len - 5, ".json", 5);
}

char *parts_text(const char *url, size_t max, size_t *len, char *err, size_t errn)
{
    http_info_t info;
    if (!names_ours(url)) {
        snprintf(err, errn, "not an address of Sony's update servers");
        return NULL;
    }
    http_conn_t *c = http_get(url, -1, -1, 0, NULL, NULL, &info, NULL, 0);
    if (!c) {
        snprintf(err, errn, "%s", info.error[0] ? info.error : "Sony's update server did not answer");
        return NULL;
    }
    char *buf = info.length >= 0 && info.length < (long long)max ? malloc((size_t)info.length + 1) : NULL;
    size_t n = 0;
    int r = 0;
    while (buf && n < (size_t)info.length && (r = http_read(c, buf + n, (size_t)info.length - n)) > 0) n += (size_t)r;
    http_close(c);
    if (!buf || n != (size_t)info.length) {
        snprintf(err, errn, "Sony's update server sent an incomplete answer");
        free(buf);
        return NULL;
    }
    buf[n] = 0;
    if (len) *len = n;
    return buf;
}

static void read_hash(const char *obj, const char *key, char *out)
{
    out[0] = 0;
    if (!json_str(obj, key, out, 65) || strlen(out) != 64 || strspn(out, "0123456789abcdefABCDEF") != 64) out[0] = 0;
}

parts_t *parts_read(const char *json)
{
    const char *list = json_get(json, "pieces"), *item, *p;
    int n = 0;
    if (!list || *list != '[') return NULL;
    for (p = list; (p = json_next(p, &item)) != NULL;) n++;
    parts_t *t = n > 0 && n <= PARTS_MAX ? calloc(1, sizeof(*t)) : NULL;
    if (!t) return NULL;
    t->held = 1;
    t->part = calloc((size_t)n, sizeof(*t->part));
    t->hash = calloc((size_t)n, sizeof(*t->hash));
    t->text = calloc((size_t)n, ONE_URL);
    int ok = t->part && t->hash && t->text;
    for (p = list; ok && (p = json_next(p, &item)) != NULL && t->n < n; t->n++) {
        char *url = t->text + (size_t)t->n * ONE_URL;
        http_part_t *q = &t->part[t->n];
        q->url = url;
        q->at = json_num(item, "fileOffset", -1);
        q->size = json_num(item, "fileSize", -1);
        read_hash(item, "hashValue", t->hash[t->n]);
        ok = *item == '{' && json_str(item, "url", url, ONE_URL) && strlen(url) < ONE_URL - 1 && names_ours(url) &&
             q->at == t->total && q->size > 0 && q->size < 1LL << 42;
        t->total += q->size;
    }
    if (!ok || json_num(json, "originalFileSize", t->total) != t->total) {
        parts_drop(t);
        return NULL;
    }
    read_hash(json, "packageDigest", t->digest);
    read_hash(json, "playgoChunkCrcHashValue", t->crc_hash);
    if (!json_str(json, "playgoChunkCrcUrl", t->crc_url, sizeof(t->crc_url)) || !names_ours(t->crc_url)) t->crc_url[0] = 0;
    return t;
}

parts_t *parts_fetch(const char *url, char *err, size_t errn)
{
    char *text = parts_text(url, LIST_MAX, NULL, err, errn);
    if (!text) return NULL;
    parts_t *t = *text == '{' ? parts_read(text) : NULL;
    free(text);
    if (!t) snprintf(err, errn, "Sony's list of the update's parts could not be read");
    return t;
}

parts_t *parts_hold(parts_t *p)
{
    if (p) __atomic_add_fetch(&p->held, 1, __ATOMIC_ACQ_REL);
    return p;
}

void parts_drop(parts_t *p)
{
    if (!p || __atomic_sub_fetch(&p->held, 1, __ATOMIC_ACQ_REL) > 0) return;
    free(p->part);
    free(p->hash);
    free(p->text);
    free(p);
}

void parts_local(const parts_t *p, int port, int id, jb_t *b)
{
    jb_printf(b, "{\"originalFileSize\":%lld,\"numberOfSplitFiles\":%d", p->total, p->n);
    if (p->digest[0]) jb_printf(b, ",\"packageDigest\":\"%s\"", p->digest);
    if (p->crc_url[0] && p->crc_hash[0])
        jb_printf(b, ",\"playgoChunkCrcHashValue\":\"%s\",\"playgoChunkCrcUrl\":\"http://127.0.0.1:%d/stream/%d/chunk.crc\"", p->crc_hash, port, id);
    jb_printf(b, ",\"pieces\":[");
    for (int i = 0; i < p->n; i++) {
        jb_printf(b, "%s{\"url\":\"http://127.0.0.1:%d/stream/%d/p%d.pkg\",\"fileOffset\":%lld,\"fileSize\":%lld", i ? "," : "", port, id, i,
                  p->part[i].at, p->part[i].size);
        if (p->hash[i][0]) jb_printf(b, ",\"hashValue\":\"%s\"", p->hash[i]);
        jb_printf(b, "}");
    }
    jb_printf(b, "]}");
}
