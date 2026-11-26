#include "arp.h"
#include "monitor.h"

#include "ethernet.h"
#include "ip.h"
#include "net.h"

#include <stdio.h>
#include <string.h>
/**
 * @brief 初始的arp包
 *
 */
static const arp_pkt_t arp_init_pkt = {
    .hw_type16 = swap16(ARP_HW_ETHER),
    .pro_type16 = swap16(NET_PROTOCOL_IP),
    .hw_len = NET_MAC_LEN,
    .pro_len = NET_IP_LEN,
    .sender_ip = NET_IF_IP,
    .sender_mac = NET_IF_MAC,
    .target_mac = {0}};

/**
 * @brief arp地址转换表，<ip,mac>的容器
 *
 */
map_t arp_table;

/**
 * @brief arp buffer，<ip,buf_t>的容器
 *
 */
map_t arp_buf;

typedef struct arp_pending {
    buf_t first;
    size_t fragments_len;
} arp_pending_t;

static void arp_pending_copy(void *destination, const void *source, size_t len) {
    arp_pending_t *pending = destination;
    const buf_t *buf = source;
    buf_init(&pending->first, buf->len);
    memcpy(pending->first.data, buf->data, buf->len);
    pending->fragments_len = 0;
}

static void arp_queue_fragment(arp_pending_t *pending, const buf_t *buf) {
    if (pending->first.len < sizeof(ip_hdr_t) || buf->len < sizeof(ip_hdr_t))
        return;
    const ip_hdr_t *first = (const ip_hdr_t *)pending->first.data;
    const ip_hdr_t *next = (const ip_hdr_t *)buf->data;
    if (!(swap16(first->flags_fragment16) & IP_MORE_FRAGMENT) ||
        !(swap16(next->flags_fragment16) & (IP_MORE_FRAGMENT - 1)) ||
        first->id16 != next->id16 || first->protocol != next->protocol)
        return;

    // buf_init 将首片放在 payload 前半部，后半部用于存放同一数据报的后续分片。
    uint16_t len = (uint16_t)buf->len;
    if (pending->fragments_len + sizeof(len) + len > BUF_MAX_LEN - BUF_MAX_LEN / 2)
        return;
    uint8_t *slot = pending->first.payload + BUF_MAX_LEN / 2 + pending->fragments_len;
    memcpy(slot, &len, sizeof(len));
    memcpy(slot + sizeof(len), buf->data, len);
    pending->fragments_len += sizeof(len) + len;
}

static void arp_send_pending(arp_pending_t *pending, uint8_t *mac) {
    ethernet_out(&pending->first, mac, NET_PROTOCOL_IP);
    const uint8_t *fragments = pending->first.payload + BUF_MAX_LEN / 2;
    buf_t fragment;
    for (size_t offset = 0; offset < pending->fragments_len;) {
        uint16_t len;
        memcpy(&len, fragments + offset, sizeof(len));
        offset += sizeof(len);
        buf_init(&fragment, len);
        memcpy(fragment.data, fragments + offset, len);
        ethernet_out(&fragment, mac, NET_PROTOCOL_IP);
        offset += len;
    }
}

/**
 * @brief 打印一条arp表项
 *
 * @param ip 表项的ip地址
 * @param mac 表项的mac地址
 * @param timestamp 表项的更新时间
 */
void arp_entry_print(void *ip, void *mac, time_t *timestamp) {
    printf("%s | %s | %s\n", iptos(ip), mactos(mac), timetos(*timestamp));
}

/**
 * @brief 打印整个arp表
 *
 */
void arp_print() {
    printf("===ARP TABLE BEGIN===\n");
    map_foreach(&arp_table, arp_entry_print);
    printf("===ARP TABLE  END ===\n");
}

/**
 * @brief 发送一个arp请求
 *
 * @param target_ip 想要知道的目标的ip地址
 */
void arp_req(uint8_t *target_ip) {
    buf_init(&txbuf, sizeof(arp_pkt_t));
    arp_pkt_t *pkt = (arp_pkt_t *)txbuf.data;
    *pkt = arp_init_pkt;
    pkt->opcode16 = swap16(ARP_REQUEST);
    memcpy(pkt->target_ip, target_ip, NET_IP_LEN);
    monitor_event("ARP", "tx", "request");
    ethernet_out(&txbuf, ether_broadcast_mac, NET_PROTOCOL_ARP);
}

/**
 * @brief 发送一个arp响应
 *
 * @param target_ip 目标ip地址
 * @param target_mac 目标mac地址
 */
void arp_resp(uint8_t *target_ip, uint8_t *target_mac) {
    buf_init(&txbuf, sizeof(arp_pkt_t));
    arp_pkt_t *pkt = (arp_pkt_t *)txbuf.data;
    *pkt = arp_init_pkt;
    pkt->opcode16 = swap16(ARP_REPLY);
    memcpy(pkt->target_ip, target_ip, NET_IP_LEN);
    memcpy(pkt->target_mac, target_mac, NET_MAC_LEN);
    monitor_event("ARP", "tx", "reply");
    ethernet_out(&txbuf, target_mac, NET_PROTOCOL_ARP);
}

/**
 * @brief 处理一个收到的数据包
 *
 * @param buf 要处理的数据包
 * @param src_mac 源mac地址
 */
void arp_in(buf_t *buf, uint8_t *src_mac) {
    if (buf->len < sizeof(arp_pkt_t))
        return;

    arp_pkt_t *pkt = (arp_pkt_t *)buf->data;
    uint16_t opcode = swap16(pkt->opcode16);
    if (pkt->hw_type16 != swap16(ARP_HW_ETHER) ||
        pkt->pro_type16 != swap16(NET_PROTOCOL_IP) ||
        pkt->hw_len != NET_MAC_LEN || pkt->pro_len != NET_IP_LEN ||
        (opcode != ARP_REQUEST && opcode != ARP_REPLY))
        return;

    monitor_event("ARP", "rx", opcode == ARP_REQUEST ? "request" : "reply");
    map_set(&arp_table, pkt->sender_ip, pkt->sender_mac);
    arp_pending_t *pending = map_get(&arp_buf, pkt->sender_ip);
    if (pending) {
        arp_send_pending(pending, pkt->sender_mac);
        map_delete(&arp_buf, pkt->sender_ip);
    } else if (opcode == ARP_REQUEST &&
               !memcmp(pkt->target_ip, net_if_ip, NET_IP_LEN)) {
        arp_resp(pkt->sender_ip, pkt->sender_mac);
    }
}

/**
 * @brief 处理一个要发送的数据包
 *
 * @param buf 要处理的数据包
 * @param ip 目标ip地址
 */
void arp_out(buf_t *buf, uint8_t *ip) {
    uint8_t *mac = map_get(&arp_table, ip);
    if (mac) {
        ethernet_out(buf, mac, NET_PROTOCOL_IP);
        return;
    }

    arp_pending_t *pending = map_get(&arp_buf, ip);
    if (pending)
        arp_queue_fragment(pending, buf);
    else if (map_set(&arp_buf, ip, buf) == 0)
        arp_req(ip);
}

/**
 * @brief 初始化arp协议
 *
 */
void arp_init() {
    map_init(&arp_table, NET_IP_LEN, NET_MAC_LEN, 0, ARP_TIMEOUT_SEC, NULL, NULL);
    map_init(&arp_buf, NET_IP_LEN, sizeof(arp_pending_t), 0, ARP_MIN_INTERVAL, NULL, arp_pending_copy);
    net_add_protocol(NET_PROTOCOL_ARP, arp_in);
    arp_req(net_if_ip);
}
