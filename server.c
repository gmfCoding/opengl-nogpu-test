/*
 * server.c — minimal HTTP server for MJPEG cube streaming.
 *
 * Routes:
 *   GET /          → HTML page embedding the stream
 *   GET /stream    → multipart/x-mixed-replace MJPEG stream
 *   anything else  → 404
 *
 * Threading model:
 *   main thread   → render loop (calls server_push_frame)
 *   accept thread → accepts TCP connections, spawns detached client threads
 *   client thread → one per connected browser tab
 */

#define _POSIX_C_SOURCE 200112L
#include "server.h"

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

/* -------------------------------------------------------------------------
 * Shared frame (written by render thread, read by client threads)
 * ---------------------------------------------------------------------- */
static pthread_mutex_t g_mu  = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t  g_cv  = PTHREAD_COND_INITIALIZER;
static unsigned char  *g_fb  = NULL;   /* current JPEG frame              */
static size_t          g_len = 0;      /* byte length of current frame    */
static uint64_t        g_seq = 0;      /* increments with every new frame */

static int g_srv = -1;                 /* listening socket fd             */

/* -------------------------------------------------------------------------
 * Static HTML response
 * ---------------------------------------------------------------------- */
static const char HTML_RESP[] =
    "HTTP/1.1 200 OK\r\n"
    "Content-Type: text/html; charset=utf-8\r\n"
    "Cache-Control: no-cache\r\n"
    "Connection: close\r\n"
    "\r\n"
    "<!DOCTYPE html>"
    "<html><head><meta charset='utf-8'>"
    "<title>OpenGL Cube Stream</title>"
    "<style>"
    "*, *::before, *::after{box-sizing:border-box}"
    "body{margin:0;background:#0e0e14;display:flex;flex-direction:column;"
    "     justify-content:center;align-items:center;min-height:100vh;"
    "     font-family:'Segoe UI',system-ui,sans-serif;}"
    "h1{color:#8888aa;font-size:13px;letter-spacing:4px;text-transform:uppercase;"
    "   margin:0 0 18px;font-weight:400;}"
    "figure{margin:0;padding:0;}"
    "img{display:block;border:1px solid #2a2a3c;border-radius:6px;"
    "    box-shadow:0 12px 64px rgba(0,0,0,.9);}"
    "p{color:#444;font-size:11px;margin:14px 0 0;letter-spacing:1px;}"
    "</style></head><body>"
    "<h1>Software OpenGL &mdash; OSMesa / llvmpipe</h1>"
    "<figure><img src='/stream' width='800' height='600'></figure>"
    "<p>MJPEG &middot; 30 fps target &middot; CPU renderer</p>"
    "</body></html>\r\n";

static const char R404[] =
    "HTTP/1.1 404 Not Found\r\n"
    "Content-Type: text/plain\r\n"
    "Connection: close\r\n"
    "\r\n"
    "404 Not Found\r\n";

/* -------------------------------------------------------------------------
 * Helpers
 * ---------------------------------------------------------------------- */

/* Write exactly n bytes; returns 0 on success, -1 on error/closed socket */
static int writen(int fd, const void *buf, size_t n)
{
    const unsigned char *p = (const unsigned char *)buf;
    while (n > 0) {
        ssize_t w = write(fd, p, n);
        if (w <= 0) return -1;
        p += w;
        n -= (size_t)w;
    }
    return 0;
}

/* Read HTTP request headers (stop at blank line).
 * Returns total bytes read, or -1 on error. */
static int read_request(int fd, char *buf, int cap)
{
    int total = 0;
    while (total < cap - 1) {
        ssize_t n = read(fd, buf + total, (size_t)(cap - total - 1));
        if (n <= 0) return -1;
        total += (int)n;
        buf[total] = '\0';
        if (strstr(buf, "\r\n\r\n")) break;
    }
    return total;
}

/* -------------------------------------------------------------------------
 * MJPEG streaming handler (runs for the lifetime of the client connection)
 * ---------------------------------------------------------------------- */
