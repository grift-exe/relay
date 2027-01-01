/* That Relay asks a public name server for Sony's update servers, and skips the answers a block gives, was learned from
 * PatchDL, Copyright (C) 2026 Knutwurst, https://github.com/knutwurst/ps5-patchdl (GPL-3.0-or-later). */
#include "names.h"
#include "log.h"
#include "util.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <unistd.h>

#define KEEP_MS  (10LL * 60 * 1000)
#define MOST     8

static const char *const k_hosts[] = { "sgst.prod.dl.playstation.net", "gst.prod.dl.playstation.net" };
#define HOSTS (int)(sizeof(k_hosts) / sizeof(k_hosts[0]))
static const char *const k_servers[] = { "1.1.1.1", "8.8.8.8", "9.9.9.9" };
#define SERVERS (int)(sizeof(k_servers) / sizeof(k_servers[0]))

static struct { uint32_t ip[MOST]; int n; long long until; } g_kept[HOSTS];
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;
static int g_pretend, g_pretend_s;

static int host_at(const char *host, size_t len)
{
    for (int i = 0; i < HOSTS; i++)
        if (strlen(k_hosts[i]) == len && !strncasecmp(host, k_hosts[i], len)) return i;
    return -1;
}

int names_ours(const char *url)
{
    if (!url) return 0;
    if (!strncasecmp(url, "https://", 8)) url += 8;
    else if (!strncasecmp(url, "http://", 7)) url += 7;
    else return 0;
    return host_at(url, strcspn(url, "/?#")) >= 0;
}

void names_pretend(int http, int https)
{
    g_pretend = http;
    g_pretend_s = https;
}

int names_port(int port) { return !g_pretend ? port : port == 443 ? g_pretend_s : g_pretend; }

/* Addresses at home, on this device or nowhere: what a block answers with */
static int is_public(const unsigned char *a)
{
    return !(a[0] == 0 || a[0] == 10 || a[0] == 127 || a[0] >= 224 || (a[0] == 100 && (a[1] & 0xC0) == 64) ||
             (a[0] == 169 && a[1] == 254) || (a[0] == 172 && (a[1] & 0xF0) == 16) || (a[0] == 192 && a[1] == 168));
}

static size_t question(const char *host, unsigned char *q, size_t n)
{
    unsigned id = arc4random();
    size_t at = 12;
    if (strlen(host) + 18 > n) return 0;
    memset(q, 0, 12);
    q[0] = (unsigned char)(id >> 8);
    q[1] = (unsigned char)id;
    q[2] = 1;       /* let the server ask on */
    q[5] = 1;       /* one question */
    while (*host) {
        size_t len = strcspn(host, ".");
        q[at++] = (unsigned char)len;
        memcpy(q + at, host, len);
        at += len;
        host += len + (host[len] == '.');
    }
    memcpy(q + at, "\0\0\1\0\1", 5);    /* the end of the name, an address, internet */
    return at + 5;
}

/* Past the name at `at`, or 0 when it runs out of the answer. */
static size_t past_name(const unsigned char *r, size_t n, size_t at)
{
    while (at < n) {
        if (r[at] == 0) return at + 1;
        if (r[at] >= 0xC0) return at + 2;
        at += 1u + r[at];
    }
    return 0;
}

int names_answer(const unsigned char *r, size_t n, const unsigned char *q, size_t qn, uint32_t *ip, int max)
{
    int found = 0;
    if (n < qn || qn < 12 || r[0] != q[0] || r[1] != q[1] || !(r[2] & 0x80) || (r[2] & 2) || (r[3] & 15)) return 0;
    if (r[4] != 0 || r[5] != 1) return 0;
    for (size_t i = 12; i < qn; i++)
        if (tolower(r[i]) != tolower(q[i])) return 0;
    int answers = r[6] << 8 | r[7];
    size_t at = qn;
    while (answers-- > 0 && found < max) {
        at = past_name(r, n, at);
        if (!at || at + 10 > n) break;
        int type = r[at] << 8 | r[at + 1];
        size_t len = (size_t)(r[at + 8] << 8 | r[at + 9]);
        at += 10;
        if (at + len > n) break;
        if (type == 1 && len == 4 && is_public(r + at)) memcpy(&ip[found++], r + at, 4);
        at += len;
    }
    return found;
}

