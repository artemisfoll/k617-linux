/*
 * k617ctl - controle nativo (Linux) para o Redragon K617RGB-MP (switch magnético).
 *
 * Fala direto com o teclado via /dev/hidraw. Protocolo extraído por engenharia
 * reversa estática do software oficial V2.06.04 (ver README.md).
 *
 * Segurança:
 *   - comandos que mudam configuração só simulam; use --send para enviar;
 *   - firmware/bootloader (0x0B) e gravação de número de série (0x16) bloqueados.
 *
 * Compilar:  gcc -O2 -static -o k617ctl k617ctl.c
 */
#define _GNU_SOURCE
#include <ctype.h>
#include <dirent.h>
#include <signal.h>
#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/select.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

#define VERSION "0.9.2"
#define PACKET_LEN 64
#ifndef SYSFS_HIDRAW
#define SYSFS_HIDRAW "/sys/class/hidraw"
#endif

/* Comandos "no fio" (já depois do remapeamento feito pelo witmodSdk.dll) */
enum {
    CMD_HANDSHAKE = 0x01,
    CMD_KB_LIGHT = 0x07,
    CMD_LIGHT_MODE_GET = 0x0A,
    CMD_FIRMWARE = 0x0B,
    CMD_SERIAL_GET = 0x15,
    CMD_SERIAL_SET = 0x16,
    CMD_MAGNETIC = 0x21,
};
#define MAG_SUB_QUERY 0x04

static const char *blocked_reason(int cmd)
{
    if (cmd == CMD_FIRMWARE) return "entra no modo de atualização de firmware (bootloader)";
    if (cmd == CMD_SERIAL_SET) return "grava o número de série do aparelho";
    return NULL;
}

static const char *mag_dangerous(int sub)
{
    switch (sub) {
    case 0x03: return "modo de calibração";
    case 0x07: return "calibração de uma tecla";
    case 0x09: return "altera parâmetro que REINICIA o teclado";
    case 0x0F: return "calibração de todas as teclas";
    }
    return NULL;
}

/* Lista de aparelhos suportados embutida no witmodSdk.dll (VID, PID).
 * O K617RGB-MP-PT é o 2E3C:C365 (chip Artery "YaTeLi 01"); C366/C367/C368 são
 * o mesmo teclado em modo gamepad (Xbox360 / clássico / desativado). */
static const int KNOWN_IDS[][2] = {
    {0x2E3C, 0xC365}, {0x2E3C, 0xC366}, {0x2E3C, 0xC367}, {0x2E3C, 0xC368},
    {0x2E3C, 0x7500}, {0x2E3C, 0x7501}, {0x2E3C, 0x7506}, {0x2E3C, 0xC370}, {0x2E3C, 0xC371},
    {0x0416, 0x7372}, {0x0416, 0x7472}, {0x0416, 0x7473}, {0x0416, 0x7474}, {0x0416, 0x7402},
    {0x0416, 0x7403}, {0x0416, 0x7404}, {0x0416, 0xC375}, {0x0416, 0x7476},
    {0x0416, 0xB23C}, {0x0416, 0xC345}, {0x0C45, 0xA21C},
    {0x4A4C, 0xE987}, {0x4A4C, 0xE988}, {0x4A4C, 0xE989}, {0x1FC9, 0x0091},
    {0x17EF, 0x61D4}, {0x17EF, 0x61D6},
};
/* PIDs em modo gamepad: o software oficial usa a interface 3 nesses casos */
static int gamepad_pid(int pid) { return pid == 0x7473 || pid == 0x7474 || pid == 0xC366 || pid == 0xC367; }
#define N_KNOWN (int)(sizeof(KNOWN_IDS) / sizeof(KNOWN_IDS[0]))

/* Matriz do layout BR (KeyInfo_7153BRHEXYXCPARGB.config) */
struct key { const char *name; int col, row; };
static const struct key KEYS[] = {
    {"ESC", 0, 1}, {"1", 1, 1}, {"2", 2, 1}, {"3", 3, 1}, {"4", 4, 1}, {"5", 5, 1},
    {"6", 6, 1}, {"7", 7, 1}, {"8", 8, 1}, {"9", 9, 1}, {"0", 10, 1},
    {"MINUS", 11, 1}, {"EQUAL", 12, 1}, {"BACKSPACE", 14, 1},
    {"TAB", 0, 2}, {"Q", 1, 2}, {"W", 2, 2}, {"E", 3, 2}, {"R", 4, 2}, {"T", 5, 2},
    {"Y", 6, 2}, {"U", 7, 2}, {"I", 8, 2}, {"O", 9, 2}, {"P", 10, 2},
    {"ACUTE", 11, 2}, {"LBRACKET", 12, 2},
    {"CAPSLK", 0, 3}, {"A", 2, 3}, {"S", 3, 3}, {"D", 4, 3}, {"F", 5, 3}, {"G", 6, 3},
    {"H", 7, 3}, {"J", 8, 3}, {"K", 9, 3}, {"L", 10, 3}, {"CEDILLA", 11, 3},
    {"TILDE", 12, 3}, {"RBRACKET", 13, 3}, {"ENTER", 14, 3},
    {"LSHIFT", 0, 4}, {"BACKSLASH", 1, 4}, {"Z", 2, 4}, {"X", 3, 4}, {"C", 4, 4},
    {"V", 5, 4}, {"B", 6, 4}, {"N", 7, 4}, {"M", 8, 4}, {"COMMA", 9, 4},
    {"PERIOD", 10, 4}, {"SEMICOLON", 11, 4}, {"SLASH", 12, 4}, {"RSHIFT", 14, 4},
    {"LCTRL", 0, 5}, {"LWIN", 1, 5}, {"LALT", 2, 5}, {"SPACE", 6, 5},
    {"RALT", 9, 5}, {"FN", 10, 5}, {"MENU", 11, 5}, {"RCTRL", 14, 5},
};
#define N_KEYS (int)(sizeof(KEYS) / sizeof(KEYS[0]))
#define MATRIX_COLS 22

/* ------------------------------------------------------------------------ */
/* Utilidades                                                               */
/* ------------------------------------------------------------------------ */
static void die(const char *fmt, ...)
{
    fflush(stdout);
    va_list ap;
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    exit(1);
}

int parse_int_hex(const char *s);

static double now(void)
{
    struct timeval tv;
    gettimeofday(&tv, NULL);
    return tv.tv_sec + tv.tv_usec / 1e6;
}

static void show_packet(const char *label, const uint8_t *p, int n)
{
    printf("%s (%d bytes):\n", label, n);
    for (int off = 0; off < n; off += 16) {
        printf("  %02d:", off);
        for (int i = off; i < off + 16 && i < n; i++) printf(" %02x", p[i]);
        printf("\n");
    }
    fflush(stdout);
}

/* ------------------------------------------------------------------------ */
/* Opções de linha de comando                                               */
/* ------------------------------------------------------------------------ */
static int g_argc;
static char **g_argv;
static const char *FLAGS[] = {"--send", "--force", "--force-dangerous", "--raw", "--dry-run", "--off", "--all", "--tab", "--help", "-h", NULL};

