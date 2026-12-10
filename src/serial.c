/*
 * Host side of the Cat's rear RS-232 port. See serial.h for the options.
 */
#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE
#define _XOPEN_SOURCE 600
#include "serial.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <termios.h>
#include <unistd.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/select.h>
#include <sys/socket.h>

enum { S_NONE, S_STDIN, S_PTY, S_TCP };

static int mode = S_NONE;
static int in_fd = -1;          /* where host bytes come from */
static int out_fd = -1;         /* where the Cat's bytes go (-1 = stdout via stdio) */
static int pty_slave = -1;      /* kept open so the pty stays usable between clients */
static int listen_fd = -1;
static int stdin_eof;

static struct termios saved_tio;
static int tio_saved;

/* host -> Cat queue */
#define QSIZE (1 << 20)
static uint8_t q[QSIZE];
static size_t q_head, q_len;

/* the emulated line */
static int      inflight = -1;      /* byte being received, or -1 */
static uint64_t done_at;            /* cycle its stop bit ends */
static uint64_t line_free_at;       /* earliest cycle the next byte may start */
static double   delay_ms;
static double   wait_s;
static int      xonxoff = 1, xoff;

static void restore_tty(void)
{
    if (tio_saved) { tcsetattr(STDIN_FILENO, TCSANOW, &saved_tio); tio_saved = 0; }
}

static void set_nonblock(int fd)
{
    int fl = fcntl(fd, F_GETFL);
    if (fl >= 0) fcntl(fd, F_SETFL, fl | O_NONBLOCK);
}

static int open_stdin(void)
{
    in_fd = STDIN_FILENO;
    if (isatty(in_fd) && tcgetattr(in_fd, &saved_tio) == 0) {
        /* character at a time, no local echo, Return sends CR like a real
         * terminal; Ctrl+C still works */
        struct termios t = saved_tio;
        t.c_lflag &= (tcflag_t)~(ICANON | ECHO);
        t.c_iflag &= (tcflag_t)~(ICRNL | INLCR | IXON);
        t.c_cc[VMIN] = 1;
        t.c_cc[VTIME] = 0;
        tcsetattr(in_fd, TCSANOW, &t);
        tio_saved = 1;
        atexit(restore_tty);
        printf("serial: this terminal is the Cat's RS-232 port (Ctrl+C quits)\n");
    } else {
        printf("serial: sending stdin to the Cat's RS-232 port\n");
    }
    return 0;
}

static int open_pty(void)
{
    struct termios t;
    const char *name;
    int m = posix_openpt(O_RDWR | O_NOCTTY);
    if (m < 0 || grantpt(m) || unlockpt(m) || !(name = ptsname(m))) {
        perror("serial: pty");
        return -1;
    }
    /* keep our own slave fd open, set raw: no echo of the Cat's output back
     * into the Cat, and reads on the master don't fail while no client is
     * attached */
    pty_slave = open(name, O_RDWR | O_NOCTTY);
    if (pty_slave >= 0 && tcgetattr(pty_slave, &t) == 0) {
        cfmakeraw(&t);
        tcsetattr(pty_slave, TCSANOW, &t);
    }
    set_nonblock(m);
    in_fd = out_fd = m;
    printf("serial: the Cat's RS-232 port is %s\n", name);
    printf("        e.g.  screen %s 9600   or   sendfile %s 9600 file.txt 1,10\n", name, name);
    return 0;
}

static int open_tcp(int port)
{
    struct sockaddr_in a;
    int one = 1;
    listen_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (listen_fd < 0) { perror("serial: socket"); return -1; }
    setsockopt(listen_fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof one);
    memset(&a, 0, sizeof a);
    a.sin_family = AF_INET;
    a.sin_port = htons((uint16_t)port);
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);     /* this machine only */
    if (bind(listen_fd, (struct sockaddr *)&a, sizeof a) || listen(listen_fd, 1)) {
        perror("serial: tcp");
        return -1;
    }
    set_nonblock(listen_fd);
    printf("serial: the Cat's RS-232 port listens on 127.0.0.1:%d  (e.g. nc localhost %d)\n",
           port, port);
    return 0;
}

int serial_open(const char *spec)
{
    signal(SIGPIPE, SIG_IGN);           /* a client going away must not kill catemu */
    if (!strcmp(spec, "stdin")) { mode = S_STDIN; return open_stdin(); }
    if (!strcmp(spec, "pty"))   { mode = S_PTY;   return open_pty(); }
    if (!strncmp(spec, "tcp:", 4)) {
        int port = atoi(spec + 4);
        if (port <= 0 || port > 65535) {
            fprintf(stderr, "serial: bad port in '%s' (use tcp:PORT)\n", spec);
            return -1;
        }
        mode = S_TCP;
        return open_tcp(port);
    }
    fprintf(stderr, "serial: unknown --serial '%s' (use pty, tcp:PORT or stdin)\n", spec);
    return -1;
}

