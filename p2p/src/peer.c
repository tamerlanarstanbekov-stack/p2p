#define _POSIX_C_SOURCE 200809L

#include "common.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <getopt.h>
#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <unistd.h>

static char share_dir[4096] = ".";

/* Раздающий принимает соединения и отвечает на много запросов PIECE подряд. */
static void *serve_connection(void *arg)
{
    int fd = *(int *)arg;
    free(arg);
    set_socket_timeout(fd);

    char line[MAX_LINE];
    while (read_line(fd, line, sizeof(line)) == 0) {
        char name[MAX_NAME] = {0};
        unsigned long long piece_number = 0;

        if (sscanf(line, "PIECE %255s %llu", name, &piece_number) != 2 ||
            !valid_filename(name)) {
            write_all(fd, "ERR\n", 4);
            continue;
        }

        char path[8192];
        snprintf(path, sizeof(path), "%s/%s", share_dir, name);

        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
            write_all(fd, "ERR\n", 4);
            continue;
        }

        if (piece_number > (unsigned long long)st.st_size / PIECE_SIZE + 1) {
            write_all(fd, "ERR\n", 4);
            continue;
        }

        off_t offset = (off_t)piece_number * PIECE_SIZE;
        if (offset < 0 || (uint64_t)offset >= (uint64_t)st.st_size) {
            write_all(fd, "ERR\n", 4);
            continue;
        }

        size_t length = (size_t)((uint64_t)st.st_size - (uint64_t)offset);
        if (length > PIECE_SIZE)
            length = PIECE_SIZE;

        FILE *file = fopen(path, "rb");
        if (file == NULL) {
            write_all(fd, "ERR\n", 4);
            continue;
        }
        if (fseeko(file, offset, SEEK_SET) != 0) {
            fclose(file);
            write_all(fd, "ERR\n", 4);
            continue;
        }

        unsigned char *data = malloc(length);
        if (data == NULL) {
            fclose(file);
            write_all(fd, "ERR\n", 4);
            continue;
        }
        if (fread(data, 1, length, file) != length) {
            free(data);
            fclose(file);
            write_all(fd, "ERR\n", 4);
            continue;
        }
        fclose(file);

        char header[64];
        snprintf(header, sizeof(header), "DATA %zu\n", length);
        if (write_all(fd, header, strlen(header)) != 0 ||
            write_all(fd, data, length) != 0) {
            free(data);
            break;
        }
        free(data);
    }

    close(fd);
    return NULL;
}

static int seed_server(int port)
{
    int listen_fd = create_listen_socket(port);
    if (listen_fd < 0)
        return -1;

    printf("Seed listening on port %d\n", port);
    fflush(stdout);

    for (;;) {
        int client_fd = accept(listen_fd, NULL, NULL);
        if (client_fd < 0) {
            if (errno == EINTR)
                continue;
            perror("accept");
            continue;
        }

        int *fd_arg = malloc(sizeof(*fd_arg));
        if (fd_arg == NULL) {
            close(client_fd);
            continue;
        }
        *fd_arg = client_fd;

        pthread_t thread;
        if (pthread_create(&thread, NULL, serve_connection, fd_arg) != 0) {
            free(fd_arg);
            close(client_fd);
        } else {
            pthread_detach(thread);
        }
    }
}

typedef struct {
    char ip[INET_ADDRSTRLEN];
    int port;
} PeerInfo;

typedef struct {
    PeerInfo *peers;
    int peer_count;
    uint64_t file_size;
    const char *file_name;
    int part_fd;
    unsigned *pieces;
    unsigned piece_count;
    unsigned next_index;
    unsigned *failed;
    unsigned failed_count;
    pthread_mutex_t mutex;
} Download;

typedef struct {
    Download *download;
    PeerInfo peer;
} Worker;

