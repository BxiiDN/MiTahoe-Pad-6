/*
 * MiTahoe Android port: the part of libcurl's easy API the restore stack uses
 * (libtatsu's signing requests to Apple, idevicerestore's downloads, the
 * restore OS's URL requests), as Henge's host/curl_shim.m does on iOS with
 * NSURLSession. Here: HTTP/1.1 over sockets, HTTPS with the vendored mbedtls,
 * trusting Android's system certificate store. Synchronous, like
 * curl_easy_perform: one request per connection (Connection: close), Content-
 * Length, chunked or close-delimited bodies, redirects when asked.
 * SPDX-License-Identifier: GPL-2.0-or-later
 */
#include "curl/curl.h"

#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "mbedtls/ctr_drbg.h"
#include "mbedtls/entropy.h"
#include "mbedtls/net_sockets.h"
#include "mbedtls/ssl.h"
#include "mbedtls/x509_crt.h"
#include "psa/crypto.h"

typedef struct {
    char *url, *useragent;
    const void *postfields;
    long postsize;
    int post, follow, verify;
    curl_write_callback write_cb, header_cb;
    void *write_data, *header_data;
    curl_xferinfo_callback xferinfo;
    void *xferinfo_data;
    int noprogress;
    struct curl_slist *headers;
    char *errorbuffer;
    long response_code;
} Easy;

static pthread_once_t tls_once = PTHREAD_ONCE_INIT;
static mbedtls_x509_crt cacerts;
static mbedtls_entropy_context entropy;
static mbedtls_ctr_drbg_context drbg;
static int tls_ready;

static void tls_init(void) {
    psa_crypto_init();
    mbedtls_x509_crt_init(&cacerts);
    /* Android keeps its CA store here; since Android 14 the updatable copy lives in the Conscrypt APEX. */
    int a = mbedtls_x509_crt_parse_path(&cacerts, "/apex/com.android.conscrypt/cacerts");
    int b = mbedtls_x509_crt_parse_path(&cacerts, "/system/etc/security/cacerts");
    mbedtls_entropy_init(&entropy);
    mbedtls_ctr_drbg_init(&drbg);
    tls_ready = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, (const unsigned char *)"mitahoe", 7) == 0 &&
                (a >= 0 || b >= 0);
    fprintf(stderr, "mitahoe: https: CA store %s\n", tls_ready ? "loaded" : "unavailable");
}

CURLcode curl_global_init(long flags) {
    (void)flags;
    pthread_once(&tls_once, tls_init);
    return CURLE_OK;
}
void curl_global_cleanup(void) {}

CURL *curl_easy_init(void) {
    Easy *e = calloc(1, sizeof *e);
    if (!e) return NULL;
    e->noprogress = 1;
    e->verify = 1;
    return (CURL *)e;
}

void curl_easy_cleanup(CURL *c) {
    Easy *e = (Easy *)c;
    if (!e) return;
    free(e->url);
    free(e->useragent);
    free(e);
}

CURLcode curl_easy_setopt(CURL *c, CURLoption opt, ...) {
    Easy *e = (Easy *)c;
    va_list ap;
    va_start(ap, opt);
    switch (opt) {
    case CURLOPT_URL: free(e->url); e->url = strdup(va_arg(ap, const char *)); break;
    case CURLOPT_USERAGENT: free(e->useragent); e->useragent = strdup(va_arg(ap, const char *)); break;
    case CURLOPT_POSTFIELDS: e->postfields = va_arg(ap, const void *); e->post = 1; break;
    case CURLOPT_POSTFIELDSIZE: e->postsize = va_arg(ap, long); break;
    case CURLOPT_HTTPGET: e->post = 0; (void)va_arg(ap, long); break;
    case CURLOPT_FOLLOWLOCATION: e->follow = (int)va_arg(ap, long); break;
    case CURLOPT_WRITEFUNCTION: e->write_cb = va_arg(ap, curl_write_callback); break;
    case CURLOPT_WRITEDATA: e->write_data = va_arg(ap, void *); break;
    case CURLOPT_HEADERFUNCTION: e->header_cb = va_arg(ap, curl_write_callback); break;
    case CURLOPT_HEADERDATA: e->header_data = va_arg(ap, void *); break;
    case CURLOPT_HTTPHEADER: e->headers = va_arg(ap, struct curl_slist *); break;
    case CURLOPT_ERRORBUFFER: e->errorbuffer = va_arg(ap, char *); break;
    case CURLOPT_XFERINFOFUNCTION: e->xferinfo = va_arg(ap, curl_xferinfo_callback); break;
    case CURLOPT_PROGRESSFUNCTION: e->xferinfo = (curl_xferinfo_callback)va_arg(ap, void *); break;
    case CURLOPT_XFERINFODATA: e->xferinfo_data = va_arg(ap, void *); break;
    case CURLOPT_NOPROGRESS: e->noprogress = (int)va_arg(ap, long); break;
    case CURLOPT_SSL_VERIFYPEER: e->verify = (int)va_arg(ap, long); break;
    case CURLOPT_VERBOSE: (void)va_arg(ap, long); break;
    default: (void)va_arg(ap, void *); break;
    }
    va_end(ap);
    return CURLE_OK;
}

