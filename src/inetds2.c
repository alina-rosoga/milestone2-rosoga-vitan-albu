/**
 * @file inetds2.c
 * @brief PCD T31 - Server TCP/INET brut cu multiplexare poll() si transfer fisiere
 *
 * Protocolul binar cu opcode-uri:
 *   OPCODE 0 = spectrograma, OPCODE 1 = upload, OPCODE 2 = download
 * Multiplexare prin poll(), fork() pentru procesare grea DSP.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <stdint.h>
#include <signal.h>

#include "processing.h"
#include "server.h"
#include "util.h"

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,concurrency-mt-unsafe) */

#define INET_ADDR_BUF_SIZE    INET_ADDRSTRLEN
#define SO_REUSEADDR_ON       1
#define MAX_POLL_CLIENTS      64
#define POLL_TIMEOUT_MS       1000
#define FILENAME_FIELD_LEN    256
#define MAX_FILE_TRANSFER     (128UL * 1024UL * 1024UL)
#define OPCODE_SPECTROGRAM    0
#define OPCODE_UPLOAD         1
#define OPCODE_DOWNLOAD       2
#define RESP_OK               0
#define RESP_ERR              (-1)
#define DEFAULT_INPUT_DIR     "./input"
#define DEFAULT_OUTPUT_DIR    "./output"

/* Citeste exact len octeti din socket */
static ssize_t read_all(int fd, void *buf, size_t len)
{
    char *p = (char *)buf;
    size_t r = len;
    while (r > 0U) {
        ssize_t n = read(fd, p, r);
        if (n < 0) { if (errno == EINTR) continue; return ERR_FAILURE; }
        if (n == 0) return (ssize_t)(len - r);
        p += n; r -= (size_t)n;
    }
    return (ssize_t)len;
}

/* Scrie exact len octeti in socket */
static ssize_t write_all(int fd, const void *buf, size_t len)
{
    const char *p = (const char *)buf;
    size_t r = len;
    while (r > 0U) {
        ssize_t n = write(fd, p, r);
        if (n < 0) { if (errno == EINTR) continue; return ERR_FAILURE; }
        p += n; r -= (size_t)n;
    }
    return (ssize_t)len;
}

/* Trimite cod de status (4 bytes, network order) */
static void send_status(int fd, int32_t code)
{
    int32_t net = (int32_t)htonl((uint32_t)code);
    write_all(fd, &net, sizeof(net));
}

/* Verificare cale sigura (anti-path-traversal) */
static int path_is_safe(const char *name)
{
    if (name == NULL || *name == '\0') return 0;
    if (strstr(name, "..") != NULL || strchr(name, '/') != NULL) return 0;
    return 1;
}

/* ---- Handler OPCODE 0 - Spectrograma (procesare cu fork) ---- */
static void handle_spectrogram(int cfd, const void *payload, uint32_t plen)
{
    if (plen != sizeof(proc_request_t)) {
        (void)fprintf(stderr, "[inetds] Spectrograma: dim payload gresita\n");
        return;
    }
    proc_request_t req;
    (void)memcpy(&req, payload, sizeof(req));
    if (req.target_sr <= 0) req.target_sr = DEFAULT_SR;
    if (req.n_fft <= 0)     req.n_fft = DEFAULT_N_FFT;
    if (req.hop_length <= 0) req.hop_length = DEFAULT_HOP_LENGTH;
    if (req.n_mels <= 0)    req.n_mels = DEFAULT_N_MELS;

    /* Fork pentru procesare izolata */
    int pipefd[2];
    if (pipe(pipefd) != 0) { perror("[inetds] pipe"); return; }
    pid_t pid = fork();
    if (pid < 0) {
        perror("[inetds] fork"); (void)close(pipefd[0]); (void)close(pipefd[1]); return;
    }
    if (pid == 0) {
        (void)close(pipefd[0]);
        proc_result_t res;
        safe_bzero(&res, sizeof(res));
        process_spectrogram(&req, &res);
        write_all(pipefd[1], &res, sizeof(res));
        (void)close(pipefd[1]);
        _exit(EXIT_SUCCESS);
    }
    (void)close(pipefd[1]);
    proc_result_t res;
    safe_bzero(&res, sizeof(res));
    if (read_all(pipefd[0], &res, sizeof(res)) != (ssize_t)sizeof(res)) {
        res.status = ERR_FAILURE;
        safe_strncpy(res.error_msg, "fork esuat", sizeof(res.error_msg));
    }
    (void)close(pipefd[0]);
    (void)waitpid(pid, NULL, 0);
    uint32_t rlen = htonl((uint32_t)sizeof(proc_result_t));
    write_all(cfd, &rlen, sizeof(rlen));
    write_all(cfd, &res, sizeof(res));
    (void)fprintf(stdout, "[inetds] Spectrograma: status=%d\n", res.status);
}

