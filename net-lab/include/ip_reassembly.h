#ifndef IP_REASSEMBLY_H
#define IP_REASSEMBLY_H

#include "ip.h"

void ip_reassembly_reset(void);
void ip_reassembly_poll(void);
buf_t *ip_reassembly_push(const buf_t *fragment, size_t header_len);

#endif
