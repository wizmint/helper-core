/* platform.h for macOS, Linux and the other POSIX systems. */
#define _DEFAULT_SOURCE   /* sysconf's _SC_PHYS_PAGES on glibc */
#define _DARWIN_C_SOURCE  /* sysctlbyname with a strict -std=c11 on macOS */

#include "platform.h"

#include <dirent.h>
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
    int n = env != NULL ? atoi(env) : 0;
    return n > 0 && n < 10000 ? n : 80;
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

void platform_on_interrupt(void (*handler)(void))
{
    interrupt_handler = handler;
    struct sigaction sa;
    memset(&sa, 0, sizeof sa);
    sa.sa_handler = on_signal;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGINT, &sa, NULL);
}

void platform_write_now(const char *text, size_t n)
{
    (void)!write(STDOUT_FILENO, text, n);
}

_Noreturn void platform_quit_now(int status)
{
    _Exit(status);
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
    if (xdg == NULL || xdg[0] != '/') {   /* ~/.config may not exist yet */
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