/* ---- Handler OPCODE 1 - Upload fisier (client -> server) ---- */
static void handle_upload(int cfd, const void *payload, uint32_t plen)
{
    if (plen <= FILENAME_FIELD_LEN) { send_status(cfd, RESP_ERR); return; }
    char fname[FILENAME_FIELD_LEN];
    (void)memcpy(fname, payload, FILENAME_FIELD_LEN);
    fname[FILENAME_FIELD_LEN - 1] = '\0';
    if (!path_is_safe(fname)) { send_status(cfd, RESP_ERR); return; }

    const unsigned char *fdata = (const unsigned char *)payload + FILENAME_FIELD_LEN;
    uint32_t fsize = plen - FILENAME_FIELD_LEN;
    char path[PATH_BUF_SIZE];
    (void)snprintf(path, sizeof(path), "%s/%s", DEFAULT_INPUT_DIR, fname);
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, FILE_PERMISSIONS);
    if (fd < 0) { send_status(cfd, RESP_ERR); return; }
    if (write_all(fd, fdata, fsize) != (ssize_t)fsize) {
        (void)close(fd); send_status(cfd, RESP_ERR); return;
    }
    (void)close(fd);
    (void)fprintf(stdout, "[inetds] Upload OK: %s (%u octeti)\n", fname, fsize);
    send_status(cfd, RESP_OK);
}

/* ---- Handler OPCODE 2 - Download fisier (server -> client) ---- */
static void handle_download(int cfd, const void *payload, uint32_t plen)
{
    if (plen < FILENAME_FIELD_LEN) { send_status(cfd, RESP_ERR); return; }
    char fname[FILENAME_FIELD_LEN];
    (void)memcpy(fname, payload, FILENAME_FIELD_LEN);
    fname[FILENAME_FIELD_LEN - 1] = '\0';
    if (!path_is_safe(fname)) { send_status(cfd, RESP_ERR); return; }

    /* Cautam in output/ apoi input/ */
    char path[PATH_BUF_SIZE];
    struct stat st;
    (void)snprintf(path, sizeof(path), "%s/%s", DEFAULT_OUTPUT_DIR, fname);
    if (stat(path, &st) != 0) {
        (void)snprintf(path, sizeof(path), "%s/%s", DEFAULT_INPUT_DIR, fname);
        if (stat(path, &st) != 0) { send_status(cfd, RESP_ERR); return; }
    }
    if ((size_t)st.st_size > MAX_FILE_TRANSFER) { send_status(cfd, RESP_ERR); return; }

    int fd = open(path, O_RDONLY);
    if (fd < 0) { send_status(cfd, RESP_ERR); return; }
    uint32_t fsize = (uint32_t)st.st_size;
    unsigned char *buf = (unsigned char *)malloc(fsize);
    if (!buf) { (void)close(fd); send_status(cfd, RESP_ERR); return; }
    if (read_all(fd, buf, fsize) != (ssize_t)fsize) {
        free(buf); (void)close(fd); send_status(cfd, RESP_ERR); return;
    }
    (void)close(fd);

    /* Raspuns: [status][dim_fisier][date] */
    send_status(cfd, RESP_OK);
    uint32_t fnet = htonl(fsize);
    write_all(cfd, &fnet, sizeof(fnet));
    write_all(cfd, buf, fsize);
    free(buf);
    (void)fprintf(stdout, "[inetds] Download OK: %s (%u octeti)\n", fname, fsize);
}

/* ---- Dispatcher: citeste opcode si deleaga ---- */
static int dispatch_client_request(int cfd, const char *ip)
{
    uint32_t hdr[2];
    if (read_all(cfd, hdr, sizeof(hdr)) != (ssize_t)sizeof(hdr)) return ERR_FAILURE;
    uint32_t opcode = ntohl(hdr[0]);
    uint32_t plen   = ntohl(hdr[1]);
    (void)fprintf(stdout, "[inetds] %s: opcode=%u payload=%u\n", ip, opcode, plen);
    if (plen > MAX_FILE_TRANSFER) return ERR_FAILURE;

    void *payload = NULL;
    if (plen > 0) {
        payload = malloc(plen);
        if (!payload) return ERR_FAILURE;
        if (read_all(cfd, payload, plen) != (ssize_t)plen) { free(payload); return ERR_FAILURE; }
    }
    switch (opcode) {
    case OPCODE_SPECTROGRAM: handle_spectrogram(cfd, payload, plen); break;
    case OPCODE_UPLOAD:      handle_upload(cfd, payload, plen);      break;
    case OPCODE_DOWNLOAD:    handle_download(cfd, payload, plen);    break;
    default: free(payload); return ERR_FAILURE;
    }
    free(payload);
    return ERR_SUCCESS;
}

