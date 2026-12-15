#include "webui.h"

#include "config.h"
#include "log.h"
#include "runtime.h"
#include "service.h"

#include "cpu_load.h"
#include "webui_page.h"

#ifdef WA_HAVE_GLINT
#include "capture.h"
#endif

#include <arpa/inet.h>
#include <errno.h>
#include <netinet/in.h>
#include <poll.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <strings.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static pthread_t g_thread;
static volatile int g_run;
static wa_config *g_cfg;
static wa_led_layout *g_layout;
static const char *g_config_path;
static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

static int parse_service_mode(const char *body)
{
    const char *p = strstr(body, "mode=");
    if (!p)
        return -1;
    p += 5;
    char name[24];
    size_t i = 0;
    while (p[i] && p[i] != '\n' && p[i] != '\r' && i + 1 < sizeof(name)) {
        name[i] = p[i];
        i++;
    }
    name[i] = 0;
    return wa_service_set_mode_name(name);
}

static void send_all(int fd, const char *data, size_t len)
{
    while (len > 0) {
        ssize_t n = send(fd, data, len, 0);
        if (n <= 0)
            return;
        data += n;
        len -= (size_t)n;
    }
}

static void http_reply(int fd, int code, const char *ctype, const char *body)
{
    char hdr[256];
    size_t blen = body ? strlen(body) : 0;
    snprintf(hdr, sizeof(hdr),
             "HTTP/1.1 %d OK\r\nConnection: close\r\nContent-Type: %s\r\nContent-Length: %zu\r\n\r\n", code,
             ctype, blen);
    send_all(fd, hdr, strlen(hdr));
    if (body && blen)
        send_all(fd, body, blen);
}

static int header_content_length(const char *headers)
{
    for (const char *line = headers; line && *line;) {
        const char *eol = strstr(line, "\r\n");
        size_t linelen = eol ? (size_t)(eol - line) : strlen(line);
        if (linelen >= 15 && strncasecmp(line, "Content-Length:", 15) == 0) {
            const char *p = line + 15;
            while (*p == ' ' || *p == '\t')
                p++;
            return atoi(p);
        }
        if (!eol || (eol[2] == '\r' && eol[3] == '\n'))
            break;
        line = eol + 2;
    }
    return -1;
}

/* Finishes reading a POST body. hend must be found before the request line is split in place. */
static int read_request_body(int fd, char *buf, size_t cap, const char *req, ssize_t req_len,
                             const char *hend, int content_len)
{
    if (!hend)
        return -1;
    size_t hdr_bytes = (size_t)(hend - req) + 4;
    size_t initial = req_len > (ssize_t)hdr_bytes ? (size_t)req_len - hdr_bytes : 0;

    if (content_len < 0) {
        if (initial == 0 || initial >= cap)
            return -1;
        memcpy(buf, req + hdr_bytes, initial);
        buf[initial] = 0;
        return (int)initial;
    }
    if (content_len <= 0 || content_len >= (int)cap)
        return -1;

    size_t need = (size_t)content_len;
    size_t copy = initial < need ? initial : need;
    memcpy(buf, req + hdr_bytes, copy);
    size_t got = copy;
    while (got < need) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int pr = poll(&pfd, 1, 5000);
        if (pr <= 0)
            break;
        ssize_t n = recv(fd, buf + got, need - got, 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (n == 0)
            break;
        got += (size_t)n;
    }
    if (got < need)
        return -1;
    buf[got] = 0;
    return (int)got;
}

static int read_http_request(int fd, char *req, size_t cap)
{
    size_t len = 0;
    for (int i = 0; i < 300; i++) {
        struct pollfd pfd = {.fd = fd, .events = POLLIN};
        int pr = poll(&pfd, 1, 100);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (pr == 0)
            continue;
        ssize_t n = recv(fd, req + len, cap - len - 1, 0);
        if (n < 0) {
            if (errno == EINTR)
                continue;
            return -1;
        }
        if (n == 0)
            return -1;
        len += (size_t)n;
        req[len] = 0;
        if (strstr(req, "\r\n\r\n"))
            return (int)len;
        if (len + 1 >= cap)
            break;
    }
    return len > 0 ? (int)len : -1;
}

