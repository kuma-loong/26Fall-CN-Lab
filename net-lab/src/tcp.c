#include "tcp.h"
#include "monitor.h"

#include "icmp.h"
#include "ip.h"

#include <stdbool.h>

/**
 * @brief TCP 处理程序表
 *
 */
map_t tcp_handler_table;  // dst-port -> handler
/**
 * @brief TCP 连接表
 *
 */
static map_t tcp_conn_table;  // [src_ip, src_port, dst_port] -> tcp_conn

/* =============================== TOOLS =============================== */

/**
 * @brief 根据负载大小和报文段标志位计算序列空间长度
 *
 * @param len       数据包长度
 * @param flags     TCP 报文段的标志位
 * @return size_t   序列空间长度
 */
size_t bytes_in_flight(size_t len, uint8_t flags) {
    size_t res = len;
    if (TCP_FLG_ISSET(flags, TCP_FLG_SYN))
        res += 1;
    if (TCP_FLG_ISSET(flags, TCP_FLG_FIN))
        res += 1;
    return res;
}

/**
 * @brief 生成 TCP 连接的初始随机序列号（ISN）
 *
 */
static inline uint32_t tcp_generate_initial_seq() {
    return rand() % UINT32_MAX;
}

/**
 * @brief 重置 TCP 连接
 */
void tcp_rst(tcp_conn_t *tcp_conn) {
    memset(tcp_conn, 0, sizeof(tcp_conn_t));
    tcp_conn->state = TCP_STATE_LISTEN;
}

/**
 * @brief 生成标识一个 TCP 连接的三元组键
 *
 * @param ip        源 IP 地址
 * @param src_port  源端口号
 * @param dst_port  目标端口号
 * @return tcp_key_t
 */
static inline tcp_key_t generate_tcp_key(uint8_t remote_ip[NET_IP_LEN], uint16_t remote_port, uint16_t host_port) {
    tcp_key_t key;
    memcpy(key.remote_ip, remote_ip, NET_IP_LEN);
    key.remote_port = remote_port;
    key.host_port = host_port;
    return key;
}

/**
 * @brief 根据指定的 IP 和端口信息查找或创建 TCP 连接
 *
 * @param remote_ip
 * @param remote_port
 * @param host_port
 * @param create_if_missing 若为 1，则在未找到连接时创建新的 TCP 连接；若为 0，则仅查找
 *
 * @return tcp_conn_t* 指向已存在或新创建的 TCP 连接的指针；若未找到且无需创建，则返回 NULL
 */
static inline tcp_conn_t *tcp_get_connection(uint8_t remote_ip[NET_IP_LEN], uint16_t remote_port, uint16_t host_port, uint8_t create_if_missing) {
    tcp_key_t key = generate_tcp_key(remote_ip, remote_port, host_port);
    tcp_conn_t *tcp_conn = map_get(&tcp_conn_table, &key);
    if (!tcp_conn && create_if_missing) {
        tcp_conn_t new_conn;
        tcp_rst(&new_conn);
        map_set(&tcp_conn_table, &key, &new_conn);
        tcp_conn = map_get(&tcp_conn_table, &key);
    }
    return tcp_conn;
}

/**
 * @brief 关闭一个 TCP 连接
 *
 * @param remote_ip
 * @param remote_port
 * @param host_port
 */
static inline void tcp_close_connection(uint8_t remote_ip[NET_IP_LEN], uint16_t remote_port, uint16_t host_port) {
    tcp_key_t key = generate_tcp_key(remote_ip, remote_port, host_port);
    tcp_conn_t *connection = map_get(&tcp_conn_table, &key);
    if (connection && (connection->state == TCP_STATE_ESTABLISHED || connection->state == TCP_STATE_LAST_ACK))
        monitor_event("TCP", "closed", "");
    map_delete(&tcp_conn_table, &key);
}

/* =============================== TOOLS =============================== */

/* =============================== COMMON API =============================== */

/**
 * @brief 填写 TCP 报文头并发送
 *
 * @param tcp_conn  指向当前 TCP 连接的指针，用于获取和更新序列号、确认号、窗口大小等状态信息
 * @param buf       数据缓冲区，payload 为要发送的数据
 * @param src_port  源端口号
 * @param dst_ip    目标IP地址
 * @param dst_port  目标端口号
 * @param flags     TCP 标志位
 */
