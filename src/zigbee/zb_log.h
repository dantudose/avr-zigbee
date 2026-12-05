#ifndef ZB_LOG_H
#define ZB_LOG_H
#include <stdio.h>
#ifdef ZB_LOG_DISABLE
#define ZB_LOG(fmt, ...) do { } while (0)
#elif defined(__AVR__)
#include <avr/pgmspace.h>
#define ZB_LOG(fmt, ...) printf_P(PSTR(fmt "\n"), ##__VA_ARGS__)
#else
#define ZB_LOG(fmt, ...) printf(fmt "\n", ##__VA_ARGS__)
#endif
#endif