void serial_set_delay_ms(double ms) { delay_ms = ms > 0 ? ms : 0; }
void serial_set_xonxoff(int on)     { xonxoff = on; if (!on) xoff = 0; }
void serial_set_wait_s(double s)    { wait_s = s > 0 ? s : 0; }

void serial_queue(const uint8_t *buf, size_t n)
{
    size_t i;
    for (i = 0; i < n && q_len < QSIZE; i++) {
        q[(q_head + q_len) % QSIZE] = buf[i];
        q_len++;
    }
}
int  serial_pending(void)           { return (int)q_len + (inflight >= 0); }

void serial_close(void)
{
    restore_tty();
    if (mode == S_TCP && in_fd >= 0) close(in_fd);
    if (listen_fd >= 0) close(listen_fd);
    if (mode == S_PTY && in_fd >= 0) close(in_fd);
    if (pty_slave >= 0) close(pty_slave);
    in_fd = out_fd = listen_fd = pty_slave = -1;
    mode = S_NONE;
}

static int readable(int fd)
{
    fd_set r;
    struct timeval tv = { 0, 0 };
    FD_ZERO(&r);
    FD_SET(fd, &r);
    return select(fd + 1, &r, NULL, NULL, &tv) > 0;
}

void serial_poll(void)
{
    uint8_t buf[4096];

    if (mode == S_TCP && in_fd < 0 && listen_fd >= 0) {
        int c = accept(listen_fd, NULL, NULL);
        if (c >= 0) {
            set_nonblock(c);
            in_fd = out_fd = c;
            printf("serial: client connected\n");
            fflush(stdout);
        }
    }
    if (in_fd < 0 || stdin_eof) return;

    while (q_len < QSIZE) {
        size_t room = QSIZE - q_len, want = sizeof buf < room ? sizeof buf : room;
        ssize_t n, i;
        if (mode == S_STDIN && !readable(in_fd)) break;    /* never make stdin non-blocking */
        n = read(in_fd, buf, want);
        if (n > 0) {
            for (i = 0; i < n; i++) q[(q_head + q_len + (size_t)i) % QSIZE] = buf[i];
            q_len += (size_t)n;
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) break;
        if (n < 0 && mode == S_PTY && errno == EIO) break;  /* no client right now */
        /* end of input */
        if (mode == S_TCP) {
            close(in_fd);
            in_fd = out_fd = -1;
            xoff = 0;
            printf("serial: client disconnected\n");
            fflush(stdout);
        } else if (mode == S_STDIN) {
            stdin_eof = 1;
        }
        break;
    }
}

void serial_tx(uint8_t byte)
{
    if (xonxoff) {
        if (byte == 0x13) xoff = 1;             /* XOFF: the Cat asks the host to pause */
        else if (byte == 0x11) xoff = 0;        /* XON */
    }
    if (mode == S_PTY || mode == S_TCP) {
        if (out_fd >= 0) {
            ssize_t r = write(out_fd, &byte, 1);
            (void)r;                            /* a full or closed connection drops it */
        }
        return;
    }
    putchar(byte);                              /* no serial, or stdin: print it */
    fflush(stdout);
}

/* Is a host on the other end of the cable? */
static int host_attached(void)
{
    if (mode == S_TCP) return in_fd >= 0;
    return 1;
}

void serial_tick(duart_t *d, uint64_t now)
{
    /* the host's RTS and DTR arrive as the Cat's CTS (IP0) and DSR (IP5),
     * active low after the RS-232 receivers */
    int line = host_attached() ? 0 : 1;
    duart_set_ip(d, 0, line);
    duart_set_ip(d, 5, line);

    if (inflight >= 0 && now >= done_at) {      /* stop bit done: into the DUART */
        duart_receive(d, 0, (uint8_t)inflight);
        inflight = -1;
        line_free_at = done_at + (uint64_t)(delay_ms * d->cpu_hz / 1000.0);
    }
    if (inflight < 0 && q_len && now >= line_free_at && !xoff && duart_rx_enabled(d, 0)
        && now >= (uint64_t)(wait_s * d->cpu_hz)) {
        double cc = duart_char_cycles(d, 0, 1);
        if (cc <= 0) cc = 10 * d->cpu_hz / 9600.0;   /* baud source not modelled */
        inflight = q[q_head];
        q_head = (q_head + 1) % QSIZE;
        q_len--;
        done_at = now + (uint64_t)cc;
    }
}