static int is_flag(const char *a)
{
    for (int i = 0; FLAGS[i]; i++)
        if (!strcmp(a, FLAGS[i])) return 1;
    return 0;
}

static const char *opt(const char *name)
{
    for (int i = 1; i < g_argc; i++) {
        if (!strcmp(g_argv[i], name)) {
            if (i + 1 >= g_argc) die("Faltou o valor de %s.", name);
            return g_argv[i + 1];
        }
        size_t n = strlen(name);
        if (!strncmp(g_argv[i], name, n) && g_argv[i][n] == '=') return g_argv[i] + n + 1;
    }
    return NULL;
}

static int flag(const char *name)
{
    for (int i = 1; i < g_argc; i++)
        if (!strcmp(g_argv[i], name)) return 1;
    return 0;
}

/* argumentos posicionais (ignora opções e seus valores) */
static int positional(char **out, int max)
{
    int n = 0;
    for (int i = 1; i < g_argc; i++) {
        const char *a = g_argv[i];
        if (!strncmp(a, "--", 2) || !strcmp(a, "-h")) {
            if (!is_flag(a) && !strchr(a, '=')) i++;
            continue;
        }
        if (n < max) out[n++] = g_argv[i];
    }
    return n;
}

static long parse_int(const char *s, const char *what, long lo, long hi)
{
    char *end;
    errno = 0;
    long v = strtol(s, &end, 0);
    if (errno || *end || end == s) die("Valor inválido para %s: %s", what, s);
    if (v < lo || v > hi) die("%s precisa estar entre %ld e %ld.", what, lo, hi);
    return v;
}

static long int_opt(const char *name, long def, long lo, long hi, int required)
{
    const char *v = opt(name);
    if (!v) {
        if (required) die("Opção obrigatória: %s", name);
        return def;
    }
    return parse_int(v, name, lo, hi);
}

static void rgb_opt(const char *name, uint8_t out[3], uint32_t def)
{
    const char *v = opt(name);
    uint32_t c = def;
    if (v) {
        if (*v == '#') v++;
        if (strlen(v) != 6) die("%s: use o formato RRGGBB", name);
        for (int i = 0; i < 6; i++)
            if (!isxdigit((unsigned char)v[i])) die("%s: use o formato RRGGBB", name);
        c = (uint32_t)strtoul(v, NULL, 16);
    }
    out[0] = c >> 16; out[1] = c >> 8; out[2] = c;
}

/* ------------------------------------------------------------------------ */
/* Descoberta de dispositivos                                               */
/* ------------------------------------------------------------------------ */
struct hdev {
    char dev[300];
    int num, vid, pid, iface, rw, vendor_page;
    char name[128];
    int out_bytes[256];
};

static void parse_report_descriptor(const uint8_t *d, int len, struct hdev *h)
{
    int out_bits[256] = {0};
    uint32_t page = 0, rsize = 0, rcount = 0, rid = 0;
    uint32_t stack[8][4];
    int sp = 0, depth = 0, i = 0;
    while (i < len) {
        uint8_t b = d[i];
        if (b == 0xFE) {                  /* item longo */
            if (i + 1 >= len) break;
            i += 3 + d[i + 1];
            continue;
        }
        int size = (int[]){0, 1, 2, 4}[b & 3];
        uint32_t data = 0;
        for (int k = 0; k < size && i + 1 + k < len; k++) data |= (uint32_t)d[i + 1 + k] << (8 * k);
        int typ = (b >> 2) & 3, tag = b >> 4;
        if (typ == 1) {
            if (tag == 0) page = data;
            else if (tag == 7) rsize = data;
            else if (tag == 8) rid = data & 0xFF;
            else if (tag == 9) rcount = data;
            else if (tag == 10 && sp < 8) { stack[sp][0] = page; stack[sp][1] = rsize; stack[sp][2] = rcount; stack[sp][3] = rid; sp++; }
            else if (tag == 11 && sp > 0) { sp--; page = stack[sp][0]; rsize = stack[sp][1]; rcount = stack[sp][2]; rid = stack[sp][3]; }
        } else if (typ == 0) {
            if (tag == 9) out_bits[rid] += rsize * rcount;
            else if (tag == 10) { if (depth == 0 && page >= 0xFF00) h->vendor_page = 1; depth++; }
            else if (tag == 12 && depth > 0) depth--;
        }
        i += 1 + size;
    }
    for (int r = 0; r < 256; r++) h->out_bytes[r] = (out_bits[r] + 7) / 8;
}

static int read_file(const char *path, char *buf, int max)
{
    int fd = open(path, O_RDONLY);
    if (fd < 0) return -1;
    int n = 0, r;
    while (n < max - 1 && (r = read(fd, buf + n, max - 1 - n)) > 0) n += r;
    close(fd);
    buf[n] = 0;
    return n;
}

static int cmp_dev(const void *a, const void *b)
{
    return ((const struct hdev *)a)->num - ((const struct hdev *)b)->num;
}

static int enumerate(struct hdev *out, int max)
{
    DIR *dir = opendir(SYSFS_HIDRAW);
    if (!dir) return 0;
    struct dirent *e;
    int n = 0;
    while ((e = readdir(dir)) && n < max) {
        if (strncmp(e->d_name, "hidraw", 6)) continue;
        struct hdev *h = &out[n];
        memset(h, 0, sizeof(*h));
        h->num = atoi(e->d_name + 6);
        h->iface = -1;
        snprintf(h->dev, sizeof(h->dev), "/dev/%s", e->d_name);
        char path[512], buf[4096];
        snprintf(path, sizeof(path), SYSFS_HIDRAW "/%s/device/uevent", e->d_name);
        if (read_file(path, buf, sizeof(buf)) < 0) continue;
        int bus;
        for (char *line = strtok(buf, "\n"); line; line = strtok(NULL, "\n")) {
            if (!strncmp(line, "HID_ID=", 7)) sscanf(line + 7, "%x:%x:%x", &bus, &h->vid, &h->pid);
            else if (!strncmp(line, "HID_NAME=", 9)) snprintf(h->name, sizeof(h->name), "%s", line + 9);
            else if (!strncmp(line, "HID_PHYS=", 9)) {
                char *p = NULL, *q = line;
                while ((q = strstr(q, "/input"))) { p = q; q++; }
                if (p) h->iface = atoi(p + 6);
            }
        }
        uint8_t desc[4096];
        snprintf(path, sizeof(path), SYSFS_HIDRAW "/%s/device/report_descriptor", e->d_name);
        int fd = open(path, O_RDONLY);
        if (fd >= 0) {
            int len = read(fd, desc, sizeof(desc));
            close(fd);
            if (len > 0) parse_report_descriptor(desc, len, h);
        }
        h->rw = access(h->dev, R_OK | W_OK) == 0;
        n++;
    }
    closedir(dir);
    qsort(out, n, sizeof(out[0]), cmp_dev);
    return n;
}

static int control_report_id(const struct hdev *h)
{
    if (h->out_bytes[1] >= 63) return 1;
    if (h->out_bytes[6] >= 63) return 6;
    for (int r = 1; r < 256; r++)
        if (h->out_bytes[r] >= 32) return r;
    return 0;
}