void tcp_out(tcp_conn_t *tcp_conn, buf_t *buf, uint16_t src_port, uint8_t *dst_ip, uint16_t dst_port, uint8_t flags) {
    if (buf_add_header(buf, sizeof(tcp_hdr_t)) < 0)
        return;

    tcp_hdr_t *header = (tcp_hdr_t *)buf->data;
    *header = (tcp_hdr_t){
        .src_port16 = swap16(src_port),
        .dst_port16 = swap16(dst_port),
        .seq = swap32(tcp_conn->seq),
        .ack = swap32(tcp_conn->ack),
        .doff = (sizeof(*header) / 4) << 4,
        .flags = flags,
        .win = swap16(TCP_MAX_WINDOW_SIZE),
    };
    header->checksum16 = transport_checksum(NET_PROTOCOL_TCP, buf, net_if_ip, dst_ip);
    monitor_event("TCP", "tx", "");
    ip_out(buf, dst_ip, NET_PROTOCOL_TCP);
}

/**
 * @brief 处理一个收到的 TCP 数据包
 *
 * @param buf       要处理的包
 * @param src_ip    源 IP 地址
 */
void tcp_in(buf_t *buf, uint8_t *src_ip) {
    if (buf->len < sizeof(tcp_hdr_t))
        return;

    const tcp_hdr_t *header = (const tcp_hdr_t *)buf->data;
    size_t header_len = (header->doff >> 4) * 4;
    if (header_len < sizeof(*header) || header_len > buf->len ||
        transport_checksum(NET_PROTOCOL_TCP, buf, src_ip, net_if_ip) != 0) {
        monitor_event("TCP", "error", "header or checksum");
        return;
    }
    monitor_event("TCP", "rx", "");

    uint16_t remote_port = swap16(header->src_port16);
    uint16_t host_port = swap16(header->dst_port16);
    uint8_t recv_flags = header->flags;
    if (TCP_FLG_ISSET(recv_flags, TCP_FLG_RST)) {
        tcp_close_connection(src_ip, remote_port, host_port);
        return;
    }

    size_t payload_len = buf->len - header_len;
    tcp_handler_t *handler = map_get(&tcp_handler_table, &host_port);
    if (!handler) {
        if (payload_len || TCP_FLG_ISSET(recv_flags, TCP_FLG_SYN)) {
            monitor_event("TCP", "error", "port unreachable");
            ip_restore_header(buf, src_ip);
            icmp_unreachable(buf, src_ip, ICMP_CODE_PORT_UNREACH);
        }
        return;
    }

    tcp_conn_t *tcp_conn = tcp_get_connection(src_ip, remote_port, host_port,
                                             TCP_FLG_ISSET(recv_flags, TCP_FLG_SYN));
    if (!tcp_conn)
        return;

    uint32_t remote_seq = swap32(header->seq);
    uint8_t send_flags = 0;
    switch (tcp_conn->state) {
        case TCP_STATE_LISTEN:
            tcp_conn->seq = tcp_generate_initial_seq();
            tcp_conn->ack = remote_seq + 1;
            tcp_conn->state = TCP_STATE_SYN_RECEIVED;
            send_flags = TCP_FLG_SYN | TCP_FLG_ACK;
            break;

        case TCP_STATE_SYN_RECEIVED:
            if (!TCP_FLG_ISSET(recv_flags, TCP_FLG_ACK) || remote_seq != tcp_conn->ack)
                return;
            tcp_conn->state = TCP_STATE_ESTABLISHED;
            monitor_event("TCP", "opened", "");
            /* fall through */
        case TCP_STATE_ESTABLISHED:
            if (remote_seq != tcp_conn->ack) {
                buf_init(&txbuf, 0);
                tcp_out(tcp_conn, &txbuf, host_port, src_ip, remote_port, TCP_FLG_ACK);
                return;
            }
            if (TCP_FLG_ISSET(recv_flags, TCP_FLG_SYN))
                return;

            tcp_conn->ack += bytes_in_flight(payload_len, recv_flags);
            tcp_conn->not_send_empty_ack = 0;
            if (payload_len) {
                buf_remove_header(buf, header_len);
                (*handler)(tcp_conn, buf->data, buf->len, src_ip, remote_port);
                if (!tcp_conn->not_send_empty_ack)
                    send_flags = TCP_FLG_ACK;
            }
            if (TCP_FLG_ISSET(recv_flags, TCP_FLG_FIN)) {
                tcp_conn->state = TCP_STATE_LAST_ACK;
                monitor_event("TCP", "closing", "FIN");
                send_flags = TCP_FLG_FIN | TCP_FLG_ACK;
            }
            break;

        case TCP_STATE_LAST_ACK:
            if (TCP_FLG_ISSET(recv_flags, TCP_FLG_ACK) && remote_seq == tcp_conn->ack)
                tcp_close_connection(src_ip, remote_port, host_port);
            return;

        default:
            return;
    }

    if (send_flags) {
        buf_init(&txbuf, 0);
        tcp_out(tcp_conn, &txbuf, host_port, src_ip, remote_port, send_flags);
        tcp_conn->seq += bytes_in_flight(0, send_flags);
    }
}

