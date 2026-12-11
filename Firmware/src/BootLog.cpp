#include "BootLog.h"

#include "ff.h"
#include "FreeRTOS.h"
#include "task.h"

#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

extern "C" void set_printf_capture(void (*fnc)(char));

// a typical boot prints a few KB, this leaves plenty of room. It is only allocated during startup.
#define BOOT_LOG_BUFFER_SIZE 16384
// upper limit on the problem lines kept in memory after startup
#define MAX_PROBLEMS_SIZE 1024

static const char truncated_note[] = "\n... the boot log was too long and has been truncated\n";
static const char problems_heading[] = "Problems found while starting up (full log in " BOOT_LOG_FILE "):\n";
static const char more_problems_note[] = "... more, see " BOOT_LOG_FILE "\n";

// only used during startup
static char *log_buffer = nullptr;
static size_t log_length = 0;
static bool log_truncated = false;

// the ERROR, FATAL and WARNING lines, kept after startup. They are set once by boot_log_finish()
// and only read after problems_ready is set, as consoles may connect while startup is finishing.
static std::string problems;
static std::atomic_bool problems_ready(false);

// Only keep what main() and the startup thread (which becomes the command thread) print, that is where
// the config is read. The console and network threads start near the end of startup, what they print
// depends on timing (connections, DHCP), and would make the log differ from one boot to the next.
static bool printed_by_startup()
{
    if(xTaskGetSchedulerState() == taskSCHEDULER_NOT_STARTED) return true;
    // FreeRTOS truncates thread names to configMAX_TASK_NAME_LEN - 1 characters
    return strncmp(pcTaskGetName(NULL), "CommandThread", configMAX_TASK_NAME_LEN - 1) == 0;
}

// called by printf for every character it outputs, with the print mutex held, so there is only one writer
static void capture_char(char c)
{
    if(!printed_by_startup()) return;

    // keep room to add the truncated note at the end
    if(log_length < BOOT_LOG_BUFFER_SIZE - sizeof(truncated_note)) {
        log_buffer[log_length++] = c;
    } else {
        log_truncated = true;
    }
}

void boot_log_start()
{
    log_buffer = (char *)malloc(BOOT_LOG_BUFFER_SIZE);
    if(log_buffer == nullptr) {
        // not fatal, there will just not be a boot log
        printf("WARNING: no memory for the boot log\n");
        return;
    }

    set_printf_capture(capture_char);
}

static bool starts_with_nocase(const char *line, size_t len, const char *prefix)
{
    size_t n = strlen(prefix);
    if(len < n) return false;
    for (size_t i = 0; i < n; ++i) {
        if(toupper((unsigned char)line[i]) != prefix[i]) return false;
    }
    return true;
}

static bool is_problem_line(const char *line, size_t len)
{
    return starts_with_nocase(line, len, "ERROR") ||
           starts_with_nocase(line, len, "FATAL") ||
           starts_with_nocase(line, len, "WARNING");
}

// copy the problem lines out of the log, up to MAX_PROBLEMS_SIZE
static void collect_problems(const char *log, size_t len)
{
    size_t lines_size = 0;
    const char *end = log + len;
    const char *line = log;
    while(line < end) {
        const char *eol = (const char *)memchr(line, '\n', end - line);
        size_t line_len = (eol == nullptr) ? end - line : eol - line + 1;

        if(is_problem_line(line, line_len)) {
            if(problems.empty()) problems.append(problems_heading);
            lines_size += line_len;
            if(lines_size > MAX_PROBLEMS_SIZE) {
                problems.append(more_problems_note);
                break;
            }
            problems.append(line, line_len);
            if(eol == nullptr) problems.append("\n");
        }

        line += line_len;
    }
}

// returns true if the file exists and holds exactly the given data
static bool file_matches(const char *fn, const char *data, size_t len)
{
    FIL fp;
    if(f_open(&fp, fn, FA_READ) != FR_OK) return false;

    bool same = (f_size(&fp) == len);
    size_t pos = 0;
    char buf[256];
    while(same && pos < len) {
        UINT n;
        if(f_read(&fp, buf, sizeof(buf), &n) != FR_OK || n == 0 || n > len - pos) {
            same = false;
            break;
        }
        same = (memcmp(buf, data + pos, n) == 0);
        pos += n;
    }

    f_close(&fp);
    return same;
}

static bool write_file(const char *fn, const char *data, size_t len)
{
    FIL fp;
    FRESULT res = f_open(&fp, fn, FA_WRITE | FA_CREATE_ALWAYS);
    if(res != FR_OK) {
        printf("WARNING: boot log: could not create %s: %d\n", fn, res);
        return false;
    }

    UINT n = 0;
    res = f_write(&fp, data, len, &n);
    FRESULT close_res = f_close(&fp);
    if(res != FR_OK || n != len || close_res != FR_OK) {
        printf("WARNING: boot log: failed to write %s: %d, %d\n", fn, res, close_res);
        return false;
    }

    return true;
}

void boot_log_finish()
{
    if(log_buffer == nullptr) return;

    // stop capturing first, once this returns printf no longer writes to the buffer
    // (any printf from here on still goes to the uart, but not into the boot log)
    set_printf_capture(nullptr);

    if(log_truncated) {
        memcpy(log_buffer + log_length, truncated_note, sizeof(truncated_note) - 1);
        log_length += sizeof(truncated_note) - 1;
    }

    collect_problems(log_buffer, log_length);
    problems_ready = true;

    // only write when it changed, most boots print the same thing so this saves sdcard writes
    if(file_matches(BOOT_LOG_FILE, log_buffer, log_length)) {
        printf("DEBUG: boot log unchanged, %s not rewritten\n", BOOT_LOG_FILE);
    } else if(write_file(BOOT_LOG_FILE, log_buffer, log_length)) {
        printf("INFO: boot log saved to %s\n", BOOT_LOG_FILE);
    }

    free(log_buffer);
    log_buffer = nullptr;
}

const char *boot_log_problems()
{
    if(!problems_ready || problems.empty()) return nullptr;
    return problems.c_str();
}