static int contains_ci(const char *hay, const char *needle)
{
    size_t n = strlen(needle);
    for (; *hay; hay++)
        if (!strncasecmp(hay, needle, n)) return 1;
    return 0;
}

static int score(const struct hdev *h)
{
    int s = 0, known = 0;
    for (int i = 0; i < N_KNOWN; i++)
        if (h->vid == KNOWN_IDS[i][0] && h->pid == KNOWN_IDS[i][1]) known = 1;
    if (known) s += 4;
    else if (h->vid == 0x2E3C || h->vid == 0x0416) s += 2;
    if (contains_ci(h->name, "K617") || contains_ci(h->name, "REDRAGON")) s += 2;
    if (gamepad_pid(h->pid) ? h->iface == 3 : (h->iface == 2 || h->iface == 3)) s += 2;
    if (control_report_id(h)) s += 2;
    if (h->vendor_page) s += 1;
    return s;
}

static struct hdev g_devs[64];

static int find_best(int n)
{
    int best = -1;
    for (int i = 0; i < n; i++)
        if (score(&g_devs[i]) >= 6 && (best < 0 || score(&g_devs[i]) > score(&g_devs[best]))) best = i;
    return best;
}

static struct hdev pick_device(void)
{
    const char *path = opt("--device");
    int n = enumerate(g_devs, 64);
    if (path) {
        for (int i = 0; i < n; i++)
            if (!strcmp(g_devs[i].dev, path)) return g_devs[i];
        struct stat st;
        if (stat(path, &st) == 0) {          /* caminho fora do sysfs: usa padrões */
            struct hdev h;
            memset(&h, 0, sizeof(h));
            snprintf(h.dev, sizeof(h.dev), "%s", path);
            h.out_bytes[1] = 63;
            return h;
        }
        die("%s não encontrado.", path);
    }
    int best = find_best(n);
    if (best < 0) die("Teclado não encontrado automaticamente. Rode \"k617ctl list\" e use --device /dev/hidrawN.");
    return g_devs[best];
}

/* ------------------------------------------------------------------------ */
/* E/S                                                                      */
/* ------------------------------------------------------------------------ */
static double g_timeout = 0.6;
static int g_quiet = 0;
static int g_expect_sub = -1;   /* -1 = qualquer; senão exige byte 6 igual */

static int open_dev(const struct hdev *h)
{
    int fd = open(h->dev, O_RDWR | O_NONBLOCK);
    if (fd < 0) {
        if (errno == EACCES || errno == EPERM)
            die("Sem permissão em %s. Instale a regra udev (veja \"k617ctl udev\") ou, só para teste, rode com sudo.", h->dev);
        die("Não consegui abrir %s: %s", h->dev, strerror(errno));
    }
    return fd;
}

static int wait_readable(int fd, double secs)
{
    if (secs < 0) secs = 0;
    fd_set rf;
    FD_ZERO(&rf);
    FD_SET(fd, &rf);
    struct timeval tv = {(time_t)secs, (suseconds_t)((secs - (time_t)secs) * 1e6)};
    return select(fd + 1, &rf, NULL, NULL, &tv) > 0;
}

/* envia e mostra respostas; devolve a última resposta do mesmo comando em reply */
static int transact(int fd, const uint8_t *pkt, uint8_t *reply, int *reply_len)
{
    uint8_t buf[256];
    while (wait_readable(fd, 0) && read(fd, buf, sizeof(buf)) > 0) {}
    if (write(fd, pkt, PACKET_LEN) != PACKET_LEN) die("Falha ao enviar: %s", strerror(errno));
    int got = 0;
    double end = now() + g_timeout;
    while (wait_readable(fd, end - now())) {
        int n = read(fd, buf, sizeof(buf));
        if (n <= 0) continue;
        got++;
        if (!g_quiet) show_packet("Resposta", buf, n);
        if (n > 6 && buf[1] == pkt[1] && (g_expect_sub < 0 || buf[6] == g_expect_sub)) {
            if (reply) { memcpy(reply, buf, n); *reply_len = n; }
            break;
        }
    }
    if (!got && !g_quiet) printf("(sem resposta dentro do tempo limite)\n");
    return got;
}

static void new_packet(uint8_t *p, int cmd)
{
    memset(p, 0, PACKET_LEN);
    p[0] = 1;
    p[1] = cmd;
}

static int do_query(uint8_t *p, const char *label, uint8_t *reply, int *reply_len)
{
    struct hdev h = pick_device();
    int fd = open_dev(&h);
    int rid = control_report_id(&h);
    p[0] = rid ? rid : 1;
    if (!g_quiet) show_packet(label, p, PACKET_LEN);
    int r = transact(fd, p, reply, reply_len);
    close(fd);
    return r;
}

static void send_or_simulate(uint8_t *p, const char *label)
{
    if (!flag("--send")) {
        show_packet(label, p, PACKET_LEN);
        printf("\nModo simulação: nada foi enviado. Repita com --send para aplicar.\n");
        return;
    }
    do_query(p, label, NULL, NULL);
}

/* ------------------------------------------------------------------------ */
/* Comandos                                                                 */
/* ------------------------------------------------------------------------ */
static void cmd_list(void)
{
    int n = enumerate(g_devs, 64);
    if (!n) { printf("Nenhum /dev/hidraw encontrado.\n"); return; }
    printf("%-13s %-9s %3s %4s %-7s %4s  %s\n", "dispositivo", "VID:PID", "if", "rid", "acesso", "nota", "nome");
    for (int i = 0; i < n; i++) {
        struct hdev *h = &g_devs[i];
        int rid = control_report_id(h);
        char ifs[16] = "-", rids[16] = "-";
        if (h->iface >= 0) snprintf(ifs, sizeof(ifs), "%d", h->iface);
        if (rid) snprintf(rids, sizeof(rids), "%d", rid);
        printf("%-13s %04x:%04x %3s %4s %-7s %4d  %s %s\n", h->dev, h->vid, h->pid, ifs, rids,
               h->rw ? "ok" : "negado", score(h), h->name, score(h) >= 6 ? "<-- provável" : "");
    }
    printf("\n\"if\" = interface USB; o software oficial usa as interfaces 2 ou 3. "
           "\"rid\" = report ID de controle detectado no descritor.\n");
}

static void cmd_udev(void)
{
    printf("# /etc/udev/rules.d/99-redragon-k617.rules\n");
    printf("# Dá acesso ao usuário logado (sem sudo) ao canal de configuração do teclado.\n");
    int best = opt("--device") ? -1 : find_best(enumerate(g_devs, 64));
    if (opt("--device") || best >= 0) {
        struct hdev h = opt("--device") ? pick_device() : g_devs[best];
        printf("SUBSYSTEM==\"hidraw\", ATTRS{idVendor}==\"%04x\", ATTRS{idProduct}==\"%04x\", TAG+=\"uaccess\"\n", h.vid, h.pid);
        if (h.vid == 0x2E3C && h.pid == 0xC365)   /* mesmo teclado em modo gamepad */
            for (int pid = 0xC366; pid <= 0xC368; pid++)
                printf("SUBSYSTEM==\"hidraw\", ATTRS{idVendor}==\"2e3c\", ATTRS{idProduct}==\"%04x\", TAG+=\"uaccess\"\n", pid);
    } else {
        for (int i = 0; i < N_KNOWN; i++)
            printf("SUBSYSTEM==\"hidraw\", ATTRS{idVendor}==\"%04x\", ATTRS{idProduct}==\"%04x\", TAG+=\"uaccess\"\n",
                   KNOWN_IDS[i][0], KNOWN_IDS[i][1]);
    }
    printf("\n# Instalar:  sudo cp 99-redragon-k617.rules /etc/udev/rules.d/ && "
           "sudo udevadm control --reload && sudo udevadm trigger\n");
}

