/*
 * gui.c — interface gráfica do k617ctl: um servidor HTTP mínimo em 127.0.0.1
 * que serve gui.html e uma API JSON. Incluído por k617ctl.c.
 * Cada acesso à API exige o cabeçalho X-Token gerado na abertura.
 */
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <pwd.h>
#include "gui_html.h"

static char g_token[33];
static int g_gui_quit = 0;
static double g_bye_at = 0;          /* janela fechada: encerra se ninguém voltar em alguns segundos */
static char g_token_file[512];

/* ---------- utilidades HTTP ---------- */
static int hexval(int c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

/* valor de um parâmetro da query string (decodificado); NULL se ausente */
static const char *qparam(const char *query, const char *name, char *out, size_t n)
{
    size_t nl = strlen(name);
    const char *p = query;
    while (p && *p) {
        if (!strncmp(p, name, nl) && p[nl] == '=') {
            p += nl + 1;
            size_t k = 0;
            while (*p && *p != '&' && k + 1 < n) {
                if (*p == '%' && hexval(p[1]) >= 0 && hexval(p[2]) >= 0) {
                    out[k++] = (char)(hexval(p[1]) * 16 + hexval(p[2]));
                    p += 3;
                } else {
                    out[k++] = *p == '+' ? ' ' : *p;
                    p++;
                }
            }
            out[k] = 0;
            return out;
        }
        p = strchr(p, '&');
        if (p) p++;
    }
    return NULL;
}

static void send_all(int c, const char *buf, size_t len)
{
    while (len > 0) {
        ssize_t w = write(c, buf, len);
        if (w <= 0) return;
        buf += w;
        len -= (size_t)w;
    }
}

static void respond(int c, int code, const char *type, const char *body, size_t len)
{
    char head[256];
    int n = snprintf(head, sizeof(head),
                     "HTTP/1.1 %d %s\r\nContent-Type: %s\r\nContent-Length: %zu\r\n"
                     "Cache-Control: no-store\r\nConnection: close\r\n\r\n",
                     code, code == 200 ? "OK" : code == 403 ? "Forbidden" : "Not Found", type, len);
    send_all(c, head, (size_t)n);
    send_all(c, body, len);
}

/* buffer JSON simples */
struct jbuf { char s[16384]; size_t n; };
static void jadd(struct jbuf *j, const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    int w = vsnprintf(j->s + j->n, sizeof(j->s) - j->n, fmt, ap);
    va_end(ap);
    if (w > 0) j->n = j->n + (size_t)w < sizeof(j->s) ? j->n + (size_t)w : sizeof(j->s) - 1;
}

static void respond_json(int c, struct jbuf *j) { respond(c, 200, "application/json", j->s, j->n); }

static void respond_error(int c, const char *err)
{
    struct jbuf j = {.n = 0};
    jadd(&j, "{\"ok\":false,\"error\":\"%s\"}", err);
    respond_json(c, &j);
}

/* ---------- acesso ao teclado sem encerrar o programa ---------- */
static int gui_open(int *rid, const char **err)
{
    int n = enumerate(g_devs, 64);
    const char *forced = opt("--device");
    int idx = -1;
    if (forced) {
        for (int i = 0; i < n; i++)
            if (!strcmp(g_devs[i].dev, forced)) idx = i;
        if (idx < 0) {                      /* caminho fora do sysfs: usa padrões */
            int fd = open(forced, O_RDWR | O_NONBLOCK);
            if (fd < 0) { *err = "not_found"; return -1; }
            *rid = 1;
            return fd;
        }
    } else {
        idx = find_best(n);
    }
    if (idx < 0) { *err = "not_found"; return -1; }
    int fd = open(g_devs[idx].dev, O_RDWR | O_NONBLOCK);
    if (fd < 0) { *err = (errno == EACCES || errno == EPERM) ? "no_permission" : "open_failed"; return -1; }
    *rid = control_report_id(&g_devs[idx]) ? control_report_id(&g_devs[idx]) : 1;
    return fd;
}

static void json_light(struct jbuf *j, const struct light_cfg *c)
{
    jadd(j, "{\"off\":%d,\"mode\":%d,\"nmodes\":%d,\"bright\":%d,\"speed\":%d,"
            "\"rgb\":\"%02x%02x%02x\",\"bg\":\"%02x%02x%02x\"}",
         c->off ? 1 : 0, mode_pos(c->mode), g_nmodes, c->bright, c->speed,
         c->rgb[0], c->rgb[1], c->rgb[2], c->bg[0], c->bg[1], c->bg[2]);
}

static void json_key(struct jbuf *j, int i, const struct mag *m, int *first)
{
    jadd(j, "%s\"%s\":[%d,%d,%d,%d,%d]", *first ? "" : ",", KEYS[i].name, m->type, m->press, m->release, m->rtp, m->rtr);
    *first = 0;
}

static void api_state(int c)
{
    int rid;
    const char *err;
    int fd = gui_open(&rid, &err);
    if (fd < 0) { respond_error(c, err); return; }
    struct jbuf *j = calloc(1, sizeof(*j));
    load_modes(fd, rid);
    struct light_cfg lc;
    int okl = read_light(fd, rid, &lc);
    struct mag_caps caps;
    int travel = read_caps(fd, rid, &caps) ? caps.travel : 340;
    int rate = read_mag_setting(fd, rid, MAG_SUB_POLLING);
    jadd(j, "{\"ok\":true,\"travel\":%d,\"polling\":%d,\"light\":", travel, rate > 0 ? rate * 1000 : 0);
    if (okl) json_light(j, &lc); else jadd(j, "null");
    jadd(j, ",\"keys\":{");
    int first = 1;
    for (int i = 0; i < N_KEYS; i++) {
        struct mag m;
        if (read_key(fd, rid, KEYS[i].row, KEYS[i].col, &m)) json_key(j, i, &m, &first);
    }
    jadd(j, "}}");
    close(fd);
    respond_json(c, j);
    free(j);
}

static int parse_hex6(const char *s, uint8_t out[3])
{
    if (!s || strlen(s) != 6) return 0;
    for (int i = 0; i < 6; i++) if (hexval(s[i]) < 0) return 0;
    for (int i = 0; i < 3; i++) out[i] = (uint8_t)(hexval(s[2 * i]) * 16 + hexval(s[2 * i + 1]));
    return 1;
}

static void api_light(int c, const char *q)
{
    int rid;
    const char *err;
    int fd = gui_open(&rid, &err);
    if (fd < 0) { respond_error(c, err); return; }
    char v[64];
    struct light_cfg cur, w;
    load_modes(fd, rid);
    if (!read_light(fd, rid, &cur)) { close(fd); respond_error(c, "Não consegui ler a luz atual."); return; }
    w = cur;
    if (qparam(q, "mode", v, sizeof(v))) {
        int m = atoi(v);
        if (m < 1 || m > g_nmodes) { close(fd); respond_error(c, "Efeito fora da faixa."); return; }
        w.mode = g_modes[m - 1];
    }
    if (qparam(q, "bright", v, sizeof(v))) { int b = atoi(v); if (b >= 1 && b <= 5) w.bright = b; }
    if (qparam(q, "speed", v, sizeof(v))) { int b = atoi(v); if (b >= 1 && b <= 5) w.speed = b; }
    if (qparam(q, "rgb", v, sizeof(v))) parse_hex6(v, w.rgb);
    if (qparam(q, "bg", v, sizeof(v))) parse_hex6(v, w.bg);
    if (qparam(q, "off", v, sizeof(v))) w.off = atoi(v) ? 1 : 0;
    double saved = g_timeout;
    g_timeout = 0.2;                       /* o teclado não confirma a gravação de luz */
    write_light(fd, rid, &w);
    g_timeout = saved;
    usleep(100000);
    struct light_cfg after;
    int ok = read_light(fd, rid, &after);
    close(fd);
    struct jbuf j = {.n = 0};
    jadd(&j, "{\"ok\":true,\"light\":");
    json_light(&j, ok ? &after : &w);
    jadd(&j, "}");
    respond_json(c, &j);
}

static int mm_param(const char *q, const char *name, int travel, int *out)
{
    char v[32];
    if (!qparam(q, name, v, sizeof(v))) return 0;
    for (char *p = v; *p; p++) if (*p == ',') *p = '.';
    char *end;
    double mm = strtod(v, &end);
    if (*end || end == v) return -1;
    int cv = (int)(mm * 100.0 + 0.5);
    if (cv < 1 || cv > travel) return -1;
    *out = cv;
    return 1;
}

static void api_trigger(int c, const char *q)
{
    char keys[1024], v[16];
    if (!qparam(q, "keys", keys, sizeof(keys)) || !*keys) { respond_error(c, "Nenhuma tecla selecionada."); return; }
    int idx[N_KEYS], n = 0;
    if (!strcasecmp(keys, "all")) {
        for (int i = 0; i < N_KEYS; i++) idx[n++] = i;
        keys[0] = 0;
    }
    for (char *tok = strtok(keys, ","); tok && n < N_KEYS; tok = strtok(NULL, ",")) {
        int found = -1;
        for (int i = 0; i < N_KEYS; i++) if (!strcasecmp(tok, KEYS[i].name)) found = i;
        if (found < 0) { respond_error(c, "Tecla desconhecida."); return; }
        idx[n++] = found;
    }
    int rid;
    const char *err;
    int fd = gui_open(&rid, &err);
    if (fd < 0) { respond_error(c, err); return; }
    struct mag_caps caps;
    int travel = read_caps(fd, rid, &caps) ? caps.travel : 340;
    if (travel <= 0 || travel > 1000) travel = 340;

    struct mag w;
    if (!read_key(fd, rid, KEYS[idx[0]].row, KEYS[idx[0]].col, &w)) { close(fd); respond_error(c, "Não consegui ler a tecla."); return; }
    int rt = qparam(q, "rt", v, sizeof(v)) ? atoi(v) != 0 : mag_has_rt(w.type);
    int split = qparam(q, "split", v, sizeof(v)) ? atoi(v) != 0 : mag_has_split(w.type);
    w.type = (split ? MAG_SPLIT : 0) + (rt ? MAG_RT : 0);
    int bad = 0;
    bad |= mm_param(q, "press", travel, &w.press) < 0;
    bad |= mm_param(q, "release", travel, &w.release) < 0;
    bad |= mm_param(q, "rtp", travel, &w.rtp) < 0;
    bad |= mm_param(q, "rtr", travel, &w.rtr) < 0;
    if (bad) { close(fd); respond_error(c, "Valor fora da faixa permitida."); return; }
    if (!split) { w.release = w.press; w.rtr = w.rtp; }

    uint8_t p[PACKET_LEN];
    new_packet(p, CMD_MAGNETIC);
    p[0] = rid; p[5] = 0x18; p[6] = w.type;
    for (int i = 0; i < n; i++) p[7 + KEYS[idx[i]].col] |= 1 << KEYS[idx[i]].row;
    int vals[4] = {w.press, w.release, w.rtp, w.rtr};
    for (int i = 0; i < 4; i++) { p[29 + i] = vals[i] & 0xFF; p[33 + i] = vals[i] >> 8; }
    double saved = g_timeout;
    g_timeout = 0.25;
    transact(fd, p, NULL, NULL);
    g_timeout = saved;
    usleep(150000);

    struct jbuf *j = calloc(1, sizeof(*j));
    int done = 0, first = 1;
    jadd(j, "{\"ok\":true,\"keys\":{");
    for (int i = 0; i < n; i++) {
        struct mag a;
        if (read_key(fd, rid, KEYS[idx[i]].row, KEYS[idx[i]].col, &a)) {
            json_key(j, idx[i], &a, &first);
            if (a.type == w.type && a.press == w.press && a.release == w.release && a.rtp == w.rtp && a.rtr == w.rtr) done++;
        }
    }
    jadd(j, "},\"done\":%d,\"total\":%d}", done, n);
    close(fd);
    respond_json(c, j);
    free(j);
}

static void api_polling(int c, const char *q)
{
    char v[16];
    int hz = qparam(q, "hz", v, sizeof(v)) ? atoi(v) : 0, code = hz / 1000;
    if (hz % 1000 || !(code == 1 || code == 2 || code == 4 || code == 8)) { respond_error(c, "Taxa inválida."); return; }
    int rid;
    const char *err;
    int fd = gui_open(&rid, &err);
    if (fd < 0) { respond_error(c, err); return; }
    uint8_t p[PACKET_LEN];
    new_packet(p, CMD_MAGNETIC);
    p[0] = rid; p[5] = 0x18; p[6] = MAG_SUB_POLLING; p[7] = 1; p[8] = code;
    double saved = g_timeout;
    g_timeout = 0.2;
    transact(fd, p, NULL, NULL);
    g_timeout = saved;
    close(fd);
    struct jbuf j = {.n = 0};
    jadd(&j, "{\"ok\":true}");
    respond_json(c, &j);
}

/* ---------- laço do servidor ---------- */
static void handle_client(int c)
{
    char req[16384];
    size_t n = 0;
    double end = now() + 3;
    while (n < sizeof(req) - 1 && now() < end) {
        if (!wait_readable(c, end - now())) break;
        ssize_t r = read(c, req + n, sizeof(req) - 1 - n);
        if (r <= 0) break;
        n += (size_t)r;
        req[n] = 0;
        if (strstr(req, "\r\n\r\n")) break;
    }
    req[n] = 0;
    char method[8] = "", target[4096] = "";
    if (sscanf(req, "%7s %4095s", method, target) != 2) { close(c); return; }
    char *query = strchr(target, '?');
    if (query) *query++ = 0;
    else query = "";

    if (!strcmp(target, "/") || !strcmp(target, "/index.html")) {
        respond(c, 200, "text/html; charset=utf-8", (const char *)gui_html, gui_html_len);
        close(c);
        return;
    }
    if (strncmp(target, "/api/", 5)) { respond(c, 404, "text/plain", "", 0); close(c); return; }

    /* exige o código desta sessão (evita que outro site mexa no teclado) */
    const char *tok = NULL;
    char qtok[40];
    for (char *line = strstr(req, "\r\n"); line; line = strstr(line + 2, "\r\n"))
        if (!strncasecmp(line + 2, "X-Token:", 8)) { tok = line + 10; break; }
    while (tok && *tok == ' ') tok++;
    if (!tok) tok = qparam(query, "t", qtok, sizeof(qtok));
    if (!tok || strncmp(tok, g_token, 32)) { respond(c, 403, "text/plain", "", 0); close(c); return; }

    int post = !strcmp(method, "POST");
    if (!strcmp(target, "/api/bye")) {          /* página fechada ou recarregada */
        g_bye_at = now() + 5;
        respond(c, 200, "text/plain", "", 0);
        close(c);
        return;
    }
    if (!strcmp(target, "/api/ping")) {         /* outra instância perguntando a versão */
        struct jbuf j = {.n = 0};
        jadd(&j, "{\"ok\":true,\"version\":\"%s\"}", VERSION);
        respond_json(c, &j);
        close(c);
        return;
    }
    g_bye_at = 0;
    if (!strcmp(target, "/api/state")) api_state(c);
    else if (post && !strcmp(target, "/api/light")) api_light(c, query);
    else if (post && !strcmp(target, "/api/trigger")) api_trigger(c, query);
    else if (post && !strcmp(target, "/api/polling")) api_polling(c, query);
    else if (post && !strcmp(target, "/api/quit")) {
        struct jbuf j = {.n = 0};
        jadd(&j, "{\"ok\":true}");
        respond_json(c, &j);
        g_gui_quit = 1;
    } else respond(c, 404, "text/plain", "", 0);
    close(c);
}

static void make_token(void)
{
    uint8_t r[16];
    int fd = open("/dev/urandom", O_RDONLY);
    if (fd < 0 || read(fd, r, sizeof(r)) != sizeof(r)) die("Não consegui gerar o código de sessão.");
    close(fd);
    for (int i = 0; i < 16; i++) sprintf(g_token + 2 * i, "%02x", r[i]);
}

static int in_path(const char *prog, char *out, size_t n)
{
    const char *path = getenv("PATH");
    if (!path) path = "/usr/local/bin:/usr/bin:/bin:/snap/bin";
    char buf[4096];
    snprintf(buf, sizeof(buf), "%s:/snap/bin", path);
    for (char *dir = strtok(buf, ":"); dir; dir = strtok(NULL, ":")) {
        snprintf(out, n, "%s/%s", dir, prog);
        if (access(out, X_OK) == 0) return 1;
    }
    return 0;
}

static void open_browser(const char *url)
{
    if (geteuid() == 0) return;           /* como root, o navegador não abre direito: só mostra o link */
    static const char *apps[] = {"google-chrome", "google-chrome-stable", "chromium", "chromium-browser",
                                 "microsoft-edge", "brave-browser", "vivaldi", NULL};
    char exe[600] = "", app_arg[256];
    int app = 0;
    if (!flag("--tab"))
        for (int i = 0; apps[i] && !app; i++) app = in_path(apps[i], exe, sizeof(exe));
    snprintf(app_arg, sizeof(app_arg), "--app=%s", url);
    pid_t pid = fork();
    if (pid == 0) {
        setsid();
        int nul = open("/dev/null", O_RDWR);
        if (nul >= 0) { dup2(nul, 0); dup2(nul, 1); dup2(nul, 2); }
        if (app) execl(exe, exe, app_arg, "--window-size=1220,1040", "--class=k617ctl", (char *)NULL);
        execlp("xdg-open", "xdg-open", url, (char *)NULL);
        _exit(127);
    }
}

/* instância única: o servidor guarda o código numa pasta só do usuário */
static void token_path(void)
{
    const char *rt = getenv("XDG_RUNTIME_DIR");
    if (rt && *rt) snprintf(g_token_file, sizeof(g_token_file), "%s/k617ctl-gui.token", rt);
    else snprintf(g_token_file, sizeof(g_token_file), "/tmp/k617ctl-gui-%u.token", (unsigned)getuid());
}

static int port_answers(int port)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return 0;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    int ok = connect(s, (struct sockaddr *)&a, sizeof(a)) == 0;
    close(s);
    return ok;
}

