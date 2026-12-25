#include <pthread.h>
#include <stdbool.h>
#include <stdio.h>
#include <time.h>
#include "log.h"
#include "scheduler.h"

#define TICK_SECONDS 1

typedef struct {
    const char *name;
    scheduler_job_t job;
    int interval_seconds;
    time_t next_run;   // giờ đồng hồ đơn điệu (giây)
} job_entry_t;

static job_entry_t jobs[SCHEDULER_MAX_JOBS];
static int job_count = 0;
static bool started = false;

static time_t monotonic_seconds(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static void *scheduler_thread(void *arg) {
    (void)arg;
    while (1) {
        struct timespec pause = { TICK_SECONDS, 0 };
        nanosleep(&pause, NULL);

        time_t now = monotonic_seconds();
        for (int i = 0; i < job_count; i++) {
            if (now < jobs[i].next_run) continue;
            jobs[i].job();
            // Tính lại từ lúc chạy xong để công việc chạy lâu không bị chạy dồn
            jobs[i].next_run = monotonic_seconds() + jobs[i].interval_seconds;
        }
    }
    return NULL;
}

int scheduler_register(const char *name, scheduler_job_t job, int interval_seconds) {
    if (started || name == NULL || job == NULL || interval_seconds < 1 || job_count >= SCHEDULER_MAX_JOBS) {
        return -1;
    }
    jobs[job_count].name = name;
    jobs[job_count].job = job;
    jobs[job_count].interval_seconds = interval_seconds;
    jobs[job_count].next_run = monotonic_seconds() + interval_seconds;
    job_count++;
    return 0;
}

int scheduler_start(void) {
    if (started) return -1;
    pthread_t thread;
    if (pthread_create(&thread, NULL, scheduler_thread, NULL) != 0) {
        log_info("scheduler: không tạo được luồng nền");
        return -1;
    }
    pthread_detach(thread);
    started = true;
    log_info("scheduler: đã chạy %d công việc nền", job_count);
    return 0;
}
