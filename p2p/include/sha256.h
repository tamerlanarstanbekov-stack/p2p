#ifndef SHA256_H
#define SHA256_H
#include <stddef.h>
#define SHA256_DIGEST_LENGTH 32
void sha256(const unsigned char *data, size_t len, unsigned char digest[32]);
#endif
