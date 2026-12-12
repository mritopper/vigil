#define _POSIX_C_SOURCE 200809L
#define _DEFAULT_SOURCE
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#endif
#include "http.h"
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define CAT(...) do { int _w = snprintf(buf + n, len > n ? len - n : 0, __VA_ARGS__); if (_w > 0) n += (size_t)_w; } while (0)

static void sleep_ms(int ms) { struct timespec t = { ms / 1000, (ms % 1000) * 1000000L }; nanosleep(&t, NULL); }

void http_push_sample(http_ctx_t *h, const vitals_sample_t *s) {
    h->ring[h->head % WAVE_RING] = *s;
    __atomic_store_n(&h->head, h->head + 1, __ATOMIC_RELEASE);
}

static void hist_json(char *buf, size_t len, size_t *pn, const char *key, const lat_hist_t *hs) {
    size_t n = *pn;
    CAT("\"%s\":{\"n\":%llu,\"p50\":%llu,\"p99\":%llu,\"p999\":%llu,\"max\":%llu,\"mean\":%llu,\"over\":%llu,\"b\":[",
        key, (unsigned long long)hs->n, (unsigned long long)hist_pct(hs, .5), (unsigned long long)hist_pct(hs, .99),
        (unsigned long long)hist_pct(hs, .999), (unsigned long long)hs->max_ns,
        (unsigned long long)(hs->n ? hs->sum_ns / hs->n : 0), (unsigned long long)hs->over_deadline);
    int first = 1;
    for (int b = 0; b < HIST_BUCKETS; b++) {
        if (!hs->count[b]) continue;
        CAT("%s[%llu,%llu]", first ? "" : ",", (unsigned long long)hist_edge_ns(b), (unsigned long long)hs->count[b]);
        first = 0;
    }
    CAT("]}");
    *pn = n;
}

int state_json(const vigil_state_t *st, char *buf, size_t len, uint32_t *cur, const char *platform) {
    size_t n = 0;
    uint64_t now = vigil_now_ns();
    CAT("{\"os\":\"%s\",\"platform\":\"%s\",\"ncpu\":%d,\"uptime\":%.1f,", st->os, platform ? platform : "",
        st->ncpu, (now - st->boot_ns) / 1e9);
    CAT("\"drv\":{\"produced\":%llu,\"readers\":%u,\"overruns\":%llu,\"rhythm\":\"%s\",\"lead_off\":%d,",
        (unsigned long long)st->drv.produced, st->drv.readers, (unsigned long long)st->drv.overruns,
        st->drv.rhythm < RHY_COUNT ? rhythm_name[st->drv.rhythm] : "?", st->drv.lead_off);
    hist_json(buf, len, &n, "jitter", &st->drv.tick_jitter);
    CAT("},\"grd\":{\"hr\":%.1f,\"spo2\":%u,\"prio\":%d,\"naive\":%d,\"processed\":%llu,\"outages\":%llu,\"outage_ms\":%.2f,\"active\":[",
        st->grd.hr, st->grd.spo2, st->grd.priority, st->grd.naive, (unsigned long long)st->grd.processed,
        (unsigned long long)st->grd.outages, st->grd.outage_ns_last / 1e6);
    int first = 1;
    for (int a = 1; a < ALM_COUNT; a++) if (st->grd.active & (1u << a)) {
        CAT("%s{\"name\":\"%s\",\"prio\":%d}", first ? "" : ",", alarm_name[a], alarm_prio[a]); first = 0;
    }
    CAT("],");
    hist_json(buf, len, &n, "lat", &st->grd.lat);
    CAT("},\"cop\":{\"p\":[%.3f,%.3f,%.3f],\"cls\":\"%s\",\"prio\":%d,\"inferences\":%llu,\"infer_us\":%.1f,"
        "\"chaos\":\"%s\",\"storm\":%d,\"mem_mb\":%.0f,\"escalate\":%d,\"feat\":[",
        st->cop.p[0], st->cop.p[1], st->cop.p[2], st->cop.cls >= 0 && st->cop.cls < COP_N ? cop_name[st->cop.cls] : "?",
        st->cop.priority, (unsigned long long)st->cop.inferences, st->cop.infer_ns_last / 1e3,
        st->cop.chaos_active >= 0 && st->cop.chaos_active < CHAOS_N ? chaos_name[st->cop.chaos_active] : "?",
        st->cop.storm_threads, st->cop.mem_bytes / 1048576.0, st->cop.escalate_result);
    for (int i = 0; i < FEAT_N; i++) CAT("%s%.4f", i ? "," : "", st->cop.feat[i]);
    CAT("]},\"sen\":{\"failsafe\":%d,\"chaos\":\"%s\",\"naive\":%d,\"procs\":[",
        st->sen.guardian_failsafe, st->sen.chaos >= 0 && st->sen.chaos < CHAOS_N ? chaos_name[st->sen.chaos] : "?", st->sen.naive);
    for (int k = 0; k < PROC_N; k++)
        CAT("%s{\"name\":\"%s\",\"pid\":%d,\"up\":%d,\"restarts\":%u,\"restart_ms\":%.3f}", k ? "," : "",
            proc_name[k], st->sen.pid[k], st->sen.up[k], st->sen.restarts[k], st->sen.last_restart_ns[k] / 1e6);
    CAT("]},\"events\":[");
    uint32_t head = __atomic_load_n(&st->sen.evt_head, __ATOMIC_ACQUIRE);
    uint32_t from = *cur;
    if (head - from > 24) from = head - 24;
    first = 1;
    for (uint32_t i = from; i != head; i++) {
        const vigil_event_t *e = &st->sen.evt[i % EVT_RING];
        char txt[80]; size_t j = 0;
        for (const char *p = e->text; *p && j < sizeof txt - 2; p++) if (*p != '"' && *p != '\\') txt[j++] = *p;
        txt[j] = 0;
        CAT("%s{\"t\":%.3f,\"k\":%u,\"a\":%d,\"b\":%d,\"ms\":%.3f,\"text\":\"%s\"}", first ? "" : ",",
            (e->t_ns - st->boot_ns) / 1e9, e->kind, e->a, e->b, e->dur_ns / 1e6, txt);
        first = 0;
    }
    *cur = head;
    CAT("]}");
    return (int)n;
}

