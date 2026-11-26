#include "ip.h"
#include "monitor.h"

#include "arp.h"
#include "ethernet.h"
#include "icmp.h"
#include "net.h"

/**
 * @brief 处理一个收到的数据包
 *
 * @param buf 要处理的数据包
 * @param src_mac 源mac地址
 */
void ip_in(buf_t *buf, uint8_t *src_mac) {
    if (buf->len < sizeof(ip_hdr_t))
        return;

    ip_hdr_t *header = (ip_hdr_t *)buf->data;
    size_t header_len = header->hdr_len * IP_HDR_LEN_PER_BYTE;
    uint16_t total_len = swap16(header->total_len16);
    if (header->version != IP_VERSION_4 || header_len < sizeof(*header) ||
        total_len < header_len || total_len > buf->len ||
        memcmp(header->dst_ip, net_if_ip, NET_IP_LEN))
        return;

    if (checksum16((uint16_t *)buf->data, header_len) != 0) {
        monitor_event("IPv4", "error", "header checksum");
        return;
    }
    monitor_event("IPv4", "rx", "");

    if (swap16(header->flags_fragment16) & (IP_MORE_FRAGMENT | (IP_MORE_FRAGMENT - 1)))
        return;

    buf_remove_padding(buf, buf->len - total_len);
    buf_remove_header(buf, header_len);
    if (net_in(buf, header->protocol, header->src_ip) < 0) {
        monitor_event("IPv4", "error", "protocol unreachable");
        buf_add_header(buf, header_len);
        icmp_unreachable(buf, header->src_ip, ICMP_CODE_PROTOCOL_UNREACH);
    }
}
/**
 * @brief 处理一个要发送的ip分片
 *
 * @param buf 要发送的分片
 * @param ip 目标ip地址
 * @param protocol 上层协议
 * @param id 数据包id
 * @param offset 分片offset，必须被8整除
 * @param mf 分片mf标志，是否有下一个分片
 */
void ip_fragment_out(buf_t *buf, uint8_t *ip, net_protocol_t protocol, int id, uint16_t offset, int mf) {
    if (buf_add_header(buf, sizeof(ip_hdr_t)) < 0)
        return;

    ip_hdr_t *header = (ip_hdr_t *)buf->data;
    *header = (ip_hdr_t){
        .version = IP_VERSION_4,
        .hdr_len = sizeof(*header) / IP_HDR_LEN_PER_BYTE,
        .total_len16 = swap16((uint16_t)buf->len),
        .id16 = swap16((uint16_t)id),
        .flags_fragment16 = swap16((offset / IP_HDR_OFFSET_PER_BYTE) |
                                   (mf ? IP_MORE_FRAGMENT : 0)),
        .ttl = IP_DEFALUT_TTL,
        .protocol = protocol,
    };
    memcpy(header->src_ip, net_if_ip, NET_IP_LEN);
    memcpy(header->dst_ip, ip, NET_IP_LEN);
    header->hdr_checksum16 = checksum16((uint16_t *)buf->data, sizeof(*header));
    monitor_event("IPv4", "tx", mf || offset ? "fragment" : "");
    arp_out(buf, ip);
}

/**
 * @brief 处理一个要发送的ip数据包
 *
 * @param buf 要处理的包
 * @param ip 目标ip地址
 * @param protocol 上层协议
 */
void ip_out(buf_t *buf, uint8_t *ip, net_protocol_t protocol) {
    static uint16_t next_id;
    const size_t max_payload = ETHERNET_MAX_TRANSPORT_UNIT - sizeof(ip_hdr_t);
    const size_t fragment_size = max_payload / IP_HDR_OFFSET_PER_BYTE * IP_HDR_OFFSET_PER_BYTE;
    if (buf->len > UINT16_MAX - sizeof(ip_hdr_t))
        return;

    uint16_t id = next_id++;
    if (buf->len <= max_payload) {
        ip_fragment_out(buf, ip, protocol, id, 0, 0);
        return;
    }

    buf_t original;
    if (buf == &txbuf) {
        buf_init(&original, buf->len);
        memcpy(original.data, buf->data, buf->len);
        buf = &original;
    }

    buf_t fragment;
    for (size_t offset = 0; offset < buf->len;) {
        size_t len = buf->len - offset;
        int more = len > max_payload;
        if (more)
            len = fragment_size;
        buf_init(&fragment, len);
        memcpy(fragment.data, buf->data + offset, len);
        ip_fragment_out(&fragment, ip, protocol, id, offset, more);
        offset += len;
    }
}

/**
 * @brief 初始化ip协议
 *
 */
void ip_init() {
    net_add_protocol(NET_PROTOCOL_IP, ip_in);
}