/* pedido HTTP curto para a instância que já está rodando nesta máquina */
static int http_local(int port, const char *method, const char *path, const char *tok, char *out, size_t n)
{
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) return -1;
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    a.sin_port = htons((uint16_t)port);
    if (connect(s, (struct sockaddr *)&a, sizeof(a)) < 0) { close(s); return -1; }
    char req[256];
    int len = snprintf(req, sizeof(req), "%s %s HTTP/1.0\r\nX-Token: %s\r\nConnection: close\r\n\r\n", method, path, tok);
    send_all(s, req, (size_t)len);
    size_t got = 0;
    double end = now() + 2;
    while (got < n - 1 && wait_readable(s, end - now())) {
        ssize_t r = read(s, out + got, n - 1 - got);
        if (r <= 0) break;
        got += (size_t)r;
    }
    out[got] = 0;
    close(s);
    return (int)got;
}

static void cmd_gui(void)
{
    g_quiet = 1;
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_IGN);
    token_path();
    if (!opt("--port") && port_answers(17617)) {
        FILE *tf = fopen(g_token_file, "r");
        char t[40] = "";
        if (tf && fgets(t, sizeof(t), tf) && strlen(t) >= 32) {
            fclose(tf);
            tf = NULL;
            t[32] = 0;
            char resp[1024];
            if (http_local(17617, "GET", "/api/ping", t, resp, sizeof(resp)) > 0
                && strstr(resp, "\"version\":\"" VERSION "\"")) {
                char url[128];
                snprintf(url, sizeof(url), "http://127.0.0.1:17617/?t=%s", t);
                printf("A interface já está aberta; trazendo a janela:\n  %s\n", url);
                open_browser(url);
                return;
            }
            /* aberta por uma versão anterior (ou travada): fecha e abre esta versão no lugar */
            http_local(17617, "POST", "/api/quit", t, resp, sizeof(resp));
            for (int i = 0; i < 40 && port_answers(17617); i++) usleep(100000);
            printf("Fechei a interface de uma versão anterior que estava aberta.\n");
        }
        if (tf) fclose(tf);
    }
    make_token();
    int s = socket(AF_INET, SOCK_STREAM, 0);
    if (s < 0) die("Não consegui abrir o servidor local.");
    int one = 1;
    setsockopt(s, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
    struct sockaddr_in a;
    memset(&a, 0, sizeof(a));
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    /* porta fixa (17617) para o navegador lembrar as cores recentes; se ocupada, qualquer livre */
    a.sin_port = htons(opt("--port") ? (uint16_t)int_opt("--port", 0, 1024, 65535, 0) : 17617);
    if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0) {
        if (opt("--port")) die("Não consegui abrir o servidor local: %s", strerror(errno));
        a.sin_port = 0;
        if (bind(s, (struct sockaddr *)&a, sizeof(a)) < 0) die("Não consegui abrir o servidor local: %s", strerror(errno));
    }
    if (listen(s, 8) < 0) die("Não consegui abrir o servidor local: %s", strerror(errno));
    socklen_t al = sizeof(a);
    getsockname(s, (struct sockaddr *)&a, &al);
    char url[128];
    snprintf(url, sizeof(url), "http://127.0.0.1:%d/?t=%s", ntohs(a.sin_port), g_token);
    printf("Interface do K617 aberta em:\n  %s\n", url);
    if (geteuid() == 0)
        printf("(rodando como root: abra o link acima no navegador. Para abrir sozinho, instale\n"
               " a regra com \"sudo ./k617ctl install-udev\" e rode sem sudo.)\n");
    printf("Para encerrar: feche a janela, use o botão Fechar, ou Ctrl+C aqui.\n");
    fflush(stdout);
    if (ntohs(a.sin_port) == 17617) {
        int tf = open(g_token_file, O_WRONLY | O_CREAT | O_TRUNC, 0600);
        if (tf >= 0) { if (write(tf, g_token, 32) != 32) {} close(tf); }
    }
    open_browser(url);
    double idle_until = now() + 1800;
    while (!g_gui_quit && now() < idle_until && !(g_bye_at && now() > g_bye_at)) {
        if (!wait_readable(s, 1.0)) continue;
        int c = accept(s, NULL, NULL);
        if (c < 0) continue;
        handle_client(c);
        idle_until = now() + 1800;
    }
    close(s);
    if (ntohs(a.sin_port) == 17617) unlink(g_token_file);
    printf("Interface encerrada.\n");
}