/**
 * Bucla principala cu poll() - multiplexare conexiuni.
 * pollfd[0] = socket server, pollfd[1..N] = clienti conectati.
 */
int run_inet_raw_server(int port)
{
    if (port <= 0) port = INET_RAW_PORT;
    mkdir(DEFAULT_INPUT_DIR, DIR_PERMISSIONS);
    mkdir(DEFAULT_OUTPUT_DIR, DIR_PERMISSIONS);

    int sfd = socket(AF_INET, SOCK_STREAM, 0);
    if (sfd < 0) { perror("[inetds] socket"); return ERR_FAILURE; }
    int optv = SO_REUSEADDR_ON;
    setsockopt(sfd, SOL_SOCKET, SO_REUSEADDR, &optv, sizeof(optv));

    struct sockaddr_in addr;
    safe_bzero(&addr, sizeof(addr));
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = INADDR_ANY;
    addr.sin_port = htons((uint16_t)port);
    if (bind(sfd, (struct sockaddr *)&addr, sizeof(addr)) != 0) {
        perror("[inetds] bind"); (void)close(sfd); return ERR_FAILURE;
    }
    if (listen(sfd, INET_BACKLOG) != 0) {
        perror("[inetds] listen"); (void)close(sfd); return ERR_FAILURE;
    }
    (void)fprintf(stdout, "[inetds] Server TCP raw cu poll() pe portul %d\n", port);
    (void)signal(SIGPIPE, SIG_IGN);

    struct pollfd fds[MAX_POLL_CLIENTS + 1];
    char ips[MAX_POLL_CLIENTS + 1][INET_ADDR_BUF_SIZE];
    int nfds = 1;
    fds[0].fd = sfd; fds[0].events = POLLIN; fds[0].revents = 0;
    for (int i = 1; i <= MAX_POLL_CLIENTS; i++) { fds[i].fd = -1; fds[i].events = 0; ips[i][0] = '\0'; }

    for (;;) {
        int rdy = poll(fds, (nfds_t)nfds, POLL_TIMEOUT_MS);
        if (rdy < 0) { if (errno == EINTR) continue; perror("[inetds] poll"); break; }
        if (rdy == 0) { while (waitpid(-1, NULL, WNOHANG) > 0); continue; }

        /* Conexiune noua */
        if (fds[0].revents & POLLIN) {
            struct sockaddr_in ca; socklen_t al = sizeof(ca);
            int cfd = accept(sfd, (struct sockaddr *)&ca, &al);
            if (cfd >= 0) {
                int slot = -1;
                for (int i = 1; i <= MAX_POLL_CLIENTS; i++) { if (fds[i].fd == -1) { slot = i; break; } }
                if (slot == -1) { (void)close(cfd); }
                else {
                    fds[slot].fd = cfd; fds[slot].events = POLLIN; fds[slot].revents = 0;
                    inet_ntop(AF_INET, &ca.sin_addr, ips[slot], INET_ADDR_BUF_SIZE);
                    if (slot >= nfds) nfds = slot + 1;
                    (void)fprintf(stdout, "[inetds] Client nou: %s (slot %d)\n", ips[slot], slot);
                }
            }
        }

        /* Verificam clientii */
        for (int i = 1; i < nfds; i++) {
            if (fds[i].fd == -1) continue;
            if (fds[i].revents & (POLLHUP | POLLERR)) {
                (void)close(fds[i].fd); fds[i].fd = -1; continue;
            }
            if (fds[i].revents & POLLIN) {
                if (dispatch_client_request(fds[i].fd, ips[i]) != ERR_SUCCESS) {
                    (void)close(fds[i].fd); fds[i].fd = -1;
                }
            }
        }
        while (nfds > 1 && fds[nfds-1].fd == -1) nfds--;
        while (waitpid(-1, NULL, WNOHANG) > 0);
    }

    for (int i = 0; i < nfds; i++) { if (fds[i].fd >= 0) (void)close(fds[i].fd); }
    return ERR_SUCCESS;
}

/* ---- Punct de intrare principal ---- */
int main(int argc, char *argv[])
{
    int port = INET_RAW_PORT;
    if (argc > 1) port = atoi(argv[1]);
    if (port <= 0) port = INET_RAW_PORT;
    (void)fprintf(stdout, "[inetds2] Pornire server TCP raw pe portul %d\n", port);
    return run_inet_raw_server(port);
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,concurrency-mt-unsafe) */
