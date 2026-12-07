/*
 * notify.c - PS5 system notifications.
 *
 * sceKernelSendNotificationRequest lives in libkernel and is exported to
 * payloads by the ps5-payload-sdk. It is declared weak so that, if a given
 * SDK/loader combination does not resolve it, the payload still runs and
 * just logs to stdout (which elfldr forwards to its log socket).
 */
#include "notify.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#ifndef SR_HOST_TEST
typedef struct {
    char unused[45];
    char message[3075];
} notify_request_t;

extern int sceKernelSendNotificationRequest(int device, notify_request_t *req,
                                            size_t size, int blocking)
    __attribute__((weak));
#endif

void notify(const char *fmt, ...)
{
    char msg[3075];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(msg, sizeof(msg), fmt, ap);
    va_end(ap);

    printf("[notify] %s\n", msg);

#ifndef SR_HOST_TEST
    if (sceKernelSendNotificationRequest) {
        notify_request_t req;
        memset(&req, 0, sizeof(req));
        snprintf(req.message, sizeof(req.message), "%s", msg);
        sceKernelSendNotificationRequest(0, &req, sizeof(req), 0);
    }
#endif
}