static void cmd_keys(void)
{
    for (int row = 0; row < 6; row++)
        for (int i = 0; i < N_KEYS; i++)
            if (KEYS[i].row == row) printf("%-10s coluna %2d  linha %d\n", KEYS[i].name, KEYS[i].col, KEYS[i].row);
}

static void cmd_info(void)
{
    uint8_t p[PACKET_LEN], r[256];
    int rl = 0;
    new_packet(p, CMD_SERIAL_GET);
    do_query(p, "Consulta de número de série / identificação (0x15)", r, &rl);
    if (rl > 6 && r[1] == CMD_SERIAL_GET) {
        int n = r[5], empty = 1;
        for (int i = 6; i < 6 + n && i < rl; i++) if (r[i]) empty = 0;
        if (empty) printf("\n=> Número de série vazio (normal neste modelo).\n");
        else {
            printf("\n=> Número de série: ");
            for (int i = 6; i < 6 + n && i < rl; i++) putchar(isprint(r[i]) ? r[i] : '.');
            printf("\n");
        }
    }
}

static void cmd_handshake(char **pos, int npos)
{
    if (npos < 2 || (strcmp(pos[1], "on") && strcmp(pos[1], "off"))) die("Uso: k617ctl handshake on|off");
    uint8_t p[PACKET_LEN];
    new_packet(p, CMD_HANDSHAKE);
    p[5] = 1;
    p[6] = !strcmp(pos[1], "on");
    do_query(p, "Handshake (0x01)", NULL, NULL);
}

/* byte 17 = LEDs apagados (1) / acesos (0) — confirmado no aparelho */
struct light_cfg { int mode, bright, speed, dir, cmode, off, rgb_set, bg_set; uint8_t rgb[3], bg[3]; };

static int read_light(int fd, int rid, struct light_cfg *c)
{
    uint8_t p[PACKET_LEN], r[256];
    int rl = 0;
    new_packet(p, CMD_KB_LIGHT);
    p[0] = rid;
    p[2] = 1;
    transact(fd, p, r, &rl);
    if (rl < 18 || r[1] != CMD_KB_LIGHT) return 0;
    c->mode = r[6]; c->bright = r[7] + 1; c->speed = r[8] + 1;
    memcpy(c->rgb, r + 9, 3); memcpy(c->bg, r + 12, 3);
    c->dir = r[15]; c->cmode = r[16]; c->off = r[17];
    return 1;
}

/* lista de efeitos suportados (resposta do 0x0A), até o marcador a5 5a */
static int read_modes(int fd, int rid, int *modes, int max)
{
    uint8_t p[PACKET_LEN], r[256];
    int rl = 0, n = 0;
    new_packet(p, CMD_LIGHT_MODE_GET);
    p[0] = rid;
    transact(fd, p, r, &rl);
    if (rl < 7 || r[1] != CMD_LIGHT_MODE_GET) return 0;
    for (int i = 6; i < 6 + r[5] && i < rl && n < max; i++) {
        if (r[i] == 0xA5 && i + 1 < rl && r[i + 1] == 0x5A) break;
        modes[n++] = r[i];
    }
    return n;
}

static void write_light(int fd, int rid, const struct light_cfg *c)
{
    uint8_t p[PACKET_LEN];
    new_packet(p, CMD_KB_LIGHT);
    p[0] = rid;
    p[5] = 0x0E;
    p[6] = c->mode;
    p[7] = c->bright - 1;
    p[8] = c->speed - 1;
    memcpy(p + 9, c->rgb, 3);
    memcpy(p + 12, c->bg, 3);
    p[15] = c->dir;
    p[16] = c->mode == 0 ? 0 : c->cmode;
    p[17] = c->off ? 1 : 0;
    unsigned nonce = (unsigned)(now() * 1000) & 0xFFFF;
    p[62] = nonce >> 8;
    p[63] = nonce & 0xFF;
    transact(fd, p, NULL, NULL);
}

/* Efeitos numerados de 1 a N na ordem em que o teclado os lista (resposta do 0x0A).
 * Lista confirmada no K617RGB-MP-PT; usada se a leitura falhar. */
static int g_modes[64] = {2, 1, 3, 9, 4, 0, 14, 15, 6, 7, 11, 12, 16, 8};
static int g_nmodes = 14;

static void load_modes(int fd, int rid)
{
    int m[64], n = read_modes(fd, rid, m, 64);
    if (n > 0) { memcpy(g_modes, m, sizeof(int) * n); g_nmodes = n; }
}

static int mode_pos(int code)          /* código interno -> 1..N (0 = desconhecido) */
{
    for (int i = 0; i < g_nmodes; i++)
        if (g_modes[i] == code) return i + 1;
    return 0;
}

static void print_light(const struct light_cfg *c)
{
    char ef[48];
    int pos = mode_pos(c->mode);
    if (pos) snprintf(ef, sizeof(ef), "%d de %d", pos, g_nmodes);
    else snprintf(ef, sizeof(ef), "desconhecido (código %d)", c->mode);
    printf("  LEDs: %s\n", c->off ? "APAGADOS" : "acesos");
    printf("  efeito: %s   brilho: %d/5   velocidade: %d/5\n"
           "  cor: %02x%02x%02x   cor de fundo: %02x%02x%02x   direção: %d   modo de cor: %d\n",
           ef, c->bright, c->speed,
           c->rgb[0], c->rgb[1], c->rgb[2], c->bg[0], c->bg[1], c->bg[2], c->dir, c->cmode);
}

static void cmd_light_get(void)
{
    struct hdev h = pick_device();
    int fd = open_dev(&h), rid = control_report_id(&h) ? control_report_id(&h) : 1;
    struct light_cfg c;
    if (!flag("--raw")) g_quiet = 1;
    load_modes(fd, rid);
    int ok = read_light(fd, rid, &c);
    close(fd);
    g_quiet = 0;
    printf("Efeitos disponíveis: 1 a %d\n", g_nmodes);
    if (flag("--raw")) {
        printf("Códigos internos:");
        for (int i = 0; i < g_nmodes; i++) printf(" %d=%d", i + 1, g_modes[i]);
        printf("\n");
    }
    if (ok) { printf("Configuração atual:\n"); print_light(&c); }
    else printf("Não consegui ler a configuração de luz.\n");
}

static volatile sig_atomic_t g_stop = 0;
static void on_sigint(int sig) { (void)sig; g_stop = 1; }