/**
 * @brief 发送一个 TCP 包
 *
 * @param tcp_conn  指向当前 TCP 连接的指针
 * @param data      要发送的数据
 * @param len       数据长度
 * @param src_port  源端口号
 * @param dst_ip    目的ip地址
 * @param dst_port  目的端口号
 */
void tcp_send(tcp_conn_t *tcp_conn, uint8_t *data, uint16_t len, uint16_t src_port, uint8_t *dst_ip, uint16_t dst_port) {
    // 检查payload长度是否合法
    if (len > UINT16_MAX - sizeof(ip_hdr_t) - sizeof(tcp_hdr_t)) {
        printf("package is too big [max value = %d, current value = %d], please split it into small pieces in the user functions.\n", (int)(UINT16_MAX - sizeof(ip_hdr_t) - sizeof(tcp_hdr_t)), len);
        return;
    }
    if (len == 0) {
        printf("no payload to send, skipping transmission.\n");
        return;
    }

    // 发送数据包
    buf_t tx_buf;
    buf_init(&tx_buf, len);
    if (data)
        memcpy(tx_buf.data, data, len);
    tcp_out(tcp_conn, &tx_buf, src_port, dst_ip, dst_port, TCP_FLG_ACK /* 顺带 ACK */);

    // 更新序列号
    tcp_conn->seq += bytes_in_flight(len, 0);
    // 标注已 ACK
    tcp_conn->not_send_empty_ack = 1;
}

/**
 * @brief 初始化 TCP 协议
 *
 */
void tcp_init() {
    map_init(&tcp_handler_table, sizeof(uint16_t), sizeof(tcp_handler_t), 0, 0, NULL, NULL);
    map_init(&tcp_conn_table, sizeof(tcp_key_t), sizeof(tcp_conn_t), 0, 0, NULL, NULL);
    net_add_protocol(NET_PROTOCOL_TCP, tcp_in);
    // 初始化随机数种子，为生成 TCP 初始序列号提供支持
    srand(time(NULL));
}

/**
 * @brief 打开一个 TCP 端口并注册处理程序
 *
 * @param port      端口号
 * @param handler   处理程序
 * @return int      成功为0，失败为-1
 */
int tcp_open(uint16_t port, tcp_handler_t handler) {
    return map_set(&tcp_handler_table, &port, &handler);
}

static _Thread_local uint16_t close_port;
static void close_port_fn(void *key, void *value, time_t *timestamp) {
    tcp_key_t *tcp_key = key;
    if (tcp_key->host_port == close_port) {
        tcp_close_connection(tcp_key->remote_ip, tcp_key->remote_port, tcp_key->host_port);
    }
}
/**
 * @brief 关闭一个 TCP 端口
 */
void tcp_close(uint16_t port) {
    close_port = port;
    map_foreach(&tcp_conn_table, close_port_fn);
    map_delete(&tcp_handler_table, &port);
}

/* =============================== COMMON API =============================== */