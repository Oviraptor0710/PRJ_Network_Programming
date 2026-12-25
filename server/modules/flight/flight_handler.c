#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include "flight_handler.h"
#include "flight.h"

// Số trường mong đợi, tính cả tên lệnh và request id (docs/protocol.md)
enum {
    SEARCH_EXPECTED_FIELD_COUNT  = 10,   // SEARCH, id, from, to, ngày đi, ngày về, số khách, hạng, sắp xếp, hãng
    COMPARE_EXPECTED_FIELD_COUNT = 7,   // COMPARE, id, from, to, ngày đi, số khách, hạng
    SEATMAP_EXPECTED_FIELD_COUNT = 4    // SEATMAP, id, flight id, hạng
};

static const char *flight_error_text(status_t status) {
    switch (status) {
        case STATUS_INVALID_VALUE: return "Giá trị sai định dạng hoặc ngoài phạm vi";
        case STATUS_FLIGHT_NOT_FOUND: return "Không có chuyến bay này";
        case STATUS_DATABASE_BUSY: return "Cơ sở dữ liệu đang bận, thử lại sau";
        default: return "Lỗi hệ thống";
    }
}

// Rỗng nghĩa là mặc định PRICE
static bool parse_sort(const char *text, flight_sort_t *sort) {
    if (text[0] == '\0' || strcmp(text, "PRICE") == 0) *sort = FLIGHT_SORT_PRICE;
    else if (strcmp(text, "DURATION") == 0) *sort = FLIGHT_SORT_DURATION;
    else if (strcmp(text, "DEPART") == 0) *sort = FLIGHT_SORT_DEPART;
    else return false;
    return true;
}

// Gửi RES và các dòng ROW của kết quả SEARCH. Chặng về (nếu có) bắt đầu từ chỉ số outbound_count.
static void send_search_result(client_t *client, const request_t *request, const flight_info_t rows[],
                               size_t outbound_count, size_t row_count) {
    list_reply_t reply;
    list_reply_init(&reply, client, request);

    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", row_count == MAX_ROW_COUNT ? "Kết quả bị cắt còn 200 dòng" : "OK",
                             row_count_text };
    list_reply_add(&reply, header, 5);

    for (size_t i = 0; i < row_count; i++) {
        const flight_info_t *flight = &rows[i];
        char flight_id[24], depart[24], arrive[24], minutes[16], price[24], free_seats[16];
        snprintf(flight_id, sizeof(flight_id), "%lld", (long long)flight->flight_id);
        snprintf(depart, sizeof(depart), "%lld", (long long)flight->depart_at);
        snprintf(arrive, sizeof(arrive), "%lld", (long long)flight->arrive_at);
        snprintf(minutes, sizeof(minutes), "%d", flight->duration_minutes);
        snprintf(price, sizeof(price), "%lld", (long long)flight->price);
        snprintf(free_seats, sizeof(free_seats), "%d", flight->free_seats);

        const char *row[] = { "ROW", request->id, i < outbound_count ? "OUT" : "RET", flight_id, flight->airline_code,
                              flight->airline_name, flight->flight_number, flight->origin, flight->destination,
                              depart, arrive, minutes, flight->seat_class, price, free_seats, flight->status };
        list_reply_add(&reply, row, 16);
    }
    list_reply_send(&reply);
}

// SEARCH|<id>|<from>|<to>|<ngày đi>|[ngày về]|<số khách>|<hạng>|[sắp xếp]|[hãng]
void flight_handle_search(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, SEARCH_EXPECTED_FIELD_COUNT)) return;

    const char *from = fields[2], *to = fields[3], *date_out = fields[4], *date_return = fields[5];
    const char *seat_class = fields[7], *airline = fields[9];
    long long passengers;
    flight_sort_t sort;
    int64_t out_day_start, return_day_start = 0;
    bool has_return = date_return[0] != '\0';

    bool is_valid = is_code_of_length(from, 3) && is_code_of_length(to, 3) && strcmp(from, to) != 0
                 && flight_parse_date(date_out, &out_day_start)
                 && (!has_return || flight_parse_date(date_return, &return_day_start))
                 && parse_int_in_range(fields[6], 1, MAX_PASSENGERS, &passengers)
                 && is_seat_class(seat_class) && parse_sort(fields[8], &sort)
                 && (airline[0] == '\0' || is_code_of_length(airline, 2));
    if (is_valid && has_return && return_day_start < out_day_start) is_valid = false;
    // Ngày đã qua hẳn thì không có gì để tìm (protocol.md mục 6.3, mã 200)
    if (is_valid && out_day_start + 86400 <= (int64_t)time(NULL)) is_valid = false;
    if (!is_valid) {
        const char *text = (is_code_of_length(from, 3) && strcmp(from, to) == 0)
                               ? "Điểm đi và điểm đến phải khác nhau" : "Giá trị sai định dạng hoặc ngoài phạm vi";
        send_error(client, request, STATUS_INVALID_VALUE, text);
        return;
    }

    flight_info_t *rows = calloc(MAX_ROW_COUNT, sizeof(*rows));
    if (rows == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t outbound_count = 0, return_count = 0;
    status_t status = flight_search(from, to, out_day_start, (int)passengers, seat_class, sort, airline,
                                    rows, MAX_ROW_COUNT, &outbound_count);
    if (status == STATUS_OK && has_return) {
        status = flight_search(to, from, return_day_start, (int)passengers, seat_class, sort, airline,
                               rows + outbound_count, MAX_ROW_COUNT - outbound_count, &return_count);
    }
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), flight_error_text(status));
    }
    else {
        send_search_result(client, request, rows, outbound_count, outbound_count + return_count);
    }
    free(rows);
}

