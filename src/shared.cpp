#include "shared.h"
#include <cstdio>
#include <cstring>
#include <string>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <fcntl.h>
#include <semaphore.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {
constexpr uint32_t MAGIC = 0x4C414233; // "LAB3"
SharedData *g_data = nullptr;
std::string g_shm_name;

#ifdef _WIN32
HANDLE g_mutex = NULL;
HANDLE g_mapping = NULL;
#else
sem_t *g_sem = SEM_FAILED;
#endif
} // namespace

bool shared_open(const char *name) {
#ifdef _WIN32
    std::string mutex_name = std::string("Local\\") + name + "_mutex";
    g_shm_name = std::string("Local\\") + name + "_shm";

    g_mutex = CreateMutexA(NULL, FALSE, mutex_name.c_str());
    if (!g_mutex) return false;

    WaitForSingleObject(g_mutex, INFINITE);

    g_mapping = CreateFileMappingA(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE,
                                   0, sizeof(SharedData), g_shm_name.c_str());
    if (!g_mapping) {
        ReleaseMutex(g_mutex);
        CloseHandle(g_mutex);
        g_mutex = NULL;
        return false;
    }

    g_data = static_cast<SharedData *>(
        MapViewOfFile(g_mapping, FILE_MAP_ALL_ACCESS, 0, 0, sizeof(SharedData)));
    if (!g_data) {
        CloseHandle(g_mapping);
        g_mapping = NULL;
        ReleaseMutex(g_mutex);
        CloseHandle(g_mutex);
        g_mutex = NULL;
        return false;
    }

    if (g_data->magic != MAGIC) {
        std::memset(g_data, 0, sizeof(*g_data));
        g_data->magic = MAGIC;
    }
    g_data->attached++;

    ReleaseMutex(g_mutex);
    return true;
#else
    std::string sem_name = std::string("/") + name + "_sem";
    g_shm_name = std::string("/") + name + "_shm";

    g_sem = sem_open(sem_name.c_str(), O_CREAT, 0600, 1);
    if (g_sem == SEM_FAILED) return false;

    sem_wait(g_sem);

    int fd = shm_open(g_shm_name.c_str(), O_CREAT | O_RDWR, 0600);
    if (fd == -1) {
        sem_post(g_sem);
        sem_close(g_sem);
        g_sem = SEM_FAILED;
        return false;
    }

    if (ftruncate(fd, sizeof(SharedData)) == -1) {
        close(fd);
        sem_post(g_sem);
        sem_close(g_sem);
        g_sem = SEM_FAILED;
        return false;
    }

    g_data = static_cast<SharedData *>(
        mmap(NULL, sizeof(SharedData), PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0));
    close(fd);

    if (g_data == MAP_FAILED) {
        g_data = nullptr;
        sem_post(g_sem);
        sem_close(g_sem);
        g_sem = SEM_FAILED;
        return false;
    }

    if (g_data->magic != MAGIC) {
        std::memset(g_data, 0, sizeof(*g_data));
        g_data->magic = MAGIC;
    }
    g_data->attached++;

    sem_post(g_sem);
    return true;
#endif
}

void shared_close() {
    if (!g_data) return;

#ifdef _WIN32
    WaitForSingleObject(g_mutex, INFINITE);
    g_data->attached--;
    ReleaseMutex(g_mutex);

    UnmapViewOfFile(g_data);
    g_data = nullptr;
    CloseHandle(g_mapping);
    g_mapping = NULL;
    CloseHandle(g_mutex);
    g_mutex = NULL;
#else
    sem_wait(g_sem);
    g_data->attached--;
    bool last = (g_data->attached <= 0);
    if (last) {
        shm_unlink(g_shm_name.c_str());
    }
    sem_post(g_sem);

    munmap(g_data, sizeof(SharedData));
    g_data = nullptr;
    sem_close(g_sem);
    g_sem = SEM_FAILED;
#endif
}

void shared_lock() {
#ifdef _WIN32
    WaitForSingleObject(g_mutex, INFINITE);
#else
    sem_wait(g_sem);
#endif
}

void shared_unlock() {
#ifdef _WIN32
    ReleaseMutex(g_mutex);
#else
    sem_post(g_sem);
#endif
}

SharedData *shared_data() {
    return g_data;
}