static void handle_client(int fd)
{
    char req[4096];
    ssize_t n = read_http_request(fd, req, sizeof(req));
    if (n <= 0) {
        http_reply(fd, 400, "text/plain", "bad request");
        close(fd);
        return;
    }
    req[n] = 0;
    /* Parse headers before splitting the request line (a NUL stops strstr/strlen on the buffer). */
    int content_len = header_content_length(req);
    char *hend = strstr(req, "\r\n\r\n");

    char *method = req;
    char *path = strchr(req, ' ');
    if (!path) {
        http_reply(fd, 400, "text/plain", "bad request line");
        close(fd);
        return;
    }
    *path++ = 0;
    char *path_end = strchr(path, ' ');
    if (path_end)
        *path_end = 0;

    if (!strcmp(method, "GET") && (!strcmp(path, "/") || !strcmp(path, "/index.html"))) {
        http_reply(fd, 200, "text/html; charset=utf-8", WA_WEBUI_HTML);
    } else if (!strcmp(method, "GET") && !strcmp(path, "/api/config")) {
        FILE *f = fopen(g_config_path, "r");
        if (!f) {
            http_reply(fd, 404, "text/plain", "config missing");
        } else {
            fseek(f, 0, SEEK_END);
            long sz = ftell(f);
            fseek(f, 0, SEEK_SET);
            char *body = malloc((size_t)sz + 1);
            if (!body) {
                fclose(f);
                http_reply(fd, 500, "text/plain", "oom");
            } else {
                if (fread(body, 1, (size_t)sz, f) != (size_t)sz) {
                    free(body);
                    fclose(f);
                    http_reply(fd, 500, "text/plain", "read failed");
                    close(fd);
                    return;
                }
                body[sz] = 0;
                fclose(f);
                http_reply(fd, 200, "text/plain; charset=utf-8", body);
                free(body);
            }
        }
    } else if (!strcmp(method, "POST") && !strcmp(path, "/api/config")) {
        char body[8192];
        int blen = read_request_body(fd, body, sizeof(body), req, n, hend, content_len);
        if (blen < 0) {
            char msg[64];
            snprintf(msg, sizeof(msg), "bad body (len=%d, hdr=%d)", content_len, hend ? 1 : 0);
            http_reply(fd, 400, "text/plain", msg);
        } else {
            FILE *f = fopen(g_config_path, "w");
            if (!f) {
                http_reply(fd, 500, "text/plain", "write failed");
            } else {
                fputs(body, f);
                fclose(f);
                pthread_mutex_lock(&g_lock);
                char err[256];
                int rc = wa_runtime_reload(g_config_path, g_cfg, g_layout, err, sizeof(err));
                pthread_mutex_unlock(&g_lock);
                if (rc < 0) {
                    http_reply(fd, 400, "text/plain", err);
                } else {
                    if (g_cfg->auto_start_live && g_cfg->wled_host[0] &&
                        wa_service_get_mode() == WA_SVC_STOPPED)
                        wa_service_set_mode_name("live");
                    http_reply(fd, 200, "text/plain", "saved and reloaded");
                }
            }
        }
    } else if (!strcmp(method, "POST") &&
               (!strcmp(path, "/api/layout-test") || !strcmp(path, "/api/service"))) {
        char body[512];
        memset(body, 0, sizeof(body));
        if (content_len > 0) {
            int blen = read_request_body(fd, body, sizeof(body), req, n, hend, content_len);
            if (blen < 0) {
                http_reply(fd, 400, "text/plain", "bad body");
                close(fd);
                return;
            }
        }
        if (!strcmp(path, "/api/layout-test"))
            wa_service_set_mode_name("test");
        else if (parse_service_mode(body) != 0) {
            http_reply(fd, 400, "text/plain", "unknown mode (use live, test, stop)");
            close(fd);
            return;
        }
        pthread_mutex_lock(&g_lock);
        char err[256];
        int rc = wa_runtime_reload(g_config_path, g_cfg, g_layout, err, sizeof(err));
        pthread_mutex_unlock(&g_lock);
        if (rc < 0)
            http_reply(fd, 400, "text/plain", err);
        else {
            char msg[80];
            snprintf(msg, sizeof(msg), "ok mode=%s", wa_service_mode_name(wa_service_get_mode()));
            http_reply(fd, 200, "text/plain", msg);
        }
    } else if (!strcmp(method, "GET") && !strcmp(path, "/api/status")) {
        char body[384];
        int cpu_tenths = (int)(wa_cpu_load_percent() * 10.f + 0.5f);
        snprintf(body, sizeof(body),
                 "{\"version\":\"%s\",\"leds\":%d,\"mode\":\"%s\",\"total\":%d,\"capture_height\":%d,"
                 "\"payload_cpu_pct\":%.1f,\"cpu_pct\":%.1f}\n",
                 WA_VERSION, g_layout->count, wa_service_mode_name(wa_service_get_mode()),
                 config_total_leds(g_cfg), g_cfg->capture_height, cpu_tenths / 10.0, cpu_tenths / 10.0);
        http_reply(fd, 200, "application/json", body);
    } else {
        http_reply(fd, 404, "text/plain", "not found");
    }
    close(fd);
}

