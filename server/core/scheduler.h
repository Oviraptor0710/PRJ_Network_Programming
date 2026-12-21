// include guard
#ifndef SERVER_CORE_SCHEDULER_H
#define SERVER_CORE_SCHEDULER_H

// Bộ lập lịch việc chạy nền (docs/architecture.md): một luồng riêng, mỗi giây kiểm tra các công việc đã đăng ký
// và chạy công việc nào đến hạn. Các công việc chạy lần lượt trên luồng này, nên một công việc chạy lâu sẽ làm
// các công việc khác trễ theo. Công việc dùng db_get() để có connection riêng của luồng nền.

#define SCHEDULER_MAX_JOBS 8

typedef void (*scheduler_job_t)(void);

// Đăng ký công việc chạy mỗi interval_seconds giây (lần đầu sau interval_seconds giây).
// Chỉ gọi trước scheduler_start (không có khóa). Trả 0 nếu thành công, -1 nếu tham số sai hoặc danh sách đầy.
int scheduler_register(const char *name, scheduler_job_t job, int interval_seconds);

// Tạo luồng nền (detached) và bắt đầu chạy. Gọi một lần ở main, sau db_init.
// Trả 0 nếu thành công, -1 nếu đã chạy hoặc không tạo được luồng.
int scheduler_start(void);

#endif
