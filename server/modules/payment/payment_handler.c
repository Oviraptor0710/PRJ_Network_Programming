#include <stdio.h>
#include <string.h>
#include "payment_handler.h"
#include "payment.h"
#include "booking_handler.h"

// Số trường mong đợi, tính cả tên lệnh và request id (docs/protocol.md)
enum {
    PAY_EXPECTED_FIELD_COUNT = 3    // PAY, id, order id
};

static void send_order_error(client_t *client, const request_t *request, status_t status) {
    send_error(client, request, client_visible_status(status), booking_order_error_text(status));
}

// PAY|<id>|<order id>
void payment_handle_pay(client_t *client, const request_t *request, char *fields[], size_t field_count) {
    if (!check_state(client, request, STATE_AUTHENTICATED, STATE_AUTHENTICATED)) return;
    if (!check_field_count(client, request, field_count, PAY_EXPECTED_FIELD_COUNT)) return;
    long long order_id;
    if (!parse_int_in_range(fields[2], 1, INT64_MAX, &order_id)) {
        send_order_error(client, request, STATUS_INVALID_VALUE);
        return;
    }

    // client->peer là "ip:cổng"; VNPAY chỉ cần phần ip (vnp_IpAddr)
    char client_ip[PEER_ADDRESS_SIZE];
    snprintf(client_ip, sizeof(client_ip), "%s", client->peer);
    char *port_separator = strrchr(client_ip, ':');
    if (port_separator != NULL) *port_separator = '\0';

    payment_link_t link;
    status_t status = payment_create_link(client->user_id, order_id, client_ip, &link);
    if (status != STATUS_OK) {
        send_order_error(client, request, status);
        return;
    }
    char expires_at[24];
    snprintf(expires_at, sizeof(expires_at), "%lld", (long long)link.expires_at);
    const char *extra[] = { link.url, expires_at };
    send_response(client, request, REPLY_OK, "OK", extra, 2);
}
