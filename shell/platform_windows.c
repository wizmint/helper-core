#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include "platform.h"

#include <fcntl.h>
#include <io.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void platform_setup(void)
{
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode;
    if (out != INVALID_HANDLE_VALUE && GetConsoleMode(out, &mode))
        SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    _setmode(_fileno(stdout), _O_BINARY);
}

uint64_t platform_ram(void)
{
    MEMORYSTATUSEX status;
    status.dwLength = sizeof status;
    return GlobalMemoryStatusEx(&status) ? (uint64_t)status.ullTotalPhys : 0;
}

static bool is_console(DWORD which)
{
    DWORD mode;
    return GetConsoleMode(GetStdHandle(which), &mode) != 0;
}

bool platform_stdin_is_terminal(void)
{
    return is_console(STD_INPUT_HANDLE);
}

bool platform_stdout_is_terminal(void)
{
    return is_console(STD_OUTPUT_HANDLE);
}

int platform_columns(void)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info))
        return 80;
    int cols = info.srWindow.Right - info.srWindow.Left + 1;
    return cols > 0 ? cols : 80;
}

int platform_rows(void)
{
    CONSOLE_SCREEN_BUFFER_INFO info;
    if (!GetConsoleScreenBufferInfo(GetStdHandle(STD_OUTPUT_HANDLE), &info))
        return 24;
    int rows = info.srWindow.Bottom - info.srWindow.Top + 1;
    return rows > 0 ? rows : 24;
}

static DWORD cooked;
static bool is_raw;

static bool saved;

static void put_back(void)
{
    if (saved)
        SetConsoleMode(GetStdHandle(STD_INPUT_HANDLE), cooked);
    is_raw = false;
}

bool platform_raw(bool on)
{
    HANDLE in = GetStdHandle(STD_INPUT_HANDLE);
    if (!on) {
        if (is_raw)
            SetConsoleMode(in, cooked & ~(DWORD)ENABLE_ECHO_INPUT);
        is_raw = false;
        return true;
    }
    if (is_raw)
        return true;
    if (!saved) {
        if (!GetConsoleMode(in, &cooked))
            return false;
        saved = true;
        atexit(put_back);
    }
    DWORD raw = (cooked & ~(DWORD)(ENABLE_LINE_INPUT | ENABLE_ECHO_INPUT | ENABLE_PROCESSED_INPUT))
                | ENABLE_VIRTUAL_TERMINAL_INPUT;
    FlushConsoleInputBuffer(in);
    if (!SetConsoleMode(in, raw))
        return false;
    is_raw = true;
    return true;
}

long platform_read_input(char *buf, size_t n)
{
    DWORD got = 0;
    if (!ReadFile(GetStdHandle(STD_INPUT_HANDLE), buf, (DWORD)n, &got, NULL))
        return -1;
    return (long)got;
}

void platform_drop_typed_ahead(void)
{
    if (platform_stdin_is_terminal())
        FlushConsoleInputBuffer(GetStdHandle(STD_INPUT_HANDLE));
}

static void (*interrupt_handler)(void);

static BOOL WINAPI on_control(DWORD type)
{
    if (type != CTRL_C_EVENT)
        return FALSE;
    interrupt_handler();
    return TRUE;
}

struct platform_thread {
    HANDLE handle;
    void (*run)(void *);
    void *arg;
};

static DWORD WINAPI thread_main(LPVOID p)
{
    platform_thread *t = p;
    t->run(t->arg);
    return 0;
}

platform_thread *platform_thread_start(void (*run)(void *), void *arg)
{
    platform_thread *t = malloc(sizeof *t);
    if (t == NULL)
        return NULL;
    t->run = run;
    t->arg = arg;
    t->handle = CreateThread(NULL, 0, thread_main, t, 0, NULL);
    if (t->handle == NULL) {
        free(t);
        return NULL;
    }
    return t;
}

void platform_thread_join(platform_thread *t)
{
    if (t == NULL)
        return;
    WaitForSingleObject(t->handle, INFINITE);
    CloseHandle(t->handle);
    free(t);
}

void platform_sleep_ms(int ms)
{
    Sleep((DWORD)ms);
}

void platform_on_interrupt(void (*handler)(void))
{
    interrupt_handler = handler;
    SetConsoleCtrlHandler(on_control, TRUE);
}

struct platform_dir {
    HANDLE find;
    WIN32_FIND_DATAA data;
    bool first;
};

platform_dir *platform_dir_open(const char *path)
{
    char pattern[MAX_PATH];
    if (snprintf(pattern, sizeof pattern, "%s\\*", path) >= (int)sizeof pattern)
        return NULL;
    platform_dir *d = malloc(sizeof *d);
    if (d == NULL)
        return NULL;
    d->find = FindFirstFileA(pattern, &d->data);
    if (d->find == INVALID_HANDLE_VALUE) {
        free(d);
        return NULL;
    }
    d->first = true;
    return d;
}

const char *platform_dir_next(platform_dir *d)
{
    if (d->first)
        d->first = false;
    else if (!FindNextFileA(d->find, &d->data))
        return NULL;
    return d->data.cFileName;
}

void platform_dir_close(platform_dir *d)
{
    if (d == NULL)
        return;
    FindClose(d->find);
    free(d);
}

bool platform_settings_path(char *out, size_t n)
{
    const char *appdata = getenv("APPDATA");
    if (appdata == NULL || appdata[0] == '\0')
        return false;
    int len = snprintf(out, n, "%s\\helper", appdata);
    if (len < 0 || (size_t)len + sizeof "\\settings.json" > n)
        return false;
    (void)CreateDirectoryA(out, NULL);
    memcpy(out + len, "\\settings.json", sizeof "\\settings.json");
    return true;
}

bool platform_local_time(time_t t, struct tm *out)
{
    return localtime_s(out, &t) == 0;
}

bool platform_private_file(const char *path)
{
    (void)path;
    return true;
}