static int ready(int fd, int what, long long until)
{
    struct pollfd p = { fd, (short)what, 0 };
    long long left = until - now_ms();
    return left > 0 && poll(&p, 1, (int)left) == 1;
}

/* All of it before `until`, or 0. */
static int move_all(int fd, unsigned char *b, size_t n, int out, long long until)
{
    while (n > 0) {
        if (!ready(fd, out ? POLLOUT : POLLIN, until)) return 0;
        ssize_t k = out ? send(fd, b, n, 0) : recv(fd, b, n, 0);
        if (k < 0 && (errno == EAGAIN || errno == EINTR)) continue;
        if (k <= 0) return 0;
        b += k;
        n -= (size_t)k;
    }
    return 1;
}

static int ask(const char *server, int tcp, const char *host, uint32_t *ip, int max)
{
    unsigned char q[302], r[2048], len[2];
    size_t qn = question(host, q + 2, sizeof(q) - 2);
    long long until = now_ms() + (tcp ? 3000 : 1500);
    int found = 0;
    int fd = qn ? socket(AF_INET, tcp ? SOCK_STREAM : SOCK_DGRAM, 0) : -1;
    if (fd < 0) return 0;
    struct sockaddr_in to;
    memset(&to, 0, sizeof(to));
    to.sin_family = AF_INET;
    to.sin_port = htons(53);
    to.sin_addr.s_addr = inet_addr(server);
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int on = connect(fd, (struct sockaddr *)&to, sizeof(to)) == 0 || errno == EINPROGRESS;
    if (on && tcp) {
        q[0] = (unsigned char)(qn >> 8);
        q[1] = (unsigned char)qn;
        if (move_all(fd, q, qn + 2, 1, until) && move_all(fd, len, 2, 0, until)) {
            size_t rn = (size_t)(len[0] << 8 | len[1]);
            if (rn <= sizeof(r) && move_all(fd, r, rn, 0, until)) found = names_answer(r, rn, q + 2, qn, ip, max);
        }
    } else if (on && send(fd, q + 2, qn, 0) == (ssize_t)qn) {
        while (!found && ready(fd, POLLIN, until)) {
            ssize_t rn = recv(fd, r, sizeof(r), 0);
            if (rn <= 0) break;
            found = names_answer(r, (size_t)rn, q + 2, qn, ip, max);
            if (rn >= 2 && r[0] == q[2] && r[1] == q[3]) break;     /* its answer, whatever it says */
        }
    }
    close(fd);
    return found;
}

int names_find(const char *host, uint32_t *ip, int max, char *err, size_t errn)
{
    int i = host_at(host, strlen(host)), n = 0;
    if (i < 0) {
        snprintf(err, errn, "not one of the update servers");
        return 0;
    }
    if (g_pretend) {
        ip[0] = htonl(INADDR_LOOPBACK);
        return 1;
    }
    /* Held while asking: the connections that start together share one answer. */
    pthread_mutex_lock(&g_lock);
    if (g_kept[i].n == 0 || now_ms() > g_kept[i].until) {
        for (int tcp = 0; tcp < 2 && !n; tcp++)
            for (int s = 0; s < SERVERS && !n; s++) n = ask(k_servers[s], tcp, host, g_kept[i].ip, MOST);
        g_kept[i].n = n;
        g_kept[i].until = now_ms() + KEEP_MS;
        log_line("names: %s: %d address(es)", host, n);
    }
    n = g_kept[i].n < max ? g_kept[i].n : max;
    memcpy(ip, g_kept[i].ip, sizeof(ip[0]) * (size_t)n);
    pthread_mutex_unlock(&g_lock);
    if (!n) snprintf(err, errn, "Sony's update server was not found. Check the PS5's internet connection");
    return n;
}

void names_forget(const char *host)
{
    int i = host_at(host, strlen(host));
    if (i < 0) return;
    pthread_mutex_lock(&g_lock);
    g_kept[i].n = 0;
    pthread_mutex_unlock(&g_lock);
}