/* ---------- instalação: regra udev e atalho no menu ---------- */
static void cmd_install_udev(void)
{
    if (geteuid() != 0) die("Rode com sudo: sudo ./k617ctl install-udev");
    const char *path = "/etc/udev/rules.d/70-redragon-k617.rules";
    /* versões antigas gravavam 99-…, que chega tarde demais para o uaccess */
    FILE *old = fopen("/etc/udev/rules.d/99-redragon-k617.rules", "r");
    if (old) {
        char line[256] = "";
        if (fgets(line, sizeof(line), old) && strstr(line, "K617")) unlink("/etc/udev/rules.d/99-redragon-k617.rules");
        fclose(old);
    }
    FILE *f = fopen(path, "w");
    if (!f) die("Não consegui escrever %s: %s", path, strerror(errno));
    fprintf(f, "# Redragon K617RGB-MP (Fizz Magnetic+) — acesso sem sudo ao canal de configuração.\n"
               "# Criado por k617ctl. 2e3c:c365 = modo normal; c366/c367/c368 = modo gamepad.\n");
    for (int pid = 0xC365; pid <= 0xC368; pid++)
        fprintf(f, "SUBSYSTEM==\"hidraw\", ATTRS{idVendor}==\"2e3c\", ATTRS{idProduct}==\"%04x\", TAG+=\"uaccess\"\n", pid);
    fclose(f);
    printf("Regra gravada em %s\n", path);
    int r1 = system("udevadm control --reload");
    int r2 = system("udevadm trigger --subsystem-match=hidraw");
    if (r1 || r2) printf("Aviso: não consegui recarregar o udev automaticamente; desconecte e reconecte o teclado.\n");
    else printf("Pronto. Se o acesso não liberar na hora, desconecte e reconecte o teclado.\n");
}