static void *webui_thread(void *arg)
{
    (void)arg;
    /* Its CPU time goes into the periodic breakdown in the log. */
    wa_cpu_thread_attach(WA_CPU_THREAD_WEBUI);
    int srv = socket(AF_INET, SOCK_STREAM, 0);
    if (srv < 0)
        return NULL;
    int one = 1;
    setsockopt(srv, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in addr;
    memset(&addr, 0, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(g_cfg->webui_port);
    if (bind(srv, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        wa_log("webui: bind port %u failed (errno %d)", (unsigned)g_cfg->webui_port, errno);
        close(srv);
        return NULL;
    }
    listen(srv, 8);
    wa_log("webui: http://<ps5-ip>:%u/", (unsigned)g_cfg->webui_port);
    while (g_run) {
        struct pollfd pfd = {.fd = srv, .events = POLLIN};
        int pr = poll(&pfd, 1, 500);
        /* Its CPU time goes into the periodic breakdown in the log. */
        (void)wa_cpu_self_ns(WA_CPU_THREAD_WEBUI);
        if (pr < 0) {
            if (errno == EINTR)
                continue;
            break;
        }
        if (pr == 0)
            continue;
        struct sockaddr_in cli;
        socklen_t clen = sizeof(cli);
        int fd = accept(srv, (struct sockaddr *)&cli, &clen);
        if (fd < 0)
            continue;
        handle_client(fd);
    }
    close(srv);
    return NULL;
}

int webui_start(wa_config *cfg, wa_led_layout *layout, const char *config_path)
{
    if (!cfg->webui_enable)
        return 0;
    g_cfg = cfg;
    g_layout = layout;
    g_config_path = config_path;
    g_run = 1;
    pthread_attr_t at;
    pthread_attr_init(&at);
    pthread_attr_setstacksize(&at, 256 * 1024);
    int rc = pthread_create(&g_thread, &at, webui_thread, NULL);
    pthread_attr_destroy(&at);
    if (rc != 0)
        return -1;
    return 0;
}

void webui_stop(void)
{
    g_run = 0;
    if (g_cfg && g_cfg->webui_enable)
        pthread_join(g_thread, NULL);
}

int webui_take_layout_test_request(void)
{
    return wa_service_get_mode() == WA_SVC_LAYOUT_TEST;
}