#ifndef YOIN_PROTOCOL_H
#define YOIN_PROTOCOL_H
#include <stdint.h>
/* Recorder protocol, native endian. JOB acknowledges acceptance; RESULT collects the CRC.
   The checksum covers `kib` KiB made of repeated copies of `bytes`. */
enum { JOB = 0xa001, PING = 0xa002, RESULT = 0xa003, BLOCK = 32, MAX_KIB = 4096 };
struct job {
    uint16_t type;
    uint16_t kib;
    unsigned char bytes[BLOCK];
};
#endif
