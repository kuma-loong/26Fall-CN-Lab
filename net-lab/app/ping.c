#include "icmp.h"
#include "net.h"

#include <inttypes.h>

#ifdef _WIN32
#include <windows.h>
#endif

enum { REQUEST_COUNT = 4, INTERVAL_MS = 1000, TIMEOUT_MS = 1500 };

typedef enum request_state { UNSENT, WAITING, REPLIED, TIMED_OUT } request_state_t;

typedef struct ping_request {
    uint64_t sent_at;
    request_state_t state;
} ping_request_t;

static ping_request_t requests[REQUEST_COUNT];
static uint8_t target_ip[NET_IP_LEN];
static uint16_t identifier;
static size_t received, completed;
static uint64_t min_rtt = UINT64_MAX, max_rtt, total_rtt;

static uint64_t monotonic_ms(void) {
#ifdef _WIN32
    return GetTickCount64();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (uint64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
#endif
}

static int parse_ip(const char *text, uint8_t *ip) {
    const char *cursor = text;
    for (size_t index = 0; index < NET_IP_LEN; index++) {
        unsigned int octet = 0;
        size_t digits = 0;
        while (*cursor >= '0' && *cursor <= '9' && digits < 3) {
            octet = octet * 10 + (*cursor++ - '0');
            digits++;
        }
        if (!digits || octet > UINT8_MAX || *cursor != (index < NET_IP_LEN - 1 ? '.' : '\0'))
            return -1;
        ip[index] = (uint8_t)octet;
        cursor++;
    }
    return 0;
}

static void on_echo_reply(const uint8_t *src_ip, uint16_t id, uint16_t seq, size_t len) {
    if (id != identifier || seq == 0 || seq > REQUEST_COUNT ||
        memcmp(target_ip, src_ip, NET_IP_LEN) != 0)
        return;
    ping_request_t *request = &requests[seq - 1];
    if (request->state != WAITING)
        return;
    uint64_t rtt = monotonic_ms() - request->sent_at;
    if (rtt >= TIMEOUT_MS)
        return;

    request->state = REPLIED;
    received++;
    completed++;
    total_rtt += rtt;
    if (rtt < min_rtt)
        min_rtt = rtt;
    if (rtt > max_rtt)
        max_rtt = rtt;
    printf("%zu bytes from %s: icmp_seq=%u time=%" PRIu64 " ms\n",
           len, iptos(target_ip), seq, rtt);
}

int main(int argc, char **argv) {
    if (argc != 2 || parse_ip(argv[1], target_ip) < 0) {
        fprintf(stderr, "Usage: %s IPv4-address\n", argv[0]);
        return 2;
    }
    if (net_init() < 0)
        return 2;

    icmp_set_echo_reply_handler(on_echo_reply);
    uint64_t next_send = monotonic_ms();
    identifier = (uint16_t)next_send;
    printf("PING %s: 32 data bytes\n", iptos(target_ip));

    size_t sent = 0;
    while (completed < REQUEST_COUNT) {
        net_poll();
        uint64_t now = monotonic_ms();
        if (sent < REQUEST_COUNT && now >= next_send) {
            requests[sent] = (ping_request_t){.sent_at = now, .state = WAITING};
            sent++;
            icmp_echo_request(target_ip, identifier, (uint16_t)sent);
            next_send = now + INTERVAL_MS;
        }
        for (size_t index = 0; index < sent; index++) {
            ping_request_t *request = &requests[index];
            if (request->state == WAITING && now - request->sent_at >= TIMEOUT_MS) {
                request->state = TIMED_OUT;
                completed++;
                printf("Request timeout: icmp_seq=%zu\n", index + 1);
            }
        }
    }
    printf("--- %s ping statistics ---\n", iptos(target_ip));
    printf("%zu packets transmitted, %zu received, %.1f%% packet loss\n",
           sent, received, 100.0 * (sent - received) / sent);
    if (received)
        printf("rtt min/avg/max = %" PRIu64 "/%.3f/%" PRIu64 " ms\n",
               min_rtt, (double)total_rtt / received, max_rtt);
    else
        puts("rtt min/avg/max = n/a (no replies)");
    return received ? 0 : 1;
}
