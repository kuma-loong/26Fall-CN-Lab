#ifndef MONITOR_H
#define MONITOR_H

#ifdef STACK_MONITOR
void monitor_open(void);
void monitor_event(const char *layer, const char *event, const char *detail);
#else
static inline void monitor_open(void) {}
static inline void monitor_event(const char *layer, const char *event, const char *detail) {}
#endif

#endif