CURLcode curl_easy_getinfo(CURL *c, CURLINFO info, ...) {
    Easy *e = (Easy *)c;
    va_list ap;
    va_start(ap, info);
    if (info == CURLINFO_RESPONSE_CODE) *va_arg(ap, long *) = e->response_code;
    va_end(ap);
    return CURLE_OK;
}

const char *curl_easy_strerror(CURLcode c) {
    switch (c) {
    case CURLE_OK: return "No error";
    case CURLE_URL_MALFORMAT: return "URL using bad/illegal format";
    case CURLE_COULDNT_CONNECT: return "Couldn't connect to server";
    case CURLE_WRITE_ERROR: return "Failed writing received data";
    default: return "Unknown error";
    }
}

struct curl_slist *curl_slist_append(struct curl_slist *list, const char *s) {
    struct curl_slist *n = calloc(1, sizeof *n);
    if (!n) return list;
    n->data = strdup(s);
    if (!list) return n;
    struct curl_slist *t = list;
    while (t->next) t = t->next;
    t->next = n;
    return list;
}

void curl_slist_free_all(struct curl_slist *list) {
    while (list) {
        struct curl_slist *n = list->next;
        free(list->data);
        free(list);
        list = n;
    }
}

/* ---- One connection ------------------------------------------------------ */

typedef struct {
    mbedtls_net_context net;
    mbedtls_ssl_context ssl;
    mbedtls_ssl_config conf;
    int tls;
    char buf[16384];
    size_t have, at;
} Conn;

static int conn_send(Conn *k, const void *p, size_t n) {
    const unsigned char *b = p;
    while (n) {
        int w = k->tls ? mbedtls_ssl_write(&k->ssl, b, n) : mbedtls_net_send(&k->net, b, n);
        if (w == MBEDTLS_ERR_SSL_WANT_WRITE || w == MBEDTLS_ERR_SSL_WANT_READ) continue;
        if (w <= 0) return -1;
        b += w, n -= (size_t)w;
    }
    return 0;
}

/* Fills the buffer; returns bytes available (0 at end of stream, -1 on error). */
static long conn_fill(Conn *k) {
    if (k->at < k->have) return (long)(k->have - k->at);
    for (;;) {
        int r = k->tls ? mbedtls_ssl_read(&k->ssl, (unsigned char *)k->buf, sizeof k->buf)
                       : mbedtls_net_recv(&k->net, (unsigned char *)k->buf, sizeof k->buf);
        if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) continue;
#ifdef MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET
        if (r == MBEDTLS_ERR_SSL_RECEIVED_NEW_SESSION_TICKET) continue;
#endif
        if (r == MBEDTLS_ERR_SSL_PEER_CLOSE_NOTIFY || r == 0) return 0;
        if (r < 0) return -1;
        k->have = (size_t)r, k->at = 0;
        return r;
    }
}

static int conn_line(Conn *k, char *out, size_t cap) {
    size_t n = 0;
    for (;;) {
        long a = conn_fill(k);
        if (a <= 0) return -1;
        char c = k->buf[k->at++];
        if (c == '\n') {
            if (n && out[n - 1] == '\r') n--;
            out[n] = 0;
            return (int)n;
        }
        if (n + 1 < cap) out[n++] = c;
    }
}

static void conn_close(Conn *k) {
    if (k->tls) {
        mbedtls_ssl_close_notify(&k->ssl);
        mbedtls_ssl_free(&k->ssl);
        mbedtls_ssl_config_free(&k->conf);
    }
    mbedtls_net_free(&k->net);
}

static int parse_url(const char *url, int *tls, char *host, size_t hcap, char *port, size_t pcap, const char **path) {
    const char *p;
    if (!strncasecmp(url, "https://", 8)) *tls = 1, p = url + 8;
    else if (!strncasecmp(url, "http://", 7)) *tls = 0, p = url + 7;
    else return -1;
    const char *slash = strchr(p, '/');
    const char *end = slash ? slash : p + strlen(p);
    const char *colon = memchr(p, ':', (size_t)(end - p));
    size_t hl = (size_t)((colon ? colon : end) - p);
    if (!hl || hl >= hcap) return -1;
    memcpy(host, p, hl);
    host[hl] = 0;
    if (colon) snprintf(port, pcap, "%.*s", (int)(end - colon - 1), colon + 1);
    else snprintf(port, pcap, "%s", *tls ? "443" : "80");
    *path = slash ? slash : "/";
    return 0;
}

