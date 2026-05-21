/**
 * PCD T31 - Variantă a serverului cu socket de domeniu Unix
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <stdint.h>

#include "processing.h"
#include "server.h"
#include "util.h"

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,concurrency-mt-unsafe) */

static int unix_recv_all(int sock_fd, void *buf, size_t len)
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
            return ERR_FAILURE;
        }
        ptr += nbytes;
        rem -= (size_t)nbytes;
    }
    return ERR_SUCCESS;
}

static int unix_send_all(int sock_fd, const void *buf, size_t len)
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
    return ERR_SUCCESS;
}

static void handle_unix_client(int client_fd)
{
    uint32_t msg_len = 0;
    if (unix_recv_all(client_fd, &msg_len, sizeof(msg_len)) != ERR_SUCCESS) {
        perror("[unixds] recv msg_len");
        return;
    }

    if (msg_len != sizeof(proc_request_t)) {
        (void)fprintf(stderr, "[unixds] Unexpected msg_len %u (expected %zu)\n",
                msg_len, sizeof(proc_request_t));
        return;
    }

    proc_request_t req;
    if (unix_recv_all(client_fd, &req, sizeof(req)) != ERR_SUCCESS) {
        perror("[unixds] recv request");
        return;
    }

    proc_result_t res;
    safe_bzero(&res, sizeof(res));
    process_spectrogram(&req, &res);

    uint32_t res_len = (uint32_t)sizeof(proc_result_t);
    unix_send_all(client_fd, &res_len, sizeof(res_len));
    unix_send_all(client_fd, &res, sizeof(res));
}

int run_unix_domain_server(void)
{
    unlink(UNIX_SOCKET_PATH);

    int server_fd = socket(AF_UNIX, SOCK_STREAM, 0);
    if (server_fd < 0) {
        perror("[unixds] socket");
        return ERR_FAILURE;
    }

    struct sockaddr_un addr;
    safe_bzero(&addr, sizeof(addr));
    addr.sun_family = AF_UNIX;
    safe_strncpy(addr.sun_path, UNIX_SOCKET_PATH, sizeof(addr.sun_path));

    if (bind(server_fd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("[unixds] bind");
        (void)close(server_fd);
        return ERR_FAILURE;
    }

    if (listen(server_fd, UNIX_BACKLOG) != 0) {
        perror("[unixds] listen");
        (void)close(server_fd);
        return ERR_FAILURE;
    }

    (void)fprintf(stdout, "[unixds] Listening on %s\n", UNIX_SOCKET_PATH);

    for (;;) {
        int client_fd = accept(server_fd, NULL, NULL);
        if (client_fd < 0) {
            if (errno == EINTR) {
                continue;
            }
            perror("[unixds] accept");
            break;
        }

        pid_t child_pid = fork();
        if (child_pid < 0) {
            perror("[unixds] fork");
            (void)close(client_fd);
            continue;
        }
        if (child_pid == 0) {
            /* safe: child process */
            (void)close(server_fd);
            handle_unix_client(client_fd);
            (void)close(client_fd);
            exit(EXIT_SUCCESS); /* safe: child process */
        }
        (void)close(client_fd);
        while (waitpid(WAIT_ANY_CHILD, NULL, WNOHANG) > 0) {
            ;
        }
    }

    (void)close(server_fd);
    unlink(UNIX_SOCKET_PATH);
    return ERR_SUCCESS;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,concurrency-mt-unsafe) */
