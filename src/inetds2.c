/**
 * PCD T31 - Server socket TCP/INET brut (fără gSOAP)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <stdint.h>

#include "processing.h"
#include "server.h"
#include "util.h"

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,concurrency-mt-unsafe) */

#define INET_ADDR_BUF_SIZE INET_ADDRSTRLEN
#define SO_REUSEADDR_ON    1

static ssize_t read_all(int sock_fd, void *buf, size_t len)
{
    char *ptr = (char *)buf;
    size_t rem = len;
    while (rem > 0U) {
        ssize_t nbytes = read(sock_fd, ptr, rem);
        if (nbytes < 0) {
            if (errno == EINTR) {
                continue;
            }
            return ERR_FAILURE;
        }
        if (nbytes == 0) {
            return (ssize_t)(len - rem);
        }
        ptr += nbytes;
        rem -= (size_t)nbytes;
    }
    return (ssize_t)len;
}

static ssize_t write_all(int sock_fd, const void *buf, size_t len)
{
    const char *ptr = (const char *)buf;
    size_t rem = len;
    while (rem > 0U) {
        ssize_t nbytes = write(sock_fd, ptr, rem);
        if (nbytes < 0) {
            if (errno == EINTR) {
                continue;
            }
            return ERR_FAILURE;
        }
        ptr += nbytes;
        rem -= (size_t)nbytes;
    }
    return (ssize_t)len;
}

static void handle_inet_client(int client_fd, const char *client_ip)
{
    (void)fprintf(stdout, "[inetds] Client connected: %s\n", client_ip);

    uint32_t req_len = 0;
    if (read_all(client_fd, &req_len, sizeof(req_len)) != (ssize_t)sizeof(req_len)) {
        (void)fprintf(stderr, "[inetds] Failed to read request length\n");
        return;
    }
    req_len = ntohl(req_len);

    if (req_len != sizeof(proc_request_t)) {
        (void)fprintf(stderr, "[inetds] Bad request size: %u (expected %zu)\n",
                req_len, sizeof(proc_request_t));
        return;
    }

    proc_request_t req;
    if (read_all(client_fd, &req, sizeof(req)) != (ssize_t)sizeof(req)) {
        perror("[inetds] read request");
        return;
    }

    if (req.target_sr <= 0) {
        req.target_sr = DEFAULT_SR;
    }
    if (req.n_fft <= 0) {
        req.n_fft = DEFAULT_N_FFT;
    }
    if (req.hop_length <= 0) {
        req.hop_length = DEFAULT_HOP_LENGTH;
    }
    if (req.n_mels <= 0) {
        req.n_mels = DEFAULT_N_MELS;
    }

    proc_result_t res;
    safe_bzero(&res, sizeof(res));
    process_spectrogram(&req, &res);

    uint32_t res_len_net = htonl((uint32_t)sizeof(proc_result_t));
    write_all(client_fd, &res_len_net, sizeof(res_len_net));
    write_all(client_fd, &res, sizeof(res));

    (void)fprintf(stdout, "[inetds] Response sent: status=%d  msg=%s\n",
            res.status, res.error_msg);
}

static int run_inet_raw_server(int port)
{
    if (port <= 0) {
        port = INET_RAW_PORT;
    }

    int server_fd = socket(AF_INET, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("[inetds] socket");
        return ERR_FAILURE;
    }

    int opt = SO_REUSEADDR_ON;
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    struct sockaddr_in addr;
    safe_bzero(&addr, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((uint16_t)port);

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("[inetds] bind");
        (void)close(server_fd);
        return ERR_FAILURE;
    }

    if (listen(server_fd, INET_BACKLOG) != 0) {
        perror("[inetds] listen");
        (void)close(server_fd);
        return ERR_FAILURE;
    }

    (void)fprintf(stdout, "[inetds] Raw TCP server on port %d\n", port);

    for (;;) {
        struct sockaddr_in client_addr;
        socklen_t addr_len = sizeof(client_addr);

        int client_fd = accept(server_fd,
                               (struct sockaddr *)&client_addr,
                               &addr_len);
        if (client_fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("[inetds] accept");
            break;
        }

        char client_ip[INET_ADDR_BUF_SIZE];
        inet_ntop(AF_INET, &client_addr.sin_addr,
                  client_ip, sizeof(client_ip));

        pid_t child_pid = fork();
        if (child_pid < 0) {
            perror("[inetds] fork");
            (void)close(client_fd);
            continue;
        }
        if (child_pid == 0) {
            /* safe: child process */
            (void)close(server_fd);
            handle_inet_client(client_fd, client_ip);
            (void)close(client_fd);
            exit(EXIT_SUCCESS); /* safe: child process */
        }
        (void)close(client_fd);
        while (waitpid(WAIT_ANY_CHILD, NULL, WNOHANG) > 0) {
            ;
        }
    }

    (void)close(server_fd);
    return ERR_SUCCESS;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,concurrency-mt-unsafe) */