static int announce_tracker(const char *host, int tracker_port,
                            const char *name, uint64_t size,
                            const char *hash, int listen_port)
{
    int fd = connect_tcp(host, tracker_port);
    if (fd < 0)
        return -1;

    char line[MAX_LINE];
    snprintf(line, sizeof(line), "ANNOUNCE %s %llu %s %d\n",
             name, (unsigned long long)size, hash, listen_port);

    if (write_all(fd, line, strlen(line)) != 0) {
        close(fd);
        return -1;
    }
    if (read_line(fd, line, sizeof(line)) != 0) {
        close(fd);
        return -1;
    }

    close(fd);
    return strcmp(line, "OK") == 0 ? 0 : -1;
}

static int get_from_tracker(const char *host, int tracker_port,
                            const char *name, uint64_t *file_size,
                            char hash[65], PeerInfo **peers,
                            int *peer_count)
{
    int fd = connect_tcp(host, tracker_port);
    if (fd < 0)
        return -1;

    char line[MAX_LINE];
    snprintf(line, sizeof(line), "GET %s\n", name);
    if (write_all(fd, line, strlen(line)) != 0) {
        close(fd);
        return -1;
    }
    if (read_line(fd, line, sizeof(line)) != 0) {
        close(fd);
        return -1;
    }

    if (strcmp(line, "NOFILE") == 0) {
        close(fd);
        return 1;
    }

    uint64_t size;
    char tracker_hash[65];
    int count;
    if (sscanf(line, "FILE %llu %64s %d",
               (unsigned long long *)&size, tracker_hash, &count) != 3 ||
        count < 0 || count > 128) {
        close(fd);
        return -1;
    }

    PeerInfo *list = calloc((size_t)count, sizeof(*list));
    if (count > 0 && list == NULL) {
        close(fd);
        return -1;
    }

    for (int i = 0; i < count; ++i) {
        if (read_line(fd, line, sizeof(line)) != 0) {
            close(fd);
            free(list);
            return -1;
        }

        int port;
        if (sscanf(line, "%15s %d", list[i].ip, &port) != 2 ||
            port < 1 || port > 65535) {
            close(fd);
            free(list);
            return -1;
        }
        list[i].port = port;
    }

    close(fd);
    *file_size = size;
    memcpy(hash, tracker_hash, 65);
    *peers = list;
    *peer_count = count;
    return 0;
}

static unsigned get_next_piece(Download *download)
{
    pthread_mutex_lock(&download->mutex);
    if (download->next_index >= download->piece_count) {
        pthread_mutex_unlock(&download->mutex);
        return UINT32_MAX;
    }

    unsigned piece = download->pieces[download->next_index++];
    pthread_mutex_unlock(&download->mutex);
    return piece;
}

static void add_failed_piece(Download *download, unsigned piece)
{
    pthread_mutex_lock(&download->mutex);
    download->failed[download->failed_count++] = piece;
    pthread_mutex_unlock(&download->mutex);
}

static void *download_worker(void *arg)
{
    Worker *worker = arg;
    Download *download = worker->download;

    int peer_fd = connect_tcp(worker->peer.ip, worker->peer.port);
    if (peer_fd < 0) {
        for (;;) {
            unsigned piece = get_next_piece(download);
            if (piece == UINT32_MAX)
                break;
            add_failed_piece(download, piece);
        }
        return NULL;
    }

    for (;;) {
        unsigned piece = get_next_piece(download);
        if (piece == UINT32_MAX)
            break;

        char request[MAX_LINE];
        snprintf(request, sizeof(request), "PIECE %s %u\n",
                 download->file_name, piece);

        if (write_all(peer_fd, request, strlen(request)) != 0) {
            add_failed_piece(download, piece);
            continue;
        }

        char response[MAX_LINE];
        if (read_line(peer_fd, response, sizeof(response)) != 0 ||
            strncmp(response, "DATA ", 5) != 0) {
            add_failed_piece(download, piece);
            continue;
        }

        char *end = NULL;
        errno = 0;
        unsigned long long length = strtoull(response + 5, &end, 10);
        if (errno != 0 || end == response + 5 || *end != '\0' ||
            length > PIECE_SIZE) {
            add_failed_piece(download, piece);
            continue;
        }

        uint64_t offset = (uint64_t)piece * PIECE_SIZE;
        size_t expected;
        if (download->file_size <= offset)
            expected = 0;
        else if (download->file_size - offset < PIECE_SIZE)
            expected = (size_t)(download->file_size - offset);
        else
            expected = PIECE_SIZE;

        if ((size_t)length != expected) {
            add_failed_piece(download, piece);
            continue;
        }

        unsigned char *data = malloc(length > 0 ? (size_t)length : 1);
        if (data == NULL) {
            add_failed_piece(download, piece);
            continue;
        }

        if (length > 0 && read_all(peer_fd, data, (size_t)length) != 0) {
            free(data);
            add_failed_piece(download, piece);
            continue;
        }

        ssize_t written = pwrite_all(download->part_fd, data,
                                 (size_t)length, (off_t)offset);
        free(data);

        if (written != 0)
            add_failed_piece(download, piece);
    }

    close(peer_fd);
    return NULL;
}

