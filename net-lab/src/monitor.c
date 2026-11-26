#include "monitor.h"

#ifdef STACK_MONITOR
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

static FILE *event_file;

static void monitor_close(void) {
    if (event_file)
        fclose(event_file);
}

void monitor_open(void) {
    const char *path = getenv("NET_LAB_MONITOR");
    if (event_file || !path || !path[0])
        return;
    event_file = fopen(path, "a");
    if (!event_file) {
        perror("NET_LAB_MONITOR");
        return;
    }
    atexit(monitor_close);
    monitor_event("Stack", "start", "");
}

void monitor_event(const char *layer, const char *event, const char *detail) {
    if (!event_file)
        return;
    if (fprintf(event_file, "%lld\t%s\t%s\t%s\n",
                (long long)time(NULL), layer, event, detail) < 0 || fflush(event_file) != 0) {
        perror("monitor event");
        fclose(event_file);
        event_file = NULL;
    }
}
#endif
