/* web-sunucu - Kucuk bir web sunucusu: bir klasordeki dosyalari HTTP ile sunar.
 *
 *   web-sunucu               bulunulan klasor, port 80
 *   web-sunucu 8080 /belgeler
 * Tarayicidan http://<PyOs'un IP adresi>/ acilir (QEMU'da: make run-ag ve
 * http://localhost:8080/). Klasorler icin dosya listesi uretir. Ctrl+C ile durur. */
#include <pyos.h>

static char root[256];
static char req[4096], buf[16 * 1024];

static const char *content_type(const char *path) {
    const char *dot = strrchr(path, '.');
    if (!dot) return "application/octet-stream";
    if (!strcmp(dot, ".html") || !strcmp(dot, ".htm")) return "text/html; charset=utf-8";
    if (!strcmp(dot, ".txt") || !strcmp(dot, ".c") || !strcmp(dot, ".h") || !strcmp(dot, ".md")) return "text/plain; charset=utf-8";
    if (!strcmp(dot, ".css")) return "text/css";
    if (!strcmp(dot, ".js")) return "text/javascript";
    if (!strcmp(dot, ".png")) return "image/png";
    if (!strcmp(dot, ".jpg") || !strcmp(dot, ".jpeg")) return "image/jpeg";
    if (!strcmp(dot, ".wav")) return "audio/wav";
    return "application/octet-stream";
}

/* "%C5%9Fiir.txt" -> "şiir.txt"; ".." iceren yollari reddet */
static bool decode_path(const char *in, char *out, size_t n) {
    size_t o = 0;
    for (; *in && *in != ' ' && *in != '?' && o < n - 1; in++) {
        if (*in == '%' && in[1] && in[2]) {
            char hex[3] = { in[1], in[2], 0 };
            out[o++] = (char)strtol(hex, NULL, 16);
            in += 2;
        } else out[o++] = *in == '+' ? ' ' : *in;
    }
    out[o] = '\0';
    return out[0] == '/' && !strstr(out, "..");
}

static void send_text(int s, int status, const char *title, const char *body) {
    int n = snprintf(buf, sizeof buf, "HTTP/1.0 %d %s\r\nContent-Type: text/html; charset=utf-8\r\n"
                     "Content-Length: %d\r\nServer: PyOs\r\n\r\n%s", status, title, (int)strlen(body), body);
    net_send(s, buf, (size_t)n);
}

static int serve_dir(int s, const char *path, const char *url) {
    DIR *d = opendir(path);
    if (!d) return -1;
    static char page[12 * 1024];
    int n = snprintf(page, sizeof page, "<!DOCTYPE html><html><head><meta charset=\"utf-8\"><title>PyOs: %s</title>"
                     "<style>body{font-family:sans-serif;background:#1f2229;color:#eceef2;padding:2em}"
                     "a{color:#5b8cff}</style></head><body><h2>PyOs ++ &mdash; %s</h2><ul>", url, url);
    struct dirent *e;
    while ((e = readdir(d)) && n < (int)sizeof page - 400) {
        n += snprintf(page + n, sizeof page - (size_t)n, "<li><a href=\"%s%s%s%s\">%s%s</a> %s</li>",
                      url, url[strlen(url) - 1] == '/' ? "" : "/", e->d_name, e->d_type == DT_DIR ? "/" : "",
                      e->d_name, e->d_type == DT_DIR ? "/" : "", "");
    }
    closedir(d);
    n += snprintf(page + n, sizeof page - (size_t)n, "</ul></body></html>");
    send_text(s, 200, "OK", page);
    return 200;
}

static int serve(int s) {
    size_t have = 0;
    while (!strstr(req, "\r\n\r\n") && have < sizeof req - 1) {
        long k = net_recv(s, req + have, sizeof req - 1 - have, 5000);
        if (k <= 0) return -1;
        have += (size_t)k;
        req[have] = '\0';
    }
    if (strncmp(req, "GET ", 4) != 0) { send_text(s, 405, "Method Not Allowed", "<h1>405</h1>"); return 405; }
    char url[256], path[512];
    if (!decode_path(req + 4, url, sizeof url)) { send_text(s, 400, "Bad Request", "<h1>400</h1>"); return 400; }
    snprintf(path, sizeof path, "%s%s", strcmp(root, "/") ? root : "", url);
    struct stat st;
    if (stat(path, &st) < 0) { send_text(s, 404, "Not Found", "<h1>404 - Bulunamadı</h1>"); return 404; }
    if (S_ISDIR(st.st_mode)) return serve_dir(s, path, url);
    int fd = open(path, O_RDONLY);
    if (fd < 0) { send_text(s, 403, "Forbidden", "<h1>403</h1>"); return 403; }
    int n = snprintf(buf, sizeof buf, "HTTP/1.0 200 OK\r\nContent-Type: %s\r\nContent-Length: %lu\r\nServer: PyOs\r\n\r\n",
                     content_type(path), (unsigned long)st.st_size);
    net_send(s, buf, (size_t)n);
    long k;
    while ((k = read(fd, buf, sizeof buf)) > 0) if (net_send(s, buf, (size_t)k) != k) break;
    close(fd);
    return 200;
}

int main(int argc, char **argv) {
    int port = argc > 1 ? atoi(argv[1]) : 80;
    if (argc > 2) { if (chdir(argv[2]) < 0) { printf("web-sunucu: %s: %s\n", argv[2], strerror(errno)); return 1; } }
    if (!getcwd(root, sizeof root)) strncpy_safe(root, "/", sizeof root);
    int ls = net_socket(NET_TCP);
    if (ls < 0) { printf("web-sunucu: %s\n", strerror(-ls)); return 1; }
    int err = net_bind(ls, 0, port);
    if (err < 0 || (err = net_listen(ls)) < 0) { printf("web-sunucu: port %d açılamadı: %s\n", port, strerror(-err)); return 1; }
    struct net_info in;
    char ip[NET_ADDR_STRLEN];
    net_info(&in);
    printf("web-sunucu: http://%s:%d/ adresinde %s klasörü sunuluyor (durdurmak için Ctrl+C)\n",
           net_ip_str(in.ip, ip), port, root);
    for (;;) {
        struct net_addr cip; int cport;               /* IPv4 ya da IPv6 */
        int c = net_accept_addr(ls, &cip, &cport);
        if (c < 0) { printf("web-sunucu: %s\n", strerror(-c)); return 1; }
        memset(req, 0, sizeof req);
        int status = serve(c);
        net_close(c);
        char *eol = strchr(req, '\r');
        if (eol) *eol = '\0';
        printf(cip.v6 ? "[%s]:%d  %s  -> %d\n" : "%s:%d  %s  -> %d\n", net_addr_str(&cip, ip), cport, req, status);
    }
}