static void cmd_light_scan(void)
{
    double secs = int_opt("--seconds", 4, 1, 60, 0);
    struct hdev h = pick_device();
    int fd = open_dev(&h), rid = control_report_id(&h) ? control_report_id(&h) : 1;
    struct light_cfg orig, c;
    g_quiet = 1;
    load_modes(fd, rid);
    int n = g_nmodes;
    if (!read_light(fd, rid, &orig)) { close(fd); die("Não consegui ler a configuração atual; nada foi alterado."); }
    signal(SIGINT, on_sigint);
    printf("Configuração atual (será restaurada no fim):\n");
    print_light(&orig);
    printf("\nMostrando os %d efeitos, %.0f s cada. Ctrl+C interrompe e restaura.\n\n", n, secs);
    c = orig;
    c.off = 0;                /* LEDs acesos durante a varredura */
    if (c.bright < 3) c.bright = 5;
    for (int i = 0; i < n && !g_stop; i++) {
        c.mode = g_modes[i];
        printf("  efeito %2d de %d ...\n", i + 1, n);
        fflush(stdout);
        write_light(fd, rid, &c);
        double end = now() + secs;
        while (now() < end && !g_stop) usleep(100000);
    }
    write_light(fd, rid, &orig);
    struct light_cfg check;
    int ok = read_light(fd, rid, &check);
    close(fd);
    g_quiet = 0;
    printf("\nConfiguração original restaurada%s.\n",
           ok && check.mode == orig.mode && !memcmp(check.rgb, orig.rgb, 3) ? " (conferida)" : " (não consegui conferir)");
}

static int open_quiet(struct hdev *h, int *rid)
{
    int fd = open_dev(h);
    *rid = control_report_id(h) ? control_report_id(h) : 1;
    return fd;
}

static void apply_light(struct light_cfg *c, const char *what)
{
    struct hdev h = pick_device();
    int rid, fd = open_quiet(&h, &rid);
    struct light_cfg cur;
    g_quiet = !flag("--raw");
    load_modes(fd, rid);
    if (!read_light(fd, rid, &cur)) { close(fd); die("Não consegui ler a configuração atual; nada foi alterado."); }
    /* --mode é o número do efeito (1..N); campos com valor -1 mantêm o atual */
    if (c->mode > g_nmodes) { close(fd); die("O efeito vai de 1 a %d.", g_nmodes); }
    c->mode = c->mode < 0 ? cur.mode : g_modes[c->mode - 1];
    if (c->bright < 0) c->bright = cur.bright;
    if (c->speed < 0) c->speed = cur.speed;
    if (c->dir < 0) c->dir = cur.dir;
    if (c->cmode < 0) c->cmode = cur.cmode;
    if (c->off < 0) c->off = cur.off;
    if (!c->rgb_set) memcpy(c->rgb, cur.rgb, 3);
    if (!c->bg_set) memcpy(c->bg, cur.bg, 3);
    if (flag("--dry-run")) {
        printf("Simulação (nada enviado). Seria gravado:\n");
        print_light(c);
        close(fd);
        return;
    }
    write_light(fd, rid, c);
    usleep(150000);
    struct light_cfg now_cfg;
    int ok = read_light(fd, rid, &now_cfg);
    close(fd);
    g_quiet = 0;
    printf("%s\n", what);
    if (ok) print_light(&now_cfg);
}

static void light_from_options(struct light_cfg *c)
{
    c->mode = opt("--mode") ? (int)int_opt("--mode", 1, 1, 64, 0) : -1;
    c->bright = opt("--brightness") ? (int)int_opt("--brightness", 5, 1, 5, 0) : -1;
    c->speed = opt("--speed") ? (int)int_opt("--speed", 3, 1, 5, 0) : -1;
    c->dir = opt("--direction") ? (int)int_opt("--direction", 0, 0, 255, 0) : -1;
    c->cmode = opt("--color-mode") ? (int)int_opt("--color-mode", 0, 0, 255, 0) : -1;
    c->rgb_set = opt("--color") != NULL;
    c->bg_set = opt("--bg") != NULL;
    if (c->rgb_set) rgb_opt("--color", c->rgb, 0);
    if (c->bg_set) rgb_opt("--bg", c->bg, 0);
    c->off = flag("--off") ? 1 : 0;   /* gravar luz acende os LEDs, a menos que --off */
}

static void cmd_light(void)
{
    struct light_cfg c;
    light_from_options(&c);
    apply_light(&c, "Luz aplicada:");
}

static void cmd_light_onoff(int off)
{
    struct light_cfg c;
    light_from_options(&c);
    c.off = off;
    apply_light(&c, off ? "LEDs apagados." : "LEDs acesos.");
}


/* ---------------- Ajuste magnético (0x21) ---------------- */
#define MAG_SUB_KEY 0x05      /* lê a configuração de uma tecla: byte7 = linha, byte8 = coluna */

struct mag { int type, press, release, rtp, rtr; };
struct mag_caps { int travel, step, b9, b11; };

static int read_caps(int fd, int rid, struct mag_caps *c)
{
    uint8_t p[PACKET_LEN], r[256];
    int rl = 0;
    new_packet(p, CMD_MAGNETIC);
    p[0] = rid; p[5] = 0x18; p[6] = MAG_SUB_QUERY;
    g_expect_sub = MAG_SUB_QUERY;
    transact(fd, p, r, &rl);
    g_expect_sub = -1;
    if (rl < 12 || r[1] != CMD_MAGNETIC || r[6] != MAG_SUB_QUERY) return 0;
    c->travel = r[7] | (r[10] << 8);           /* mesmo cálculo do app oficial */
    c->step = r[8] ? r[8] : 10;
    c->b9 = r[9];
    c->b11 = r[11];
    return 1;
}

static int read_key(int fd, int rid, int row, int col, struct mag *m)
{
    uint8_t p[PACKET_LEN], r[256];
    int rl = 0;
    new_packet(p, CMD_MAGNETIC);
    p[0] = rid; p[5] = 0x18; p[6] = MAG_SUB_KEY; p[7] = row; p[8] = col;
    g_expect_sub = MAG_SUB_KEY;
    transact(fd, p, r, &rl);
    g_expect_sub = -1;
    if (rl < 16 || r[1] != CMD_MAGNETIC || r[6] != MAG_SUB_KEY) return 0;
    m->type = r[7];
    m->press = r[8] | (r[12] << 8);
    m->release = r[9] | (r[13] << 8);
    m->rtp = r[10] | (r[14] << 8);
    m->rtr = r[11] | (r[15] << 8);
    return 1;
}

/* modo = "Secondary sensitivity" (+1) e "Quick trigger" (+12), como no app oficial */
#define MAG_SPLIT 1
#define MAG_RT 12
static int mag_has_rt(int t) { return t == 12 || t == 13; }
static int mag_has_split(int t) { return t == 1 || t == 13; }

static const char *mag_label(int t, char *buf, size_t n)
{
    switch (t) {
    case 0: return "normal";
    case 1: return "separado";
    case 12: return "RT";
    case 13: return "RT+separado";
    }
    snprintf(buf, n, "modo %d", t);
    return buf;
}

