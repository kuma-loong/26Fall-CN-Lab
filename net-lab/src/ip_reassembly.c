#include "ip_reassembly.h"

enum {
    REASSEMBLY_SLOTS = 8,
    REASSEMBLY_TIMEOUT = 5,
    MAX_HEADER_SIZE = 60,
    MAX_REASSEMBLED_DATA = UINT16_MAX - sizeof(ip_hdr_t),
};

typedef struct fragment_key {
    uint8_t src_ip[NET_IP_LEN];
    uint8_t dst_ip[NET_IP_LEN];
    uint16_t id;
    uint8_t protocol;
} fragment_key_t;

typedef struct reassembly_entry {
    fragment_key_t key;
    time_t expires_at;
    size_t header_len;
    size_t covered_bytes;
    size_t highest_end;
    size_t last_end;
    uint8_t first_header[MAX_HEADER_SIZE];
    uint8_t payload[MAX_REASSEMBLED_DATA];
    uint8_t covered[(MAX_REASSEMBLED_DATA + 7) / 8];
} reassembly_entry_t;

static reassembly_entry_t entries[REASSEMBLY_SLOTS];
static buf_t reassembled;

void ip_reassembly_reset(void) {
    memset(entries, 0, sizeof(entries));
}

static void expire_entries(time_t now) {
    for (size_t index = 0; index < REASSEMBLY_SLOTS; index++) {
        reassembly_entry_t *entry = &entries[index];
        if (entry->expires_at && now >= entry->expires_at)
            entry->expires_at = 0;
    }
}

void ip_reassembly_poll(void) {
    expire_entries(time(NULL));
}

static reassembly_entry_t *find_entry(const fragment_key_t *key, time_t now) {
    reassembly_entry_t *free_entry = NULL;
    for (size_t index = 0; index < REASSEMBLY_SLOTS; index++) {
        reassembly_entry_t *entry = &entries[index];
        if (!entry->expires_at) {
            if (!free_entry)
                free_entry = entry;
        } else if (entry->key.id == key->id && entry->key.protocol == key->protocol &&
                   !memcmp(entry->key.src_ip, key->src_ip, NET_IP_LEN) &&
                   !memcmp(entry->key.dst_ip, key->dst_ip, NET_IP_LEN)) {
            return entry;
        }
    }
    if (free_entry) {
        memset(free_entry->covered, 0, sizeof(free_entry->covered));
        free_entry->header_len = 0;
        free_entry->covered_bytes = 0;
        free_entry->highest_end = 0;
        free_entry->last_end = 0;
        free_entry->key = *key;
        free_entry->expires_at = now + REASSEMBLY_TIMEOUT;
    }
    return free_entry;
}

static int store_payload(reassembly_entry_t *entry, size_t offset, const uint8_t *payload, size_t len) {
    for (size_t index = 0; index < len; index++) {
        size_t position = offset + index;
        uint8_t bit = 1u << (position % 8);
        uint8_t *coverage = &entry->covered[position / 8];
        if (*coverage & bit) {
            if (entry->payload[position] != payload[index])
                return -1;
        } else {
            entry->payload[position] = payload[index];
            *coverage |= bit;
            entry->covered_bytes++;
        }
    }
    return 0;
}

buf_t *ip_reassembly_push(const buf_t *fragment, size_t header_len) {
    const ip_hdr_t *header = (const ip_hdr_t *)fragment->data;
    uint16_t flags = swap16(header->flags_fragment16);
    size_t offset = (flags & (IP_MORE_FRAGMENT - 1)) * IP_HDR_OFFSET_PER_BYTE;
    int more = (flags & IP_MORE_FRAGMENT) != 0;
    size_t len = fragment->len - header_len;
    size_t end = offset + len;
    if (!len || (more && len % IP_HDR_OFFSET_PER_BYTE) || end > MAX_REASSEMBLED_DATA)
        return NULL;

    fragment_key_t key = {.id = header->id16, .protocol = header->protocol};
    memcpy(key.src_ip, header->src_ip, NET_IP_LEN);
    memcpy(key.dst_ip, header->dst_ip, NET_IP_LEN);

    time_t now = time(NULL);
    expire_entries(now);
    reassembly_entry_t *entry = find_entry(&key, now);
    if (!entry)
        return NULL;

    size_t first_header_len = offset ? entry->header_len : header_len;
    size_t furthest_end = end > entry->highest_end ? end : entry->highest_end;
    if ((entry->last_end && (end > entry->last_end ||
                             (more ? end == entry->last_end : end != entry->last_end))) ||
        (!more && !entry->last_end && end <= entry->highest_end) ||
        (!offset && entry->header_len && entry->header_len != header_len) ||
        furthest_end + first_header_len > UINT16_MAX ||
        store_payload(entry, offset, fragment->data + header_len, len) < 0) {
        entry->expires_at = 0;
        return NULL;
    }

    if (!offset && !entry->header_len) {
        memcpy(entry->first_header, fragment->data, header_len);
        entry->header_len = header_len;
    }
    if (!more)
        entry->last_end = end;
    entry->highest_end = furthest_end;
    entry->expires_at = now + REASSEMBLY_TIMEOUT;

    if (!entry->header_len || !entry->last_end || entry->covered_bytes != entry->last_end)
        return NULL;

    // 恢复首片的首部和完整负载，供上层处理及 ICMP 差错引用。
    buf_init(&reassembled, entry->header_len + entry->last_end);
    memcpy(reassembled.data, entry->first_header, entry->header_len);
    memcpy(reassembled.data + entry->header_len, entry->payload, entry->last_end);
    ip_hdr_t *whole = (ip_hdr_t *)reassembled.data;
    whole->total_len16 = swap16((uint16_t)reassembled.len);
    whole->flags_fragment16 = 0;
    whole->hdr_checksum16 = 0;
    whole->hdr_checksum16 = checksum16((uint16_t *)reassembled.data, entry->header_len);
    entry->expires_at = 0;
    return &reassembled;
}