/* ---------------------------------------------------------------- HTTP plumbing */

typedef struct { http_ctx_t *h; int fd; } conn_t;

static int send_all(int fd, const char *p, size_t n) {
    while (n) {
        ssize_t w = send(fd, p, n, 0);
        if (w <= 0) { if (w < 0 && errno == EINTR) continue; return -1; }
        p += w; n -= (size_t)w;
    }
    return 0;
}

static void reply(int fd, int code, const char *type, const char *body, size_t blen) {
    char hdr[256];
    int n = snprintf(hdr, sizeof hdr, "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nAccess-Control-Allow-Origin: *\r\nConnection: close\r\n\r\n",
                     code, code == 200 ? "OK" : code == 404 ? "Not Found" : "Error", type, blen);
    send_all(fd, hdr, (size_t)n);
    if (blen) send_all(fd, body, blen);
}

static void serve_file(http_ctx_t *h, int fd, const char *path) {
    if (!strcmp(path, "/")) path = "/index.html";
    if (strstr(path, "..")) { reply(fd, 404, "text/plain", "no", 2); return; }
    char full[512];
    snprintf(full, sizeof full, "%s%s", h->webdir, path);
    FILE *f = fopen(full, "rb");
    if (!f) { reply(fd, 404, "text/plain", "not found", 9); return; }
    fseek(f, 0, SEEK_END); long sz = ftell(f); fseek(f, 0, SEEK_SET);
    char *b = malloc((size_t)sz + 1);
    size_t got = b ? fread(b, 1, (size_t)sz, f) : 0;
    fclose(f);
    const char *ext = strrchr(path, '.');
    const char *type = !ext ? "application/octet-stream" : !strcmp(ext, ".html") ? "text/html; charset=utf-8" :
                       !strcmp(ext, ".js") ? "text/javascript" : !strcmp(ext, ".css") ? "text/css" :
                       !strcmp(ext, ".svg") ? "image/svg+xml" : !strcmp(ext, ".json") ? "application/json" : "text/plain";
    reply(fd, 200, type, b, got);
    free(b);
}

