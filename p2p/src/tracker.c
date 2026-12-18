#define _POSIX_C_SOURCE 200809L
#include "common.h"

#include <arpa/inet.h>
#include <ctype.h>
#include <errno.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define MAX_FILES 1000
#define MAX_PEERS 128

typedef struct { char ip[INET_ADDRSTRLEN]; int port; } Peer;
typedef struct { char name[MAX_NAME]; uint64_t size; char hash[65]; Peer peers[MAX_PEERS]; int peer_count; } FileEntry;
static FileEntry table[MAX_FILES];
static int table_count;
static pthread_mutex_t table_mutex = PTHREAD_MUTEX_INITIALIZER;

static int valid_hash(const char *hash) {
    if (!hash || strlen(hash) != 64) return 0;
    for (int i = 0; i < 64; ++i) if (!isxdigit((unsigned char)hash[i])) return 0;
    return 1;
}
static int parse_u64(const char *s, uint64_t *out) {
    if (!s || !*s) return 0;
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(s, &end, 10);
    if (errno || *end || end == s) return 0;
    *out = (uint64_t)v;
    return 1;
}
static int parse_port(const char *s) {
    if (!s || !*s) return 0;
    char *end = NULL;
    errno = 0;
    long v = strtol(s, &end, 10);
    if (errno || *end || v < 1 || v > 65535) return 0;
    return (int)v;
}

static void *client_thread(void *arg) {
    int fd = *(int *)arg;
    free(arg);
    set_socket_timeout(fd);
    char line[MAX_LINE];
    while (read_line(fd, line, sizeof(line)) == 0) {
        char name[MAX_NAME] = {0}, hash[65] = {0}, port_s[32] = {0}, size_s[64] = {0};
        if (strncmp(line, "ANNOUNCE ", 9) == 0) {
            if (sscanf(line + 9, "%255s %63s %64s %31s", name, size_s, hash, port_s) != 4 ||
                !valid_filename(name) || !valid_hash(hash)) {
                write_all(fd, "ERR bad request\n", 16); continue;
            }
            uint64_t size; int port = parse_port(port_s);
            if (!parse_u64(size_s, &size) || !port) { write_all(fd, "ERR bad request\n", 16); continue; }
            struct sockaddr_in peer_addr; socklen_t alen = sizeof(peer_addr);
            char ip[INET_ADDRSTRLEN] = "127.0.0.1";
            if (getpeername(fd, (struct sockaddr *)&peer_addr, &alen) == 0)
                inet_ntop(AF_INET, &peer_addr.sin_addr, ip, sizeof(ip));
            pthread_mutex_lock(&table_mutex);
            int found = -1;
            for (int i = 0; i < table_count; ++i) if (strcmp(table[i].name, name) == 0) { found = i; break; }
            if (found >= 0 && (table[found].size != size || strcmp(table[found].hash, hash) != 0)) {
                pthread_mutex_unlock(&table_mutex); write_all(fd, "ERR conflict\n", 13); continue;
            }
            if (found < 0) {
                if (table_count >= MAX_FILES) { pthread_mutex_unlock(&table_mutex); write_all(fd, "ERR full\n", 9); continue; }
                found = table_count++; memset(&table[found], 0, sizeof(table[found]));
                snprintf(table[found].name, sizeof(table[found].name), "%s", name);
                table[found].size = size; snprintf(table[found].hash, sizeof(table[found].hash), "%s", hash);
            }
            int exists = 0;
            for (int i = 0; i < table[found].peer_count; ++i)
                if (strcmp(table[found].peers[i].ip, ip) == 0 && table[found].peers[i].port == port) { exists = 1; break; }
            if (!exists && table[found].peer_count < MAX_PEERS) {
                snprintf(table[found].peers[table[found].peer_count].ip, INET_ADDRSTRLEN, "%s", ip);
                table[found].peers[table[found].peer_count].port = port;
                table[found].peer_count++;
            } else if (!exists) {
                pthread_mutex_unlock(&table_mutex); write_all(fd, "ERR full\n", 9); continue;
            }
            pthread_mutex_unlock(&table_mutex);
            write_all(fd, "OK\n", 3);
        } else if (strncmp(line, "GET ", 4) == 0) {
            char *n = line + 4;
            while (*n && *n == ' ') ++n;
            char response[MAX_LINE];
            if (!valid_filename(n)) { write_all(fd, "NOFILE\n", 7); continue; }
            pthread_mutex_lock(&table_mutex);
            int found = -1;
            for (int i = 0; i < table_count; ++i) if (strcmp(table[i].name, n) == 0) { found = i; break; }
            if (found < 0) { pthread_mutex_unlock(&table_mutex); write_all(fd, "NOFILE\n", 7); continue; }
            snprintf(response, sizeof(response), "FILE %llu %s %d\n", (unsigned long long)table[found].size,
                     table[found].hash, table[found].peer_count);
            write_all(fd, response, strlen(response));
            for (int i = 0; i < table[found].peer_count; ++i) {
                snprintf(response, sizeof(response), "%s %d\n", table[found].peers[i].ip, table[found].peers[i].port);
                write_all(fd, response, strlen(response));
            }
            pthread_mutex_unlock(&table_mutex);
        } else if (strcmp(line, "LIST") == 0) {
            pthread_mutex_lock(&table_mutex);
            char response[MAX_LINE];
            snprintf(response, sizeof(response), "LIST %d\n", table_count);
            write_all(fd, response, strlen(response));
            for (int i = 0; i < table_count; ++i) {
                snprintf(response, sizeof(response), "%.255s %d\n", table[i].name, table[i].peer_count);
                write_all(fd, response, strlen(response));
            }
            pthread_mutex_unlock(&table_mutex);
        } else {
            write_all(fd, "ERR bad request\n", 16);
        }
    }
    close(fd);
    return NULL;
}

int main(int argc, char **argv) {
    int port = 9000;
    if (argc > 1) port = parse_port(argv[1]);
    if (port <= 0) { fprintf(stderr, "usage: %s [port]\n", argv[0]); return 1; }
    signal(SIGPIPE, SIG_IGN);
    int listen_fd = create_listen_socket(port);
    if (listen_fd < 0) { perror("listen"); return 1; }
    printf("Tracker listening on port %d\n", port); fflush(stdout);
    for (;;) {
        int fd = accept(listen_fd, NULL, NULL);
        if (fd < 0) { if (errno == EINTR) continue; perror("accept"); continue; }
        int *arg = malloc(sizeof(*arg));
        if (!arg) { close(fd); continue; }
        *arg = fd;
        pthread_t thread;
        if (pthread_create(&thread, NULL, client_thread, arg) != 0) { free(arg); close(fd); continue; }
        pthread_detach(thread);
    }
}
