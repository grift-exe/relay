#ifndef VERSION_H
#define VERSION_H

#define RELAY_PS5_NAME    "Relay PS5"
/* Test builds pass their own label and number (make -f tools/mk/ps5.mk VERSION=... BUILD_NUM=...) */
#ifndef RELAY_PS5_VERSION
#define RELAY_PS5_VERSION "1.0.0"
#endif
#ifndef RELAY_PS5_BUILD
#define RELAY_PS5_BUILD   1
#endif

/* Chosen to stay clear of other payloads: 8090, 8095, 8105, 8120 and 8130 are taken */
#define RELAY_PS5_PORT        8135
#define RELAY_PS5_STREAM_PORT 8136

#endif /* VERSION_H */
