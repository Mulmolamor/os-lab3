#include "platform.h"
#include "proclaunch.h"
#include "shared.h"

#include <atomic>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <signal.h>
#endif

namespace {
std::atomic<bool> stop{false};
FILE *g_log = nullptr;

// Вызывается строго под shared_lock()
void log_line(FILE *log, const char *fmt, ...) {
    if (!log) return;
    char tbuf[64];
    format_now_time(tbuf, sizeof(tbuf));

    fprintf(log, "[%s] [PID %lld] ", tbuf, static_cast<long long>(my_pid()));

    va_list args;
    va_start(args, fmt);
    vfprintf(log, fmt, args);
    va_end(args);

    fprintf(log, "\n");
    fflush(log);
}

#ifdef _WIN32
BOOL WINAPI console_ctrl_handler(DWORD ctrl_type) {
    if (ctrl_type == CTRL_C_EVENT || ctrl_type == CTRL_CLOSE_EVENT ||
        ctrl_type == CTRL_BREAK_EVENT) {
        stop = true;
        CloseHandle(GetStdHandle(STD_INPUT_HANDLE));
        for (int i = 0; i < 50 && shared_data() != nullptr; ++i) {
            Sleep(100);
        }
        return TRUE;
    }
    return FALSE;
}
#else
void on_sigint(int) {
    stop = true;
}
#endif

void run_copy(int copy_num) {
    shared_lock();
    log_line(g_log, "start (copy %d)", copy_num);
    if (copy_num == 1) {
        shared_data()->counter += 10;
    } else if (copy_num == 2) {
        shared_data()->counter *= 2;
    }
    shared_unlock();

    if (copy_num == 2) {
        sleep_ms(2000);
        shared_lock();
        shared_data()->counter /= 2;
        log_line(g_log, "exit (copy 2)");
        shared_unlock();
    } else {
        shared_lock();
        log_line(g_log, "exit (copy 1)");
        shared_unlock();
    }
}

void timer_thread_func() {
    pl_process child[2]{};
    int running[2] = {0, 0};
    std::string self = self_path();

    int64_t next_tick = mono_ms() + 300;
    int64_t next_1s = mono_ms() + 1000;
    int64_t next_3s = mono_ms() + 3000;
    bool is_leader = false;

    while (!stop) {
        int64_t left = next_tick - mono_ms();
        if (left > 0) {
            sleep_ms(left);
            continue;
        }
        next_tick += 300;

        for (int i = 0; i < 2; ++i) {
            int code = 0;
            if (running[i] && pl_poll(&child[i], &code) != 0) {
                running[i] = 0;
            }
        }

        shared_lock();
        SharedData *d = shared_data();
        d->counter += 1;
        int64_t now = mono_ms();
        int64_t pid = my_pid();

        if (d->leader_pid == pid) {
            d->leader_beat = now;
        } else if (d->leader_pid == 0 || now - d->leader_beat > 1000) {
            d->leader_pid = pid;
            d->leader_beat = now;
            log_line(g_log, "became the leader");
        }
        is_leader = (d->leader_pid == pid);
        shared_unlock();

        int64_t cur = mono_ms();

        if (cur >= next_1s) {
            next_1s += 1000;
            if (is_leader) {
                shared_lock();
                log_line(g_log, "counter = %lld", static_cast<long long>(shared_data()->counter));
                shared_unlock();
            }
        }

        if (cur >= next_3s) {
            next_3s += 3000;
            if (is_leader) {
                for (int i = 0; i < 2; ++i) {
                    int code = 0;
                    if (running[i] && pl_poll(&child[i], &code) == 0) {
                        shared_lock();
                        log_line(g_log, "copy %d (pid %lld) is still running, not started",
                                 i + 1, static_cast<long long>(child[i].pid));
                        shared_unlock();
                        continue;
                    }
                    const char *args[] = {self.c_str(), i == 0 ? "--copy1" : "--copy2", nullptr};
                    running[i] = (pl_start(args, &child[i]) == 0);
                }
            }
        }
    }

    shared_lock();
    SharedData *d = shared_data();
    if (d->leader_pid == my_pid()) {
        d->leader_pid = 0;
    }
    shared_unlock();

    for (int i = 0; i < 2; ++i) {
        if (running[i]) {
            int code = 0;
            pl_wait(&child[i], &code);
            running[i] = 0;
        }
    }
}

} // namespace

int main(int argc, char *argv[]) {
    if (!shared_open("lab3")) {
        fprintf(stderr, "Failed to open shared memory\n");
        return 1;
    }

    g_log = fopen("lab3.log", "a");
    if (!g_log) {
        fprintf(stderr, "Failed to open lab3.log\n");
        shared_close();
        return 1;
    }

    if (argc > 1) {
        if (std::strcmp(argv[1], "--copy1") == 0) {
            run_copy(1);
            fclose(g_log);
            shared_close();
            return 0;
        }
        if (std::strcmp(argv[1], "--copy2") == 0) {
            run_copy(2);
            fclose(g_log);
            shared_close();
            return 0;
        }
    }

    shared_lock();
    log_line(g_log, "started");
    shared_unlock();

#ifdef _WIN32
    SetConsoleCtrlHandler(console_ctrl_handler, TRUE);
    std::thread timer(timer_thread_func);
#else
    sigset_t set, old;
    sigemptyset(&set);
    sigaddset(&set, SIGINT);
    pthread_sigmask(SIG_BLOCK, &set, &old);

    std::thread timer(timer_thread_func);

    pthread_sigmask(SIG_SETMASK, &old, NULL);
    struct sigaction sa{};
    sa.sa_handler = on_sigint;
    sigaction(SIGINT, &sa, NULL);
#endif

    printf("Commands: <number> to set counter, 'q' or Ctrl+C to exit.\n");
    char line[128];
    while (!stop && fgets(line, sizeof(line), stdin) != nullptr) {
        if (line[0] == 'q' || line[0] == 'Q') {
            stop = true;
            break;
        }
        char *endptr = nullptr;
        long long val = std::strtoll(line, &endptr, 10);
        if (endptr != line) {
            shared_lock();
            shared_data()->counter = val;
            log_line(g_log, "user set counter = %lld", val);
            shared_unlock();
        }
    }

    stop = true;
    if (timer.joinable()) {
        timer.join();
    }

    shared_lock();
    log_line(g_log, "exit");
    shared_unlock();

    fclose(g_log);
    shared_close();
    return 0;
}