static void sse(http_ctx_t *h, int fd) {
    const char *hdr = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nCache-Control: no-store\r\n"
                      "Access-Control-Allow-Origin: *\r\nConnection: keep-alive\r\n\r\n";
    if (send_all(fd, hdr, strlen(hdr))) return;
    size_t cap = 1 << 17;
    char *buf = malloc(cap);
    uint64_t seq = __atomic_load_n(&h->head, __ATOMIC_ACQUIRE);
    if (seq > 500) seq -= 500;                       /* start with 2 s of history */
    uint32_t evc = h->st->sen.evt_head > 24 ? h->st->sen.evt_head - 24 : 0;
    int tick = 0;
    for (;;) {
        uint64_t head = __atomic_load_n(&h->head, __ATOMIC_ACQUIRE);
        if (head - seq > WAVE_RING / 2) seq = head - WAVE_RING / 2;
        size_t n = 0, len = cap;
        CAT("event: w\ndata: {\"s\":%llu,\"d\":[", (unsigned long long)seq);
        int first = 1;
        for (; seq < head; seq++) {
            const vitals_sample_t *s = &h->ring[seq % WAVE_RING];
            if (seq % 2) continue;                   /* 125 Hz to the browser is plenty */
            CAT("%s[%.3f,%.3f,%.3f,%u,%u]", first ? "" : ",", s->ecg_mv, s->pleth, s->resp, s->spo2, s->truth);
            first = 0;
        }
        CAT("]}\n\n");
        if (tick++ % 5 == 0) {
            CAT("event: s\ndata: ");
            if (n < len) n += (size_t)state_json(h->st, buf + n, len - n, &evc, h->platform);
            CAT("\n\n");
        }
        if (n >= len) n = len - 1;
        if (send_all(fd, buf, n)) break;
        sleep_ms(50);
    }
    free(buf);
}

static int qparam(const char *q, const char *key, char *out, size_t outlen) {
    const char *p = strstr(q, key);
    if (!p || p[strlen(key)] != '=') return 0;
    p += strlen(key) + 1;
    size_t i = 0;
    while (*p && *p != '&' && *p != ' ' && i < outlen - 1) out[i++] = *p == '+' ? ' ' : *p, p++;
    out[i] = 0;
    return 1;
}

static void *conn_main(void *arg) {
    conn_t *c = arg;
    char req[2048];
    ssize_t r = recv(c->fd, req, sizeof req - 1, 0);
    if (r > 0) {
        req[r] = 0;
        char method[8] = "", path[512] = "";
        sscanf(req, "%7s %511s", method, path);
        char *q = strchr(path, '?');
        if (q) *q++ = 0;
        if (!strcmp(path, "/events")) sse(c->h, c->fd);
        else if (!strcmp(path, "/api/state")) {
            static char b[1 << 16]; uint32_t cur = 0;
            int n = state_json(c->h->st, b, sizeof b, &cur, c->h->platform);
            reply(c->fd, 200, "application/json", b, (size_t)n);
        } else if (!strncmp(path, "/api/", 5) && !strcmp(method, "POST")) {
            char v[64] = "";
            if (q) qparam(q, "v", v, sizeof v);
            int rc = c->h->command ? c->h->command(path + 5, v) : -1;
            reply(c->fd, rc ? 500 : 200, "application/json", rc ? "{\"ok\":false}" : "{\"ok\":true}", rc ? 12 : 11);
        } else serve_file(c->h, c->fd, path);
    }
    close(c->fd);
    free(c);
    return NULL;
}

int http_serve(http_ctx_t *h, int port) {
    signal(SIGPIPE, SIG_IGN);
    int s = socket(AF_INET, SOCK_STREAM, 0);
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    struct sockaddr_in a;
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET; a.sin_port = htons((uint16_t)port); a.sin_addr.s_addr = htonl(INADDR_ANY);
    if (bind(s, (struct sockaddr *)&a, sizeof a) || listen(s, 16)) { perror("http bind/listen"); return -1; }
    for (;;) {
        int fd = accept(s, NULL, NULL);
        if (fd < 0) { if (errno == EINTR) continue; sleep_ms(10); continue; }
        setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof one);
        conn_t *c = malloc(sizeof *c);
        c->h = h; c->fd = fd;
        pthread_t t;
        pthread_attr_t at;
        pthread_attr_init(&at);
        pthread_attr_setdetachstate(&at, PTHREAD_CREATE_DETACHED);
        if (pthread_create(&t, &at, conn_main, c)) { close(fd); free(c); }
        pthread_attr_destroy(&at);
    }
}