static void print_mag_header(void)
{
    printf("  %-10s %-12s %11s %9s %10s %9s\n", "tecla", "modo", "acionamento", "soltura", "RT desce", "RT sobe");
}

static void print_mag(const char *name, const struct mag *m)
{
    char b[16];
    printf("  %-10s %-12s %8.2f mm %6.2f mm %7.2f mm %6.2f mm\n", name, mag_label(m->type, b, sizeof(b)),
           m->press / 100.0, m->release / 100.0, m->rtp / 100.0, m->rtr / 100.0);
}

static int onoff_opt(const char *name, int current)
{
    const char *v = opt(name);
    if (!v) return current;
    if (!strcasecmp(v, "on") || !strcmp(v, "1") || !strcasecmp(v, "sim")) return 1;
    if (!strcasecmp(v, "off") || !strcmp(v, "0") || !strcasecmp(v, "nao") || !strcasecmp(v, "não")) return 0;
    die("%s: use on ou off", name);
    return 0;
}

/* "1.5", "1,50" ou "0.3" -> centésimos de mm */
static int parse_mm(const char *name, int max)
{
    const char *v = opt(name);
    if (!v) return -1;
    char buf[32], *end;
    snprintf(buf, sizeof(buf), "%s", v);
    for (char *q = buf; *q; q++) if (*q == ',') *q = '.';
    double mm = strtod(buf, &end);
    if (*end || end == buf) die("%s: use milímetros, por exemplo 1.5", name);
    int c = (int)(mm * 100.0 + 0.5);
    if (c < 1 || c > max) die("%s precisa estar entre 0.01 e %.2f mm.", name, max / 100.0);
    return c;
}

/* teclas selecionadas por --key/--keys (ou todas com --all) */
static int selected_keys(int *idx, int max, int default_all)
{
    const char *spec = opt("--keys");
    if (!spec) spec = opt("--key");
    if (flag("--all") || (!spec && default_all)) {
        int n = 0;
        for (int row = 0; row < 6; row++)
            for (int i = 0; i < N_KEYS && n < max; i++)
                if (KEYS[i].row == row) idx[n++] = i;
        return n;
    }
    if (!spec) return 0;
    char buf[1024];
    int n = 0;
    snprintf(buf, sizeof(buf), "%s", spec);
    for (char *tok = strtok(buf, ","); tok && n < max; tok = strtok(NULL, ",")) {
        while (*tok == ' ') tok++;
        int found = -1;
        for (int i = 0; i < N_KEYS; i++)
            if (!strcasecmp(tok, KEYS[i].name)) found = i;
        if (found < 0) die("Tecla desconhecida: %s. Veja \"k617ctl keys\".", tok);
        idx[n++] = found;
    }
    return n;
}

static void cmd_trigger_get(void)
{
    struct hdev h = pick_device();
    int rid, fd = open_dev(&h);
    rid = control_report_id(&h) ? control_report_id(&h) : 1;
    g_quiet = !flag("--raw");
    struct mag_caps caps;
    if (read_caps(fd, rid, &caps))
        printf("Curso total do switch: %.2f mm   (outros campos: %d %d %d)\n",
               caps.travel / 100.0, caps.step, caps.b9, caps.b11);
    else
        printf("Não consegui ler a capacidade magnética.\n");
    int idx[N_KEYS], n = selected_keys(idx, N_KEYS, 0);
    if (!n) {
        close(fd);
        g_quiet = 0;
        printf("\nPara ver a configuração das teclas: --key W, --keys W,A,S,D ou --all\n");
        return;
    }
    printf("\n");
    print_mag_header();
    int fail = 0;
    for (int i = 0; i < n; i++) {
        struct mag m;
        if (read_key(fd, rid, KEYS[idx[i]].row, KEYS[idx[i]].col, &m)) print_mag(KEYS[idx[i]].name, &m);
        else { printf("  %-10s (sem resposta)\n", KEYS[idx[i]].name); fail++; }
    }
    close(fd);
    g_quiet = 0;
    if (fail) printf("\n%d tecla(s) sem resposta.\n", fail);
}

static void cmd_trigger(void)
{
    int idx[N_KEYS], n = selected_keys(idx, N_KEYS, 0);
    if (!n) die("Escolha as teclas: --key W, --keys W,A,S,D ou --all");
    struct hdev h = pick_device();
    int rid, fd = open_dev(&h);
    rid = control_report_id(&h) ? control_report_id(&h) : 1;
    g_quiet = !flag("--raw");

    struct mag_caps caps;
    int travel = read_caps(fd, rid, &caps) ? caps.travel : 340;
    if (travel <= 0 || travel > 1000) travel = 340;

    /* valores atuais das teclas escolhidas */
    struct mag before[N_KEYS];
    for (int i = 0; i < n; i++)
        if (!read_key(fd, rid, KEYS[idx[i]].row, KEYS[idx[i]].col, &before[i])) {
            close(fd);
            die("Não consegui ler a configuração atual de %s; nada foi alterado.", KEYS[idx[i]].name);
        }

    /* o que não for informado mantém o valor atual da primeira tecla */
    struct mag w = before[0];
    int rt = onoff_opt("--rt", mag_has_rt(w.type));
    int split = onoff_opt("--split", mag_has_split(w.type));
    w.type = (split ? MAG_SPLIT : 0) + (rt ? MAG_RT : 0);
    if (opt("--mode")) w.type = (int)int_opt("--mode", 0, 0, 255, 0);   /* avançado */

    int press = parse_mm("--press", travel), release = parse_mm("--release", travel);
    int rtp = parse_mm("--rt-press", travel), rtr = parse_mm("--rt-release", travel);
    if (!split) {
        /* sem "Secondary sensitivity" o app oficial manda o mesmo valor para descer e subir */
        if (press >= 0 && release >= 0 && press != release)
            die("Acionamento e soltura diferentes exigem --split on.");
        if (rtp >= 0 && rtr >= 0 && rtp != rtr)
            die("RT desce e RT sobe diferentes exigem --split on.");
        if (press < 0) press = release;
        if (rtp < 0) rtp = rtr;
        if (press >= 0) w.press = press;
        if (rtp >= 0) w.rtp = rtp;
        w.release = w.press;
        w.rtr = w.rtp;
    } else {
        if (press >= 0) w.press = press;
        if (release >= 0) w.release = release;
        if (rtp >= 0) w.rtp = rtp;
        if (rtr >= 0) w.rtr = rtr;
    }

    const char *why = mag_dangerous(w.type);
    if (!why && (w.type == MAG_SUB_QUERY || w.type == MAG_SUB_KEY)) why = "consulta";
    if (why && !flag("--force")) {
        close(fd);
        die("O modo %d coincide com o sub-comando \"%s\"; nada foi alterado.", w.type, why);
    }

    int differ = 0;
    for (int i = 1; i < n; i++)
        if (memcmp(&before[i], &before[0], sizeof(struct mag))) differ = 1;

    g_quiet = 0;
    printf("Atual:\n");
    print_mag_header();
    for (int i = 0; i < n; i++) print_mag(KEYS[idx[i]].name, &before[i]);
    if (differ) printf("  (as teclas têm valores diferentes; campos não informados usam os de %s)\n", KEYS[idx[0]].name);
    printf("\nNovo (para %d tecla%s):\n", n, n > 1 ? "s" : "");
    print_mag_header();
    print_mag("->", &w);

    if (!flag("--send")) {
        close(fd);
        printf("\nModo simulação: nada foi enviado. Repita com --send para gravar.\n");
        return;
    }

    uint8_t p[PACKET_LEN];
    new_packet(p, CMD_MAGNETIC);
    p[0] = rid;
    p[5] = 0x18;
    p[6] = w.type;
    for (int i = 0; i < n; i++) p[7 + KEYS[idx[i]].col] |= 1 << KEYS[idx[i]].row;
    int vals[4] = {w.press, w.release, w.rtp, w.rtr};
    for (int i = 0; i < 4; i++) { p[29 + i] = vals[i] & 0xFF; p[33 + i] = vals[i] >> 8; }
    g_quiet = !flag("--raw");
    if (!g_quiet) show_packet("Gravar (0x21)", p, PACKET_LEN);
    transact(fd, p, NULL, NULL);
    usleep(200000);

    printf("\nConferência (lido de volta do teclado):\n");
    print_mag_header();
    int ok = 0;
    for (int i = 0; i < n; i++) {
        struct mag a;
        if (read_key(fd, rid, KEYS[idx[i]].row, KEYS[idx[i]].col, &a)) {
            g_quiet = 0;
            print_mag(KEYS[idx[i]].name, &a);
            g_quiet = !flag("--raw");
            if (a.type == w.type && a.press == w.press && a.release == w.release && a.rtp == w.rtp && a.rtr == w.rtr) ok++;
        } else printf("  %-10s (sem resposta)\n", KEYS[idx[i]].name);
    }
    close(fd);
    g_quiet = 0;
    printf("\n%d de %d tecla%s com os valores novos.\n", ok, n, n > 1 ? "s" : "");
}

