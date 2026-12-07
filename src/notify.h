/*
 * notify.h - on-screen PS5 notifications (toast in the top-right corner).
 */
#pragma once

void notify(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
