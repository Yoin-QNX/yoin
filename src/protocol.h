#ifndef ATR_PROTOCOL_H
#define ATR_PROTOCOL_H
#include <stdint.h>
/* Native-endian requests. JOB acknowledges acceptance. RESULT collects one CRC. */
enum { JOB = 0xa001, PING = 0xa002, RESULT = 0xa003, BLOCK = 32, COPIES = 16384 };
struct job {
    uint16_t type;
    unsigned char bytes[BLOCK];
};
#endif