static void serve_stream(int fd)
{
    static const char STREAM_HDR[] =
        "HTTP/1.1 200 OK\r\n"
        "Content-Type: multipart/x-mixed-replace;boundary=mjpeg\r\n"
        "Cache-Control: no-cache,no-store,must-revalidate\r\n"
        "Pragma: no-cache\r\n"
        "Connection: close\r\n"
        "\r\n";

    if (writen(fd, STREAM_HDR, strlen(STREAM_HDR)) < 0) return;

    uint64_t seen = 0;

    for (;;) {
        /* Block until a frame newer than what we last sent is available. */
        pthread_mutex_lock(&g_mu);
        while (g_seq == seen)
            pthread_cond_wait(&g_cv, &g_mu);

        size_t         len  = g_len;
        unsigned char *data = (unsigned char *)malloc(len);
        if (data) memcpy(data, g_fb, len);
        seen = g_seq;
        pthread_mutex_unlock(&g_mu);

        if (!data) break;

        /* Multipart boundary + per-part headers */
        char part_hdr[128];
        int  phlen = snprintf(part_hdr, sizeof(part_hdr),
                              "--mjpeg\r\n"
                              "Content-Type: image/jpeg\r\n"
                              "Content-Length: %zu\r\n"
                              "\r\n",
                              len);

        int ok = (writen(fd, part_hdr, (size_t)phlen) == 0)
              && (writen(fd, data,     len)            == 0)
              && (writen(fd, "\r\n",   2)              == 0);

        free(data);
        if (!ok) break;   /* client disconnected */
    }
}

/* -------------------------------------------------------------------------
 * Per-client thread
 * ---------------------------------------------------------------------- */
static void *client_fn(void *arg)
{
    int fd = (int)(intptr_t)arg;

    /* Low-latency: disable Nagle on the client socket */
    int one = 1;
    setsockopt(fd, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));

    char req[4096];
    if (read_request(fd, req, (int)sizeof(req)) < 0) {
        close(fd);
        return NULL;
    }

    char method[16], path[512];
    if (sscanf(req, "%15s %511s", method, path) != 2 ||
        strcmp(method, "GET") != 0) {
        writen(fd, R404, strlen(R404));
        close(fd);
        return NULL;
    }

    if (strcmp(path, "/") == 0 || strcmp(path, "/index.html") == 0)
        writen(fd, HTML_RESP, strlen(HTML_RESP));
    else if (strcmp(path, "/stream") == 0)
        serve_stream(fd);
    else
        writen(fd, R404, strlen(R404));

    close(fd);
    return NULL;
}

/* -------------------------------------------------------------------------
 * Accept loop (runs in a detached background thread)
 * ---------------------------------------------------------------------- */
static void *accept_fn(void *arg)
{
    (void)arg;
    for (;;) {
        int fd = accept(g_srv, NULL, NULL);
        if (fd < 0) {
            if (errno == EINTR) continue;
            break;
        }

        pthread_t      t;
        pthread_attr_t a;
        pthread_attr_init(&a);
        pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
        pthread_create(&t, &a, client_fn, (void *)(intptr_t)fd);
        pthread_attr_destroy(&a);
    }
    return NULL;
}

/* -------------------------------------------------------------------------
 * Public API
 * ---------------------------------------------------------------------- */
int server_start(int port)
{
    /* Broken-pipe writes from streaming clients must not kill the process */
    signal(SIGPIPE, SIG_IGN);

    g_srv = socket(AF_INET, SOCK_STREAM, 0);
    if (g_srv < 0) { perror("socket"); return -1; }

    int one = 1;
    setsockopt(g_srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));

    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family      = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port        = htons((uint16_t)port);

    if (bind(g_srv, (struct sockaddr *)&addr, sizeof(addr)) < 0) {
        perror("bind"); close(g_srv); g_srv = -1; return -1;
    }
    if (listen(g_srv, 32) < 0) {
        perror("listen"); close(g_srv); g_srv = -1; return -1;
    }

    pthread_t      t;
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setdetachstate(&a, PTHREAD_CREATE_DETACHED);
    if (pthread_create(&t, &a, accept_fn, NULL) != 0) {
        perror("pthread_create"); pthread_attr_destroy(&a);
        close(g_srv); g_srv = -1; return -1;
    }
    pthread_attr_destroy(&a);

    return 0;
}

void server_push_frame(const unsigned char *jpeg, size_t len)
{
    if (!jpeg || len == 0) return;

    unsigned char *copy = (unsigned char *)malloc(len);
    if (!copy) return;
    memcpy(copy, jpeg, len);

    pthread_mutex_lock(&g_mu);
    free(g_fb);
    g_fb  = copy;
    g_len = len;
    g_seq++;
    pthread_cond_broadcast(&g_cv);
    pthread_mutex_unlock(&g_mu);
}

void server_stop(void)
{
    if (g_srv >= 0) { close(g_srv); g_srv = -1; }
}