static void fail_msg(Easy *e, const char *fmt, ...) {
    if (!e->errorbuffer) return;
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(e->errorbuffer, CURL_ERROR_SIZE, fmt, ap);
    va_end(ap);
}

/* MiTahoe: when a DNS filter answers 0.0.0.0 for an Apple host (Private DNS, ad blockers), the app finds the
   real address with DNS over HTTPS and passes it here as MITAHOE_HOSTS="host=ip,host=ip". Only the TCP connection
   goes to that address: SNI, the Host header and the certificate check still use the host's own name, so a wrong
   address fails the TLS check instead of being trusted. */
static const char *host_override(const char *host, char *ip, size_t cap) {
    const char *list = getenv("MITAHOE_HOSTS");
    size_t hl = strlen(host);
    while (list && *list) {
        const char *eq = strchr(list, '='), *end = strchr(list, ',');
        if (!end) end = list + strlen(list);
        if (eq && eq < end && (size_t)(eq - list) == hl && !strncasecmp(list, host, hl)) {
            size_t n = (size_t)(end - eq - 1);
            if (n && n < cap) {
                memcpy(ip, eq + 1, n);
                ip[n] = 0;
                return ip;
            }
        }
        list = *end ? end + 1 : end;
    }
    return host;
}

static CURLcode perform_one(Easy *e, const char *url, char **location) {
    int tls;
    char host[256], port[8];
    const char *path;
    *location = NULL;
    if (parse_url(url, &tls, host, sizeof host, port, sizeof port, &path) != 0) return CURLE_URL_MALFORMAT;
    Conn *k = calloc(1, sizeof *k);
    if (!k) return CURLE_COULDNT_CONNECT;
    mbedtls_net_init(&k->net);
    char ip[64];
    const char *dial = host_override(host, ip, sizeof ip);
    if (mbedtls_net_connect(&k->net, dial, port, MBEDTLS_NET_PROTO_TCP) != 0) {
        fail_msg(e, "could not connect to %s:%s%s%s", host, port, dial != host ? " via " : "", dial != host ? dial : "");
        mbedtls_net_free(&k->net);
        free(k);
        return CURLE_COULDNT_CONNECT;
    }
    if (tls) {
        pthread_once(&tls_once, tls_init);
        k->tls = 1;
        mbedtls_ssl_init(&k->ssl);
        mbedtls_ssl_config_init(&k->conf);
        int r = mbedtls_ssl_config_defaults(&k->conf, MBEDTLS_SSL_IS_CLIENT, MBEDTLS_SSL_TRANSPORT_STREAM, MBEDTLS_SSL_PRESET_DEFAULT);
        mbedtls_ssl_conf_authmode(&k->conf, e->verify && tls_ready ? MBEDTLS_SSL_VERIFY_REQUIRED : MBEDTLS_SSL_VERIFY_NONE);
        mbedtls_ssl_conf_ca_chain(&k->conf, &cacerts, NULL);
        mbedtls_ssl_conf_rng(&k->conf, mbedtls_ctr_drbg_random, &drbg);
        if (!r) r = mbedtls_ssl_setup(&k->ssl, &k->conf);
        if (!r) r = mbedtls_ssl_set_hostname(&k->ssl, host);
        mbedtls_ssl_set_bio(&k->ssl, &k->net, mbedtls_net_send, mbedtls_net_recv, NULL);
        while (!r && (r = mbedtls_ssl_handshake(&k->ssl)) != 0)
            if (r == MBEDTLS_ERR_SSL_WANT_READ || r == MBEDTLS_ERR_SSL_WANT_WRITE) r = 0; else break;
        if (r) {
            fail_msg(e, "TLS with %s failed (-0x%04x)", host, -r);
            conn_close(k);
            free(k);
            return CURLE_COULDNT_CONNECT;
        }
    }
    /* Request */
    size_t cap = 4096;
    char *req = malloc(cap);
    int n = snprintf(req, cap, "%s %s HTTP/1.1\r\nHost: %s\r\nUser-Agent: %s\r\nAccept: */*\r\nConnection: close\r\n",
                     e->post ? "POST" : "GET", path, host, e->useragent ? e->useragent : "MiTahoe");
    for (struct curl_slist *h = e->headers; h && n > 0 && (size_t)n < cap - 512; h = h->next)
        n += snprintf(req + n, cap - (size_t)n, "%s\r\n", h->data);
    long body = e->post ? (e->postsize > 0 ? e->postsize : (e->postfields ? (long)strlen(e->postfields) : 0)) : 0;
    if (e->post) n += snprintf(req + n, cap - (size_t)n, "Content-Length: %ld\r\n", body);
    n += snprintf(req + n, cap - (size_t)n, "\r\n");
    CURLcode rc = CURLE_OK;
    if (conn_send(k, req, (size_t)n) != 0 || (body && conn_send(k, e->postfields, (size_t)body) != 0)) rc = CURLE_COULDNT_CONNECT;
    free(req);
    /* Response head */
    char line[8192];
    long content_length = -1;
    int chunked = 0;
    if (rc == CURLE_OK && conn_line(k, line, sizeof line) < 0) rc = CURLE_COULDNT_CONNECT;
    if (rc == CURLE_OK) {
        e->response_code = 0;
        sscanf(line, "HTTP/%*s %ld", &e->response_code);
        if (e->header_cb) { strcat(line, "\r\n"); e->header_cb(line, 1, strlen(line), e->header_data); }
        for (;;) {
            int l = conn_line(k, line, sizeof line);
            if (l < 0) { rc = CURLE_COULDNT_CONNECT; break; }
            if (l == 0) break;
            if (!strncasecmp(line, "Content-Length:", 15)) content_length = atol(line + 15);
            else if (!strncasecmp(line, "Transfer-Encoding:", 18) && strcasestr(line + 18, "chunked")) chunked = 1;
            else if (!strncasecmp(line, "Location:", 9)) {
                const char *v = line + 9;
                while (*v == ' ') v++;
                free(*location);
                *location = strdup(v);
            }
            if (e->header_cb) { size_t L = strlen(line); line[L] = '\r', line[L + 1] = '\n', line[L + 2] = 0; e->header_cb(line, 1, L + 2, e->header_data); }
        }
        if (e->header_cb && rc == CURLE_OK) e->header_cb("\r\n", 1, 2, e->header_data);
    }
    int redirect = *location && e->follow && e->response_code >= 300 && e->response_code < 400;
    /* Body */
    curl_off_t got = 0;
    long chunk_left = chunked ? -1 : content_length;
    while (rc == CURLE_OK && !redirect) {
        if (chunked && chunk_left <= 0) {
            if (chunk_left == 0 && conn_line(k, line, sizeof line) < 0) break; /* the CRLF after a chunk */
            if (conn_line(k, line, sizeof line) < 0) break;
            chunk_left = strtol(line, NULL, 16);
            if (chunk_left == 0) break;
        }
        if (!chunked && content_length >= 0 && got >= content_length) break;
        long a = conn_fill(k);
        if (a < 0) { rc = CURLE_COULDNT_CONNECT; break; }
        if (a == 0) break;
        size_t take = (size_t)a;
        if (chunk_left >= 0 && (long)take > chunk_left) take = (size_t)chunk_left;
        if (e->write_cb) {
            if (e->write_cb(k->buf + k->at, 1, take, e->write_data) != take) { rc = CURLE_WRITE_ERROR; break; }
        } else {
            fwrite(k->buf + k->at, 1, take, e->write_data ? (FILE *)e->write_data : stdout);
        }
        k->at += take;
        got += (curl_off_t)take;
        if (chunk_left >= 0) chunk_left -= (long)take;
        if (chunked && chunk_left == 0) chunk_left = 0;
        if (!e->noprogress && e->xferinfo && e->xferinfo(e->xferinfo_data, content_length > 0 ? content_length : 0, got, 0, 0) != 0) {
            rc = CURLE_WRITE_ERROR;
            break;
        }
    }
    conn_close(k);
    free(k);
    if (!redirect) { free(*location); *location = NULL; }
    return rc;
}

CURLcode curl_easy_perform(CURL *c) {
    Easy *e = (Easy *)c;
    if (!e || !e->url) return CURLE_URL_MALFORMAT;
    char *url = strdup(e->url);
    CURLcode rc = CURLE_OK;
    for (int hops = 0; hops < 8 && url; hops++) {
        char *next = NULL;
        rc = perform_one(e, url, &next);
        free(url);
        url = NULL;
        if (rc != CURLE_OK || !next) break;
        if (next[0] == '/') { /* a path on the same host */
            int tls;
            char host[256], port[8];
            const char *path;
            if (parse_url(e->url, &tls, host, sizeof host, port, sizeof port, &path) == 0) {
                size_t L = strlen(host) + strlen(next) + 16;
                url = malloc(L);
                snprintf(url, L, "%s://%s%s", tls ? "https" : "http", host, next);
            }
            free(next);
        } else {
            url = next;
        }
        e->post = 0; /* a redirect after POST becomes GET (303; curl does the same for 301/302) */
    }
    free(url);
    return rc;
}