/* ---------------- Outros ajustes (tela Trigger / SnapTap) ---------------- */
#define MAG_SUB_POLLING 0x09   /* byte7: 0 = lê, 1 = grava byte8; valor 1/2/4/8 = 1K..8K Hz; REINICIA */
#define MAG_SUB_ANTISHAKE 0x0A /* byte7: 0 = lê, 1 = grava byte8 */
#define CMD_SNAPTAP 0x24       /* byte2: 2 = lê estado, 3 = grava estado (byte6) */

static int read_mag_setting(int fd, int rid, int sub)
{
    uint8_t p[PACKET_LEN], r[256];
    int rl = 0;
    new_packet(p, CMD_MAGNETIC);
    p[0] = rid; p[5] = 0x18; p[6] = sub; p[7] = 0;
    g_expect_sub = sub;
    transact(fd, p, r, &rl);
    g_expect_sub = -1;
    if (rl < 8 || r[1] != CMD_MAGNETIC || r[6] != sub) return -1;
    return r[7];
}

static int read_snaptap(int fd, int rid, int *k1, int *k2)
{
    uint8_t p[PACKET_LEN], r[256];
    int rl = 0;
    new_packet(p, CMD_SNAPTAP);
    p[0] = rid; p[2] = 2; p[5] = 1;
    transact(fd, p, r, &rl);
    if (rl < 12 || r[1] != CMD_SNAPTAP) return -1;
    *k1 = r[10]; *k2 = r[11];
    return r[6];
}

/* nome da tecla a partir do código HID (só as letras e números mais comuns) */
static const char *hid_name(int code, char *buf, size_t n)
{
    if (code >= 4 && code <= 29) { snprintf(buf, n, "%c", 'A' + code - 4); return buf; }
    if (code >= 30 && code <= 38) { snprintf(buf, n, "%c", '1' + code - 30); return buf; }
    if (code == 39) return "0";
    if (code == 44) return "SPACE";
    if (code >= 224 && code <= 231) {
        static const char *mods[] = {"LCTRL", "LSHIFT", "LALT", "LWIN", "RCTRL", "RSHIFT", "RALT", "RWIN"};
        return mods[code - 224];
    }
    if (code == 0) return "-";
    snprintf(buf, n, "0x%02x", code);
    return buf;
}

static void cmd_settings_get(void)
{
    struct hdev h = pick_device();
    int rid, fd = open_dev(&h);
    rid = control_report_id(&h) ? control_report_id(&h) : 1;
    g_quiet = !flag("--raw");
    int rate = read_mag_setting(fd, rid, MAG_SUB_POLLING);
    int shake = read_mag_setting(fd, rid, MAG_SUB_ANTISHAKE);
    int k1 = 0, k2 = 0, st = read_snaptap(fd, rid, &k1, &k2);
    close(fd);
    g_quiet = 0;
    char b1[16], b2[16];
    if (rate == 1 || rate == 2 || rate == 4 || rate == 8) printf("Taxa de polling: %d Hz\n", rate * 1000);
    else if (rate >= 0) printf("Taxa de polling: valor %d (não reconhecido)\n", rate);
    else printf("Taxa de polling: sem resposta\n");
    if (shake >= 0) printf("Anti-shake (debounce): %d\n", shake);
    else printf("Anti-shake: não suportado por este firmware\n");
    if (st == 0) printf("SnapTap: desligado   (par guardado: %s / %s)\n", hid_name(k1, b1, sizeof(b1)), hid_name(k2, b2, sizeof(b2)));
    else if (st > 0) printf("SnapTap: estado %d   teclas do par: %s e %s\n", st, hid_name(k1, b1, sizeof(b1)), hid_name(k2, b2, sizeof(b2)));
    else printf("SnapTap: sem resposta\n");
}

static void cmd_polling(void)
{
    const char *v = opt("--hz");
    if (!v) die("Uso: k617ctl polling --hz 1000|2000|4000|8000 [--send]");
    int hz = atoi(v), code = hz / 1000;
    if (hz % 1000 || !(code == 1 || code == 2 || code == 4 || code == 8)) die("--hz aceita 1000, 2000, 4000 ou 8000.");
    struct hdev h = pick_device();
    int rid, fd = open_dev(&h);
    rid = control_report_id(&h) ? control_report_id(&h) : 1;
    g_quiet = !flag("--raw");
    int cur = read_mag_setting(fd, rid, MAG_SUB_POLLING);
    g_quiet = 0;
    if (cur > 0) printf("Taxa atual: %d Hz\n", cur * 1000);
    if (cur == code) { close(fd); printf("Já está em %d Hz; nada a fazer.\n", hz); return; }
    printf("Nova taxa: %d Hz\n", hz);
    if (!flag("--send")) {
        close(fd);
        printf("\nModo simulação: nada foi enviado. Com --send o teclado REINICIA para aplicar\n"
               "(ele some e volta em alguns segundos).\n");
        return;
    }
    uint8_t p[PACKET_LEN];
    new_packet(p, CMD_MAGNETIC);
    p[0] = rid; p[5] = 0x18; p[6] = MAG_SUB_POLLING; p[7] = 1; p[8] = code;
    g_quiet = !flag("--raw");
    if (!g_quiet) show_packet("Gravar polling (0x21 / sub 0x09)", p, PACKET_LEN);
    transact(fd, p, NULL, NULL);
    close(fd);
    g_quiet = 0;
    printf("\nEnviado. O teclado vai reiniciar; espere uns 5 segundos e confira com:\n"
           "  k617ctl settings-get\n");
}

