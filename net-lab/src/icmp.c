#include "icmp.h"

#include "ip.h"
#include "net.h"

static icmp_echo_reply_handler_t echo_reply_handler;

void icmp_set_echo_reply_handler(icmp_echo_reply_handler_t handler) {
    echo_reply_handler = handler;
}

void icmp_echo_request(uint8_t *ip, uint16_t id, uint16_t seq) {
    const size_t payload_len = 32;
    buf_init(&txbuf, sizeof(icmp_hdr_t) + payload_len);
    icmp_hdr_t *header = (icmp_hdr_t *)txbuf.data;
    *header = (icmp_hdr_t){
        .type = ICMP_TYPE_ECHO_REQUEST,
        .id16 = swap16(id),
        .seq16 = swap16(seq),
    };
    for (size_t offset = 0; offset < payload_len; offset++)
        txbuf.data[sizeof(*header) + offset] = (uint8_t)offset;
    header->checksum16 = checksum16((uint16_t *)txbuf.data, txbuf.len);
    ip_out(&txbuf, ip, NET_PROTOCOL_ICMP);
}

/**
 * @brief 发送icmp响应
 *
 * @param req_buf 收到的icmp请求包
 * @param src_ip 源ip地址
 */
static void icmp_resp(buf_t *req_buf, uint8_t *src_ip) {
    if (buf_init(&txbuf, req_buf->len) < 0)
        return;
    memcpy(txbuf.data, req_buf->data, req_buf->len);
    icmp_hdr_t *header = (icmp_hdr_t *)txbuf.data;
    header->type = ICMP_TYPE_ECHO_REPLY;
    header->checksum16 = 0;
    header->checksum16 = checksum16((uint16_t *)txbuf.data, txbuf.len);
    ip_out(&txbuf, src_ip, NET_PROTOCOL_ICMP);
}

/**
 * @brief 处理一个收到的数据包
 *
 * @param buf 要处理的数据包
 * @param src_ip 源ip地址
 */
void icmp_in(buf_t *buf, uint8_t *src_ip) {
    if (buf->len < sizeof(icmp_hdr_t))
        return;
    const icmp_hdr_t *header = (const icmp_hdr_t *)buf->data;
    if (header->code != 0 || checksum16((uint16_t *)buf->data, buf->len) != 0)
        return;

    if (header->type == ICMP_TYPE_ECHO_REQUEST)
        icmp_resp(buf, src_ip);
    else if (header->type == ICMP_TYPE_ECHO_REPLY && echo_reply_handler)
        echo_reply_handler(src_ip, swap16(header->id16), swap16(header->seq16), buf->len);
}

/**
 * @brief 发送icmp不可达
 *
 * @param recv_buf 收到的ip数据包
 * @param src_ip 源ip地址
 * @param code icmp code，协议不可达或端口不可达
 */
void icmp_unreachable(buf_t *recv_buf, uint8_t *src_ip, icmp_code_t code) {
    if (recv_buf->len < sizeof(ip_hdr_t))
        return;
    const ip_hdr_t *original = (const ip_hdr_t *)recv_buf->data;
    size_t quote_len = original->hdr_len * IP_HDR_LEN_PER_BYTE + 8;
    if (quote_len > recv_buf->len)
        quote_len = recv_buf->len;

    buf_init(&txbuf, sizeof(icmp_hdr_t) + quote_len);
    icmp_hdr_t *header = (icmp_hdr_t *)txbuf.data;
    *header = (icmp_hdr_t){.type = ICMP_TYPE_UNREACH, .code = code};
    memcpy(txbuf.data + sizeof(*header), recv_buf->data, quote_len);
    header->checksum16 = checksum16((uint16_t *)txbuf.data, txbuf.len);
    ip_out(&txbuf, src_ip, NET_PROTOCOL_ICMP);
}

/**
 * @brief 初始化icmp协议
 *
 */
void icmp_init() {
    net_add_protocol(NET_PROTOCOL_ICMP, icmp_in);
}