static void usage(const char *program)
{
    fprintf(stderr,
            "Использование раздающего:\n"
            "  %s -t HOST -r PORT -l PORT -d DIR -s FILE\n"
            "Использование качающего:\n"
            "  %s -t HOST -r PORT -l PORT -g FILE [-o OUTPUT]\n",
            program, program);
}

int main(int argc, char **argv)
{
    char host[128] = "127.0.0.1";
    int tracker_port = 9000;
    int listen_port = 0;
    char *seed_name = NULL;
    char *get_name = NULL;
    char *output_name = NULL;

    int option;
    while ((option = getopt(argc, argv, "t:r:l:d:s:g:o:h")) != -1) {
        switch (option) {
        case 't':
            snprintf(host, sizeof(host), "%s", optarg);
            break;
        case 'r':
            tracker_port = atoi(optarg);
            break;
        case 'l':
            listen_port = atoi(optarg);
            break;
        case 'd':
            snprintf(share_dir, sizeof(share_dir), "%s", optarg);
            break;
        case 's':
            seed_name = optarg;
            break;
        case 'g':
            get_name = optarg;
            break;
        case 'o':
            output_name = optarg;
            break;
        default:
            usage(argv[0]);
            return 1;
        }
    }

    signal(SIGPIPE, SIG_IGN);

    if (tracker_port < 1 || tracker_port > 65535) {
        fprintf(stderr, "Неверный порт трекера\n");
        return 1;
    }

    if (seed_name != NULL) {
        if (!valid_filename(seed_name) || listen_port < 1 || listen_port > 65535) {
            usage(argv[0]);
            return 1;
        }

        char path[8192];
        snprintf(path, sizeof(path), "%s/%s", share_dir, seed_name);

        struct stat st;
        if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
            fprintf(stderr, "Не найден обычный файл: %s\n", path);
            return 1;
        }

        char hash[65];
        if (sha256_file(path, hash) != 0) {
            fprintf(stderr, "Не удалось вычислить SHA-256\n");
            return 1;
        }
        if (announce_tracker(host, tracker_port, seed_name,
                             (uint64_t)st.st_size, hash, listen_port) != 0) {
            fprintf(stderr, "Трекер отклонил объявление\n");
            return 1;
        }

        return seed_server(listen_port);
    }

    if (get_name == NULL) {
        usage(argv[0]);
        return 1;
    }
    if (!valid_filename(get_name)) {
        fprintf(stderr, "Недопустимое имя файла\n");
        return 1;
    }

    uint64_t file_size;
    char tracker_hash[65];
    PeerInfo *peers = NULL;
    int peer_count = 0;

    int result = get_from_tracker(host, tracker_port, get_name,
                                  &file_size, tracker_hash,
                                  &peers, &peer_count);
    if (result == 1) {
        fprintf(stderr, "NOFILE: файл не найден в трекере\n");
        return 1;
    }
    if (result != 0) {
        fprintf(stderr, "Не удалось получить данные о файле у трекера\n");
        return 1;
    }
    if (peer_count == 0) {
        fprintf(stderr, "Нет доступных раздающих\n");
        free(peers);
        return 1;
    }

    unsigned piece_count = (unsigned)((file_size + PIECE_SIZE - 1) / PIECE_SIZE);
    unsigned *queue = malloc((piece_count > 0 ? piece_count : 1) * sizeof(*queue));
    unsigned *failed = malloc((piece_count > 0 ? piece_count : 1) * sizeof(*failed));
    if (queue == NULL || failed == NULL) {
        free(queue);
        free(failed);
        free(peers);
        fprintf(stderr, "Недостаточно памяти\n");
        return 1;
    }

    for (unsigned i = 0; i < piece_count; ++i)
        queue[i] = i;

    char part_name[4096];
    snprintf(part_name, sizeof(part_name), "%s.part",
             output_name != NULL ? output_name : get_name);

    int part_fd = open(part_name, O_RDWR | O_CREAT | O_TRUNC, 0666);
    if (part_fd < 0) {
        perror("open part file");
        free(queue);
        free(failed);
        free(peers);
        return 1;
    }
    if (file_size > 0 && ftruncate(part_fd, (off_t)file_size) != 0) {
        perror("ftruncate");
        close(part_fd);
        remove(part_name);
        free(queue);
        free(failed);
        free(peers);
        return 1;
    }

    Download download;
    memset(&download, 0, sizeof(download));
    download.peers = peers;
    download.peer_count = peer_count;
    download.file_size = file_size;
    download.file_name = get_name;
    download.part_fd = part_fd;
    download.failed = failed;
    pthread_mutex_init(&download.mutex, NULL);

    unsigned current_count = piece_count;
    for (int round = 0; round < 3 && current_count > 0; ++round) {
        download.pieces = queue;
        download.failed = failed;
        download.piece_count = current_count;
        download.next_index = 0;
        download.failed_count = 0;

        pthread_t *threads = calloc((size_t)peer_count, sizeof(*threads));
        Worker *workers = calloc((size_t)peer_count, sizeof(*workers));
        if (threads == NULL || workers == NULL) {
            free(threads);
            free(workers);
            current_count = 0;
            break;
        }

        for (int i = 0; i < peer_count; ++i) {
            workers[i].download = &download;
            workers[i].peer = peers[i];
            if (pthread_create(&threads[i], NULL, download_worker, &workers[i]) != 0)
                threads[i] = 0;
        }
        for (int i = 0; i < peer_count; ++i) {
            if (threads[i] != 0)
                pthread_join(threads[i], NULL);
        }

        free(workers);
        free(threads);

        current_count = download.failed_count;
        unsigned *old_queue = queue;
        queue = failed;
        failed = old_queue;

        printf("Раунд %d: осталось кусков %u из %u\n",
               round + 1, current_count, piece_count);
        fflush(stdout);
    }

    close(part_fd);

    if (current_count != 0) {
        fprintf(stderr, "Загрузка не завершена после трех раундов\n");
        remove(part_name);
        pthread_mutex_destroy(&download.mutex);
        free(queue);
        free(failed);
        free(peers);
        return 1;
    }

    char actual_hash[65];
    if (sha256_file(part_name, actual_hash) != 0 ||
        strcmp(actual_hash, tracker_hash) != 0) {
        fprintf(stderr, "SHA-256 не совпал: файл удален\n");
        remove(part_name);
        pthread_mutex_destroy(&download.mutex);
        free(queue);
        free(failed);
        free(peers);
        return 1;
    }

    char final_name[4096];
    snprintf(final_name, sizeof(final_name), "%s",
             output_name != NULL ? output_name : get_name);

    if (rename(part_name, final_name) != 0) {
        perror("rename");
        pthread_mutex_destroy(&download.mutex);
        free(queue);
        free(failed);
        free(peers);
        return 1;
    }

    printf("Загружено %s (%llu байт)\n",
           final_name, (unsigned long long)file_size);

    if (listen_port > 0) {
        struct stat final_stat;
        if (stat(final_name, &final_stat) == 0) {
            announce_tracker(host, tracker_port, get_name,
                             (uint64_t)final_stat.st_size,
                             tracker_hash, listen_port);
        }

        pid_t pid = fork();
        if (pid == 0) {
            return seed_server(listen_port);
        }
        if (pid < 0)
            perror("fork");
        else
            pause();
    }

    pthread_mutex_destroy(&download.mutex);
    free(queue);
    free(failed);
    free(peers);
    return 0;
}