static void cmd_raw(char **pos, int npos)
{
    if (npos < 2) die("Uso: k617ctl raw <comando> [bytes...]  (em hex)");
    if (npos - 1 > PACKET_LEN - 1) die("Pacote grande demais.");
    uint8_t data[PACKET_LEN];
    for (int i = 1; i < npos; i++) data[i - 1] = (uint8_t)parse_int_hex(pos[i]);
    int n = npos - 1;
    const char *why = blocked_reason(data[0]);
    if (why && !flag("--force-dangerous")) die("Comando 0x%02x bloqueado: %s.", data[0], why);
    if (data[0] == CMD_MAGNETIC && n > 5 && (why = mag_dangerous(data[5])) && !flag("--force-dangerous"))
        die("Sub-comando 0x%02x bloqueado: %s.", data[5], why);
    uint8_t p[PACKET_LEN];
    new_packet(p, data[0]);
    memcpy(p + 1, data, n);
    send_or_simulate(p, "Pacote bruto");
}

static void cmd_monitor(void)
{
    double secs = int_opt("--seconds", 15, 1, 86400, 0);
    struct hdev h = pick_device();
    int fd = open_dev(&h);
    printf("Escutando %s por %.0fs (Ctrl+C para sair)...\n", h.dev, secs);
    fflush(stdout);
    double end = now() + secs;
    uint8_t buf[256];
    while (now() < end) {
        if (!wait_readable(fd, 0.2)) continue;
        int n = read(fd, buf, sizeof(buf));
        if (n <= 0) continue;
        char ts[16];
        time_t t = time(NULL);
        strftime(ts, sizeof(ts), "%H:%M:%S", localtime(&t));
        show_packet(ts, buf, n);
    }
    close(fd);
}

#include "gui.c"

static void usage(void)
{
    printf(
        "k617ctl %s - controle nativo Linux do Redragon K617RGB-MP (experimental)\n\n"
        "Uso: k617ctl <comando> [opções]\n\n"
        "Interface gráfica:\n"
        "  gui [--tab]               abre a interface (janela de app; --tab = aba do navegador)\n"
        "  install-udev              (com sudo) permite usar o teclado sem sudo\n"
        "  install-desktop           cria o atalho \"K617 Teclado\" no menu de aplicativos\n\n"
        "Comandos (só leitura):\n"
        "  list                      lista dispositivos hidraw e marca o provável teclado\n"
        "  udev [--device D]         gera a regra udev para usar sem sudo\n"
        "  keys                      nomes de teclas aceitos por \"trigger --keys\"\n"
        "  info                      consulta identificação / número de série\n"
        "  light-get [--raw]         configuração de luz atual (efeito 1-14, brilho, cor...)\n"
        "  trigger-get [--key K | --keys K1,K2 | --all]\n"
        "                            curso do switch e configuração magnética por tecla\n"
        "  settings-get              taxa de polling, anti-shake e SnapTap\n"
        "  monitor [--seconds N]     mostra o que o teclado envia\n\n"
        "Iluminação (aplica na hora; --dry-run só simula):\n"
        "  light [--mode 1-14] [--brightness 1-5] [--speed 1-5] [--color RRGGBB]\n"
        "        [--bg RRGGBB] [--direction N] [--color-mode N]\n"
        "        muda só o que for informado e mantém o resto (acende os LEDs)\n"
        "  light-on / light-off      acende / apaga os LEDs\n"
        "  light-scan [--seconds N]  mostra os efeitos 1 a 14 e restaura o atual\n\n"
        "Avançado (simulam até receber --send):\n"
        "  trigger --key K | --keys K1,K2 | --all  [--press MM] [--release MM]\n"
        "          [--rt on|off] [--rt-press MM] [--rt-release MM] [--split on|off] [--send]\n"
        "          valores em mm (ex.: 1.5); o que não for informado mantém o atual\n"
        "          --rt = Rapid Trigger; --split = valores separados para descer e subir\n"
        "  polling --hz 1000|2000|4000|8000 [--send]   (o teclado reinicia ao aplicar)\n"
        "  handshake on|off\n"
        "  raw <comando> [bytes...] [--send]   (hex)\n\n"
        "Opções gerais:\n"
        "  --device /dev/hidrawN     escolhe o dispositivo manualmente\n"
        "  --timeout SEG             espera por resposta (padrão 0.6)\n\n"
        "Firmware (0x0B) e gravação de número de série (0x16) ficam bloqueados.\n"
        "Documentação e protocolo: https://github.com/artemisfoll/k617-linux\n", VERSION);
}

int main(int argc, char **argv)
{
    g_argc = argc;
    g_argv = argv;
    char *pos[PACKET_LEN + 4];
    int npos = positional(pos, PACKET_LEN + 4);
    if (npos == 0 || flag("--help") || flag("-h")) { usage(); return npos == 0 && !flag("--help") && !flag("-h"); }
    const char *t = opt("--timeout");
    if (t) {
        g_timeout = atof(t);
        if (g_timeout <= 0 || g_timeout > 60) die("--timeout entre 0 e 60 segundos.");
    }
    const char *c = pos[0];
    if (!strcmp(c, "list")) cmd_list();
    else if (!strcmp(c, "udev")) cmd_udev();
    else if (!strcmp(c, "keys")) cmd_keys();
    else if (!strcmp(c, "info")) cmd_info();
    else if (!strcmp(c, "handshake")) cmd_handshake(pos, npos);
    else if (!strcmp(c, "light-get")) cmd_light_get();
    else if (!strcmp(c, "light")) cmd_light();
    else if (!strcmp(c, "light-scan")) cmd_light_scan();
    else if (!strcmp(c, "light-on")) cmd_light_onoff(0);
    else if (!strcmp(c, "light-off")) cmd_light_onoff(1);
    else if (!strcmp(c, "trigger-get")) cmd_trigger_get();
    else if (!strcmp(c, "trigger")) cmd_trigger();
    else if (!strcmp(c, "raw")) cmd_raw(pos, npos);
    else if (!strcmp(c, "settings-get")) cmd_settings_get();
    else if (!strcmp(c, "gui")) cmd_gui();
    else if (!strcmp(c, "install-udev")) cmd_install_udev();
    else if (!strcmp(c, "install-desktop")) cmd_install_desktop();
    else if (!strcmp(c, "polling")) cmd_polling();
    else if (!strcmp(c, "monitor")) cmd_monitor();
    else if (!strcmp(c, "version")) printf("k617ctl %s\n", VERSION);
    else { usage(); die("\nComando desconhecido: %s", c); }
    return 0;
}

int parse_int_hex(const char *s)
{
    char *end;
    long v = strtol(s, &end, 16);
    if (*end || end == s || v < 0 || v > 255) die("Byte hex inválido: %s", s);
    return (int)v;
}