static void send_compare_result(client_t *client, const request_t *request, const flight_compare_row_t rows[],
                                size_t row_count) {
    list_reply_t reply;
    list_reply_init(&reply, client, request);

    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", "OK", row_count_text };
    list_reply_add(&reply, header, 5);

    for (size_t i = 0; i < row_count; i++) {
        const flight_compare_row_t *airline = &rows[i];
        char flight_count[16], min_price[24], avg_price[24], minutes[16], earliest[24];
        snprintf(flight_count, sizeof(flight_count), "%d", airline->flight_count);
        snprintf(min_price, sizeof(min_price), "%lld", (long long)airline->min_price);
        snprintf(avg_price, sizeof(avg_price), "%lld", (long long)airline->avg_price);
        snprintf(minutes, sizeof(minutes), "%d", airline->shortest_minutes);
        snprintf(earliest, sizeof(earliest), "%lld", (long long)airline->earliest_depart_at);

        const char *row[] = { "ROW", request->id, airline->airline_code, airline->airline_name, flight_count,
                              min_price, avg_price, minutes, earliest };
        list_reply_add(&reply, row, 9);
    }
    list_reply_send(&reply);
}

// COMPARE|<id>|<from>|<to>|<ngày đi>|<số khách>|<hạng>
void flight_handle_compare(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, COMPARE_EXPECTED_FIELD_COUNT)) return;

    const char *from = fields[2], *to = fields[3], *date = fields[4], *seat_class = fields[6];
    long long passengers;
    int64_t day_start;

    bool is_valid = is_code_of_length(from, 3) && is_code_of_length(to, 3) && strcmp(from, to) != 0
                 && flight_parse_date(date, &day_start)
                 && parse_int_in_range(fields[5], 1, MAX_PASSENGERS, &passengers)
                 && is_seat_class(seat_class);
    // Ngày đã qua hẳn thì không có gì để so sánh (giống SEARCH)
    if (is_valid && day_start + 86400 <= (int64_t)time(NULL)) is_valid = false;
    if (!is_valid) {
        const char *text = (is_code_of_length(from, 3) && strcmp(from, to) == 0)
                               ? "Điểm đi và điểm đến phải khác nhau" : "Giá trị sai định dạng hoặc ngoài phạm vi";
        send_error(client, request, STATUS_INVALID_VALUE, text);
        return;
    }

    flight_compare_row_t *rows = calloc(MAX_ROW_COUNT, sizeof(*rows));
    if (rows == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t row_count = 0;
    status_t status = flight_compare(from, to, day_start, (int)passengers, seat_class, rows, MAX_ROW_COUNT, &row_count);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), flight_error_text(status));
    }
    else {
        send_compare_result(client, request, rows, row_count);
    }
    free(rows);
}

// SEATMAP|<id>|<flight id>|<hạng>
void flight_handle_seatmap(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_READY, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, SEATMAP_EXPECTED_FIELD_COUNT)) return;

    long long flight_id;
    if (!parse_int_in_range(fields[2], 1, INT64_MAX, &flight_id) || !is_seat_class(fields[3])) {
        send_error(client, request, STATUS_INVALID_VALUE, flight_error_text(STATUS_INVALID_VALUE));
        return;
    }

    flight_seat_t *seats = calloc(MAX_ROW_COUNT, sizeof(*seats));
    if (seats == NULL) {
        send_error(client, request, STATUS_INTERNAL_ERROR, "Lỗi hệ thống");
        return;
    }
    size_t row_count = 0;
    status_t status = flight_seatmap(flight_id, fields[3], seats, MAX_ROW_COUNT, &row_count);
    if (status != STATUS_OK) {
        send_error(client, request, client_visible_status(status), flight_error_text(status));
        free(seats);
        return;
    }

    list_reply_t reply;
    list_reply_init(&reply, client, request);
    char row_count_text[16];
    snprintf(row_count_text, sizeof(row_count_text), "%zu", row_count);
    const char *header[] = { "RES", request->id, "101", "OK", row_count_text };
    list_reply_add(&reply, header, 5);
    for (size_t i = 0; i < row_count; i++) {
        const char *row[] = { "ROW", request->id, seats[i].seat_no, seats[i].is_free ? "FREE" : "TAKEN" };
        list_reply_add(&reply, row, 4);
    }
    list_reply_send(&reply);
    free(seats);
}
