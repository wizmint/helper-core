#define _DEFAULT_SOURCE
#define _DARWIN_C_SOURCE

#include "platform.h"

#include <dirent.h>
#include <errno.h>
#include <pthread.h>
#include <time.h>
#include <stdio.h>
#include <sys/stat.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <unistd.h>

#if defined(__APPLE__)
#include <sys/sysctl.h>
#endif

void platform_setup(void)
{
}

uint64_t platform_ram(void)
{
#if defined(__APPLE__)
    uint64_t bytes = 0;
    size_t len = sizeof bytes;
    return sysctlbyname("hw.memsize", &bytes, &len, NULL, 0) == 0 ? bytes : 0;
#else
    long pages = sysconf(_SC_PHYS_PAGES), size = sysconf(_SC_PAGE_SIZE);
    return pages > 0 && size > 0 ? (uint64_t)pages * (uint64_t)size : 0;
#endif
}

bool platform_stdin_is_terminal(void)
{
    return isatty(STDIN_FILENO);
}

bool platform_stdout_is_terminal(void)
{
    return isatty(STDOUT_FILENO);
}

int platform_columns(void)
{
    struct winsize ws;
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0)
        return ws.ws_col;
    const char *env = getenv("COLUMNS");
    char *end = NULL;
    long n = env != NULL ? strtol(env, &end, 10) : 0;
    return env != NULL && *env != '\0' && *end == '\0' && n > 0 && n < 10000 ? (int)n : 80;
}

int platform_rows(void)
{
    struct winsize ws;
    return ioctl(STDOUT_FILENO, TIOCGWINSZ, &ws) == 0 && ws.ws_row > 0 ? ws.ws_row : 24;
}

static struct termios cooked;
static bool is_raw, saved;

static void put_back(void)
{
    if (saved)
        tcsetattr(STDIN_FILENO, TCSANOW, &cooked);
    is_raw = false;
}

bool platform_raw(bool on)
{
    if (!on) {
        if (!is_raw)
            return true;
        struct termios waiting = cooked;
        waiting.c_lflag &= ~(tcflag_t)ECHO;
        tcsetattr(STDIN_FILENO, TCSANOW, &waiting);
        is_raw = false;
        return true;
    }
    if (is_raw)
        return true;
    if (!saved) {
        if (tcgetattr(STDIN_FILENO, &cooked) != 0)
            return false;
        saved = true;
        atexit(put_back);
    }
    struct termios raw = cooked;
    raw.c_iflag &= ~(tcflag_t)(BRKINT | ICRNL | INLCR | ISTRIP | IXON);
    raw.c_lflag &= ~(tcflag_t)(ECHO | ICANON | ISIG | IEXTEN);
    raw.c_cflag |= CS8;
    raw.c_cc[VMIN] = 1;
    raw.c_cc[VTIME] = 0;
    if (tcsetattr(STDIN_FILENO, TCSAFLUSH, &raw) != 0)
        return false;
    is_raw = true;
    return true;
}

long platform_read_input(char *buf, size_t n)
{
    for (;;) {
        ssize_t got = read(STDIN_FILENO, buf, n);
        if (got >= 0)
            return (long)got;
        if (errno != EINTR)
            return -1;
    }
}

void platform_drop_typed_ahead(void)
{
    if (isatty(STDIN_FILENO))
        tcflush(STDIN_FILENO, TCIFLUSH);
}

static void (*interrupt_handler)(void);

static void on_signal(int sig)
{
    (void)sig;
    interrupt_handler();
}

struct platform_thread {
    pthread_t id;
    void (*run)(void *);
    void *arg;
};

static void *thread_main(void *p)
{
    platform_thread *t = p;
    t->run(t->arg);
    return NULL;
}

platform_thread *platform_thread_start(void (*run)(void *), void *arg)
{
    platform_thread *t = malloc(sizeof *t);
    if (t == NULL)
        return NULL;
    t->run = run;
    t->arg = arg;
    sigset_t block, was;
    sigemptyset(&block);
    sigaddset(&block, SIGINT);
    pthread_sigmask(SIG_BLOCK, &block, &was);
    int failed = pthread_create(&t->id, NULL, thread_main, t);
    pthread_sigmask(SIG_SETMASK, &was, NULL);
    if (failed) {
        free(t);
        return NULL;
    }
    return t;
}

void platform_thread_join(platform_thread *t)
{
    if (t == NULL)
        return;
    pthread_join(t->id, NULL);
    free(t);
}

void platform_sleep_ms(int ms)
{
    struct timespec ts = { ms / 1000, (long)(ms % 1000) * 1000000L };
    nanosleep(&ts, NULL);
}

void platform_on_interrupt(void (*handler)(void))
{
    interrupt_handler = handler;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
}

struct platform_dir {
    DIR *dir;
};

platform_dir *platform_dir_open(const char *path)
{
    DIR *dir = opendir(path);
    platform_dir *d = dir != NULL ? malloc(sizeof *d) : NULL;
    if (d == NULL) {
        if (dir != NULL)
            closedir(dir);
        return NULL;
    }
    d->dir = dir;
    return d;
}

const char *platform_dir_next(platform_dir *d)
{
    struct dirent *entry = readdir(d->dir);
    return entry != NULL ? entry->d_name : NULL;
}

void platform_dir_close(platform_dir *d)
{
    if (d == NULL)
        return;
    closedir(d->dir);
    free(d);
}

bool platform_settings_path(char *out, size_t n)
{
    const char *xdg = getenv("XDG_CONFIG_HOME"), *home = getenv("HOME");
    int len;
    if (xdg != NULL && xdg[0] == '/')
        len = snprintf(out, n, "%s/helper", xdg);
    else if (home != NULL && home[0] != '\0')
        len = snprintf(out, n, "%s/.config/helper", home);
    else
        return false;
    if (len < 0 || (size_t)len + sizeof "/settings.json" > n)
        return false;
    if (xdg == NULL || xdg[0] != '/') {
        out[len - (int)sizeof "/helper" + 1] = '\0';
        (void)mkdir(out, 0700);
        out[len - (int)sizeof "/helper" + 1] = '/';
    }
    (void)mkdir(out, 0700);
    memcpy(out + len, "/settings.json", sizeof "/settings.json");
    return true;
}

bool platform_local_time(time_t t, struct tm *out)
{
    return localtime_r(&t, out) != NULL;
}

bool platform_private_file(const char *path)
{
    return chmod(path, 0600) == 0;
}
