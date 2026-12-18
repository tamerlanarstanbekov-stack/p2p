#ifndef COMMON_H
#define COMMON_H

#include <stddef.h>
#include <stdint.h>
#include <sys/types.h>

#define PIECE_SIZE 16384
#define MAX_NAME 256
#define MAX_LINE 1024
#define NETWORK_TIMEOUT 10

int set_socket_timeout(int fd);
int write_all(int fd, const void *buf, size_t len);
int read_all(int fd, void *buf, size_t len);
int read_line(int fd, char *buf, size_t cap);
int valid_filename(const char *name);
int create_listen_socket(int port);
int connect_tcp(const char *host, int port);
int sha256_file(const char *path, char out_hex[65]);
void hex_sha256(const unsigned char *data, size_t len, char out_hex[65]);
int pwrite_all(int fd, const void *buf, size_t len, off_t offset);

#endif
