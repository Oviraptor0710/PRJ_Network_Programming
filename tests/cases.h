// include guard
#ifndef TESTS_CASES_H
#define TESTS_CASES_H

#include <stdio.h>
#include <stdlib.h>

// Các test được thiết kế theo giá trị biên và đường đi (docs/unit-test-plan.md).
// Mỗi check_case là một test có mã riêng (CASE_PREFIX-01, -02...), để báo cáo của `make coverage` liệt kê được.
// File dùng header này phải #define CASE_PREFIX trước khi #include.
//
// Chạy bằng make test: chỉ in các test sai. Chạy bằng make coverage (tests/unit_report.py): ghi thêm từng test vào
// file UNIT_CASE_FILE, và ghi độ phủ của riêng từng test vào UNIT_COVERAGE_DIR/<mã test>/ để tính số đường đã đi.

static int case_count = 0;
static int case_failures = 0;

#ifdef UNIT_COVERAGE
void __gcov_dump(void);
void __gcov_reset(void);

// Ghi số đếm hiện có vào thư mục directory (NULL: nơi mặc định) rồi đếm lại từ 0
static void case_dump_coverage(const char *directory) {
    if (directory != NULL) {
        setenv("GCOV_PREFIX", directory, 1);
        setenv("GCOV_PREFIX_STRIP", "99", 1);   // bỏ hết đường dẫn gốc, chỉ giữ tên file
    }
    __gcov_dump();
    __gcov_reset();
    unsetenv("GCOV_PREFIX");
    unsetenv("GCOV_PREFIX_STRIP");
}
#endif

static void case_begin(void) {
#ifdef UNIT_COVERAGE
    case_dump_coverage(NULL);   // phần chuẩn bị trước test không được tính cho test
#endif
}

static void case_end(const char *function, const char *description, long long actual, long long expected,
                     const char *expected_text) {
    char id[32];
    snprintf(id, sizeof(id), "%s-%02d", CASE_PREFIX, ++case_count);
#ifdef UNIT_COVERAGE
    const char *root = getenv("UNIT_COVERAGE_DIR");
    if (root != NULL) {
        char directory[512];
        snprintf(directory, sizeof(directory), "%s/%s", root, id);
        case_dump_coverage(directory);
    }
#endif
    if (actual != expected) {
        printf("FAIL %s %s, %s: nhận %lld, cần %s (%lld)\n", id, function, description, actual, expected_text, expected);
        case_failures++;
    }
    const char *path = getenv("UNIT_CASE_FILE");
    FILE *file = path == NULL ? NULL : fopen(path, "a");
    if (file == NULL) return;
    fprintf(file, "%s\t%s\t%s\t%s\t%lld\t%lld\n", id, function, description, expected_text, expected, actual);
    fclose(file);
}

// function: hàm được nhắm tới (có thể là hàm static được gọi gián tiếp); call: biểu thức gọi, chỉ được tính một lần.
#define check_case(function, description, call, expected) do { \
    case_begin(); \
    long long case_actual = (long long)(call); \
    case_end(function, description, case_actual, (long long)(expected), #expected); \
} while (0)

#endif
