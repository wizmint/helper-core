/* platform.h for Windows (MSVC or MinGW). */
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
    /* The shell prints UTF-8 ("›", "…") and the terminal's escape codes: the console must expect both. Windows 10
     * and later understand the escape codes once asked; on older ones they show as text (NO_COLOR avoids that). */
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode;
    if (out != INVALID_HANDLE_VALUE && GetConsoleMode(out, &mode))
        SetConsoleMode(out, mode | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    /* "\n" as it is, not "\r\n": the same bytes as everywhere else, for logs and the tests */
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

void platform_drop_typed_ahead(void)
{
    if (platform_stdin_is_terminal())
        FlushConsoleInputBuffer(GetStdHandle(STD_INPUT_HANDLE));
}

static void (*interrupt_handler)(void);

/* Windows runs this on a thread of its own for Ctrl-C. Returning TRUE keeps the program running. */
static BOOL WINAPI on_control(DWORD type)
{
    if (type != CTRL_C_EVENT)
        return FALSE;
    interrupt_handler();
    return TRUE;
}

void platform_on_interrupt(void (*handler)(void))
{
    interrupt_handler = handler;
    SetConsoleCtrlHandler(on_control, TRUE);
}

void platform_write_now(const char *text, size_t n)
{
    DWORD written;
    WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), text, (DWORD)n, &written, NULL);
}

_Noreturn void platform_quit_now(int status)
{
    ExitProcess((UINT)status);
}

struct platform_dir {
    HANDLE find;
    WIN32_FIND_DATAA data;
    bool first;   /* data holds a name not returned yet */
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
