#include <stdio.h>
#include <string.h>
#include <time.h>
#include "flight.h"
#include "fixture.h"

#define CASE_PREFIX "FL"
#include "cases.h"

// Kiểm thử đọc ngày và quy tắc "chỉ bán chuyến còn ít nhất 3 giờ" (docs/business-rules.md mục 2).
// Chạy từ thư mục gốc của dự án: make test

#define TEST_DB "build/test_flight.db"
#define NOW 1798434000               // 12:00 28/12/2026 giờ Việt Nam
#define LEAD_SECONDS (3 * 3600)

// Thay time() của thư viện C bằng giờ cố định, để thử đúng từng giây ở mốc 3 giờ
time_t time(time_t *out) {
    if (out != NULL) *out = NOW;
    return NOW;
}

static bool is_date(const char *text) {
    int64_t day_start;
    return flight_parse_date(text, &day_start);
}

static int64_t day_start_of(const char *text) {
    int64_t day_start = -1;
    flight_parse_date(text, &day_start);
    return day_start;
}

static void test_date_format(void) {
    check_case("flight_parse_date", "ngày thường, đổi đúng ra 00:00 giờ Việt Nam", day_start_of("2026-12-28"), NOW - 12 * 3600);
    check_case("flight_parse_date", "chuỗi rỗng", is_date(""), false);
    check_case("flight_parse_date", "9 ký tự (dưới biên)", is_date("2026-12-2"), false);
    check_case("flight_parse_date", "11 ký tự (trên biên)", is_date("2026-12-280"), false);
    check_case("flight_parse_date", "sai dấu phân cách thứ nhất", is_date("2026/12-28"), false);
    check_case("flight_parse_date", "sai dấu phân cách thứ hai", is_date("2026-12/28"), false);
    check_case("flight_parse_date", "ký tự / (ngay dưới '0')", is_date("2026-12-2/"), false);
    check_case("flight_parse_date", "ký tự : (ngay trên '9')", is_date("2026-12-2:"), false);
    check_case("flight_parse_date", "ký tự đầu không phải chữ số", is_date("x026-12-28"), false);
    check_case("flight_parse_date", "ký tự giữa chuỗi không phải chữ số", is_date("2026-x2-28"), false);
}

static void test_date_range(void) {
    check_case("flight_parse_date", "tháng 00 (dưới biên dưới)", is_date("2026-00-15"), false);
    check_case("flight_parse_date", "tháng 01 (biên dưới)", is_date("2026-01-15"), true);
    check_case("flight_parse_date", "tháng 12 (biên trên)", is_date("2026-12-15"), true);
    check_case("flight_parse_date", "tháng 13 (trên biên trên)", is_date("2026-13-15"), false);
    check_case("flight_parse_date", "ngày 00 (dưới biên dưới)", is_date("2026-01-00"), false);
    check_case("flight_parse_date", "ngày 01 (biên dưới)", is_date("2026-01-01"), true);
    check_case("flight_parse_date", "ngày 31 của tháng 31 ngày (biên trên)", is_date("2026-01-31"), true);
    check_case("flight_parse_date", "ngày 32 (trên biên trên)", is_date("2026-01-32"), false);
    check_case("flight_parse_date", "ngày 30 của tháng 30 ngày (biên trên)", is_date("2026-04-30"), true);
    check_case("flight_parse_date", "ngày 31 của tháng 30 ngày", is_date("2026-04-31"), false);
    check_case("flight_parse_date", "28/02 năm thường (biên trên)", is_date("2023-02-28"), true);
    check_case("flight_parse_date", "29/02 năm thường", is_date("2023-02-29"), false);
    check_case("flight_parse_date", "29/02 năm nhuận (biên trên)", is_date("2024-02-29"), true);
    check_case("flight_parse_date", "30/02 năm nhuận", is_date("2024-02-30"), false);
    check_case("flight_parse_date", "29/02/2000 (chia hết cho 400: nhuận)", is_date("2000-02-29"), true);
    check_case("flight_parse_date", "29/02/1900 (chia hết cho 100: không nhuận)", is_date("1900-02-29"), false);
}

// Đặt lại giờ đi và trạng thái của chuyến 1 rồi hỏi còn bán được không
static status_t bookable(long seconds_from_now, const char *flight_status) {
    char sql[256];
    snprintf(sql, sizeof(sql), "UPDATE flights SET depart_at = %ld, arrive_at = %ld, status = '%s' WHERE id = 1",
             NOW + seconds_from_now, NOW + seconds_from_now + 7200, flight_status);
    run_sql(db_get(), sql);
    flight_schedule_t flight;
    return flight_get_bookable(db_get(), 1, &flight);
}

static void test_bookable(void) {
    flight_schedule_t flight;
    check_case("flight_get_bookable", "không có chuyến", flight_get_bookable(db_get(), 999, &flight), STATUS_FLIGHT_NOT_FOUND);
    check_case("flight_get_bookable", "còn 3 giờ thiếu 1 giây (dưới biên)", bookable(LEAD_SECONDS - 1, "SCHEDULED"), STATUS_FLIGHT_NOT_BOOKABLE);
    check_case("flight_get_bookable", "còn đúng 3 giờ (biên)", bookable(LEAD_SECONDS, "SCHEDULED"), STATUS_OK);
    check_case("flight_get_bookable", "còn 3 giờ 1 giây (trên biên)", bookable(LEAD_SECONDS + 1, "SCHEDULED"), STATUS_OK);
    check_case("flight_get_bookable", "chuyến DELAYED vẫn bán", bookable(86400, "DELAYED"), STATUS_OK);
    check_case("flight_get_bookable", "chuyến RESCHEDULED", bookable(86400, "RESCHEDULED"), STATUS_FLIGHT_NOT_BOOKABLE);
    check_case("flight_get_bookable", "chuyến CANCELLED", bookable(86400, "CANCELLED"), STATUS_FLIGHT_NOT_BOOKABLE);
    check_case("flight_get_bookable", "chuyến DEPARTED", bookable(86400, "DEPARTED"), STATUS_FLIGHT_NOT_BOOKABLE);
}

int main(void) {
    fixture_create(TEST_DB);
    if (db_init(TEST_DB) != 0) return 1;
    test_date_format();
    test_date_range();
    test_bookable();
    if (case_failures > 0) return 1;
    printf("test_flight: OK\n");
    return 0;
}