static int copy_file(const char *src, const char *dst, mode_t mode)
{
    int in = open(src, O_RDONLY);
    if (in < 0) return -1;
    char tmp[600];
    snprintf(tmp, sizeof(tmp), "%s.tmp", dst);
    int out = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, mode);
    if (out < 0) { close(in); return -1; }
    char buf[65536];
    ssize_t r;
    while ((r = read(in, buf, sizeof(buf))) > 0)
        if (write(out, buf, (size_t)r) != r) { close(in); close(out); return -1; }
    close(in);
    close(out);
    return rename(tmp, dst);
}

static void mkdir_p(const char *path)
{
    char tmp[512];
    snprintf(tmp, sizeof(tmp), "%s", path);
    for (char *p = tmp + 1; *p; p++)
        if (*p == '/') { *p = 0; mkdir(tmp, 0755); *p = '/'; }
    mkdir(tmp, 0755);
}

static void cmd_install_desktop(void)
{
    if (access("/usr/share/applications/k617ctl.desktop", F_OK) == 0)
        die("O pacote k617-teclado já instalou o atalho \"K617 Teclado\" no menu; não precisa deste comando.");
    if (geteuid() == 0) die("Rode sem sudo: ./k617ctl install-desktop (o atalho é do seu usuário).");
    const char *home = getenv("HOME");
    if (!home) die("HOME não definido.");
    char self[512], bindir[512], bin[600], appdir[512], desk[600];
    ssize_t n = readlink("/proc/self/exe", self, sizeof(self) - 1);
    if (n <= 0) die("Não consegui localizar o próprio executável.");
    self[n] = 0;
    snprintf(bindir, sizeof(bindir), "%s/.local/bin", home);
    snprintf(bin, sizeof(bin), "%s/k617ctl", bindir);
    snprintf(appdir, sizeof(appdir), "%s/.local/share/applications", home);
    snprintf(desk, sizeof(desk), "%s/k617ctl.desktop", appdir);
    mkdir_p(bindir);
    mkdir_p(appdir);
    if (strcmp(self, bin) && copy_file(self, bin, 0755) != 0) die("Não consegui copiar o programa para %s", bin);
    FILE *f = fopen(desk, "w");
    if (!f) die("Não consegui criar %s", desk);
    fprintf(f, "[Desktop Entry]\nType=Application\nName=K617 Teclado\n"
               "Comment=Luz e switches magnéticos do Redragon K617\n"
               "Exec=%s gui\nIcon=input-keyboard\nTerminal=false\n"
               "Categories=Settings;HardwareSettings;\n", bin);
    fclose(f);
    chmod(desk, 0755);
    printf("Atalho criado: procure \"K617 Teclado\" no menu de aplicativos.\n"
           "Programa copiado para %s\n", bin);
    if (access("/etc/udev/rules.d/70-redragon-k617.rules", F_OK) != 0 && access("/usr/lib/udev/rules.d/70-k617ctl.rules", F_OK) != 0)
        printf("Falta a permissão do teclado: rode uma vez  sudo ./k617ctl install-udev\n");
}
