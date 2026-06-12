/**
 * @file inetsample2.c
 * @brief PCD T31 - Client TCP brut cu opcode-uri (spectrograma/upload/download)
 *
 * Protocolul binar: [4B opcode][4B payload_len][payload]
 * Utilizare:
 *   ./inetsample2 [-h host] [-p port] spectrogram -f audio.wav
 *   ./inetsample2 [-h host] [-p port] upload -f fisier.wav
 *   ./inetsample2 [-h host] [-p port] download -f fisier.bin [-o local.bin]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <getopt.h>
#include <arpa/inet.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <netdb.h>
#include <fcntl.h>

#include "processing.h"
#include "sclient.h"
#include "server.h"
#include "util.h"

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,concurrency-mt-unsafe) */

#define ENV_RAW_SERVER     "PCD_RAW_SERVER"
#define ENV_RAW_PORT       "PCD_RAW_PORT"
#define OPCODE_SPECTROGRAM 0
#define OPCODE_UPLOAD      1
#define OPCODE_DOWNLOAD    2
#define FILENAME_FIELD_LEN 256
#define MAX_FILE_TRANSFER  (128UL * 1024UL * 1024UL)

/* Citeste exact len octeti */
static ssize_t read_all(int fd, void *buf, size_t len)
{
    char *p = (char *)buf;
    size_t r = len;
    while (r > 0) {
        ssize_t n = read(fd, p, r);
        if (n <= 0) return (ssize_t)(len - r);
        p += n; r -= (size_t)n;
    }
    return (ssize_t)len;
}

/* Scrie exact len octeti */
static ssize_t write_all(int fd, const void *buf, size_t len)
{
    const char *p = (const char *)buf;
    size_t r = len;
    while (r > 0) {
        ssize_t n = write(fd, p, r);
        if (n < 0) return -1;
        p += n; r -= (size_t)n;
    }
    return (ssize_t)len;
}

/* Conectare TCP la server */
static int connect_to_server(const char *host, int port)
{
    struct addrinfo hints, *ai;
    memset(&hints, 0, sizeof(hints));
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    char ps[8];
    snprintf(ps, sizeof(ps), "%d", port);
    if (getaddrinfo(host, ps, &hints, &ai) != 0) { perror("getaddrinfo"); return -1; }
    int fd = socket(ai->ai_family, ai->ai_socktype, ai->ai_protocol);
    if (fd < 0) { perror("socket"); freeaddrinfo(ai); return -1; }
    if (connect(fd, ai->ai_addr, ai->ai_addrlen) != 0) {
        perror("connect"); close(fd); freeaddrinfo(ai); return -1;
    }
    freeaddrinfo(ai);
    return fd;
}

/* Trimite antet protocol: [opcode][payload_len] */
static int send_header(int fd, uint32_t opcode, uint32_t plen)
{
    uint32_t h[2] = { htonl(opcode), htonl(plen) };
    return (write_all(fd, h, sizeof(h)) == (ssize_t)sizeof(h)) ? 0 : -1;
}

static const char *base_name(const char *path)
{
    const char *p = strrchr(path, '/');
    return p ? p + 1 : path;
}

/* API public - spectrograma cu opcode 0 */
int raw_client_call(const char *host, int port,
                    const proc_request_t *req, proc_result_t *res)
{
    int fd = connect_to_server(host, port);
    if (fd < 0) return -1;
    if (send_header(fd, OPCODE_SPECTROGRAM, (uint32_t)sizeof(proc_request_t)) != 0) {
        close(fd); return -1;
    }
    write_all(fd, req, sizeof(*req));

    uint32_t rlen_net = 0;
    if (read_all(fd, &rlen_net, sizeof(rlen_net)) != sizeof(rlen_net)) {
        close(fd); return -1;
    }
    if (ntohl(rlen_net) != sizeof(proc_result_t)) { close(fd); return -1; }

    memset(res, 0, sizeof(*res));
    read_all(fd, res, sizeof(*res));
    close(fd);
    return 0;
}

/* Upload fisier cu opcode 1 */
static int raw_upload(const char *host, int port, const char *local_path)
{
    struct stat st;
    if (stat(local_path, &st) != 0) { perror("stat"); return -1; }
    size_t fsize = (size_t)st.st_size;
    if (fsize > MAX_FILE_TRANSFER) { fprintf(stderr, "Prea mare\n"); return -1; }

    int lfd = open(local_path, O_RDONLY);
    if (lfd < 0) { perror("open"); return -1; }
    unsigned char *buf = (unsigned char *)malloc(fsize);
    if (!buf) { close(lfd); return -1; }
    read_all(lfd, buf, fsize);
    close(lfd);

    int fd = connect_to_server(host, port);
    if (fd < 0) { free(buf); return -1; }

    uint32_t plen = FILENAME_FIELD_LEN + (uint32_t)fsize;
    if (send_header(fd, OPCODE_UPLOAD, plen) != 0) { free(buf); close(fd); return -1; }

    char fn[FILENAME_FIELD_LEN];
    memset(fn, 0, sizeof(fn));
    safe_strncpy(fn, base_name(local_path), FILENAME_FIELD_LEN);
    write_all(fd, fn, FILENAME_FIELD_LEN);
    write_all(fd, buf, fsize);
    free(buf);

    int32_t snet = 0;
    read_all(fd, &snet, sizeof(snet));
    close(fd);
    int32_t status = (int32_t)ntohl((uint32_t)snet);
    fprintf(stdout, "[raw] Upload %s: %s (%zu octeti)\n",
            status == 0 ? "OK" : "ESEC", base_name(local_path), fsize);
    return status;
}

/* Download fisier cu opcode 2 */
static int raw_download(const char *host, int port,
                        const char *remote, const char *local_out)
{
    int fd = connect_to_server(host, port);
    if (fd < 0) return -1;

    if (send_header(fd, OPCODE_DOWNLOAD, FILENAME_FIELD_LEN) != 0) { close(fd); return -1; }
    char fn[FILENAME_FIELD_LEN];
    memset(fn, 0, sizeof(fn));
    safe_strncpy(fn, remote, FILENAME_FIELD_LEN);
    write_all(fd, fn, FILENAME_FIELD_LEN);

    int32_t snet = 0;
    read_all(fd, &snet, sizeof(snet));
    if ((int32_t)ntohl((uint32_t)snet) != 0) {
        fprintf(stderr, "[raw] Download ESEC: fisier negasit\n");
        close(fd); return -1;
    }

    uint32_t fnet = 0;
    read_all(fd, &fnet, sizeof(fnet));
    uint32_t fsize = ntohl(fnet);

    unsigned char *buf = (unsigned char *)malloc(fsize);
    if (!buf) { close(fd); return -1; }
    read_all(fd, buf, fsize);
    close(fd);

    int lfd = open(local_out, O_WRONLY | O_CREAT | O_TRUNC, FILE_PERMISSIONS);
    if (lfd < 0) { free(buf); return -1; }
    write_all(lfd, buf, fsize);
    close(lfd);
    free(buf);
    fprintf(stdout, "[raw] Download OK: %s -> %s (%u octeti)\n", remote, local_out, fsize);
    return 0;
}

/* Afisare rezultat procesare */
void print_proc_result(const proc_result_t *res)
{
    fprintf(stdout, "\n--- Rezultat procesare ---\n");
    fprintf(stdout, "  status     : %d\n",    res->status);
    fprintf(stdout, "  mesaj      : %s\n",    res->error_msg);
    fprintf(stdout, "  fisier     : %s\n",    res->output_path);
    fprintf(stdout, "  rata esant.: %d Hz\n", res->sample_rate);
    fprintf(stdout, "  nr esant.  : %d\n",    res->n_samples);
    fprintf(stdout, "  durata     : %.2f s\n", res->duration_s);
    fprintf(stdout, "  benzi mel  : %d\n",    res->n_mels);
    fprintf(stdout, "  cadre      : %d\n",    res->n_frames);
}

static void usage(const char *prog)
{
    fprintf(stderr,
        "Utilizare: %s [-h host] [-p port] <comanda> [optiuni]\n"
        "Comenzi: spectrogram -f <wav>, upload -f <fisier>, download -f <remote> [-o local]\n"
        "Env: %s, %s\n", prog, ENV_RAW_SERVER, ENV_RAW_PORT);
}

int main(int argc, char *argv[])
{
    const char *host = getenv(ENV_RAW_SERVER);
    if (!host) host = "127.0.0.1";
    const char *pe = getenv(ENV_RAW_PORT);
    int port = pe ? atoi(pe) : 9090;
    const char *fp = NULL, *op = NULL;
    int n_mels = DEFAULT_N_MELS, sr = DEFAULT_SR;

    int opt;
    while ((opt = getopt(argc, argv, "+h:p:f:o:m:r:?")) != -1) {
        switch (opt) {
        case 'h': host = optarg; break;
        case 'p': port = atoi(optarg); break;
        case 'f': fp = optarg; break;
        case 'o': op = optarg; break;
        case 'm': n_mels = atoi(optarg); break;
        case 'r': sr = atoi(optarg); break;
        default: usage(argv[0]); return 1;
        }
    }
    if (optind >= argc) { usage(argv[0]); return 1; }
    const char *cmd = argv[optind];

    /* Parsam optiunile de dupa comanda (ex: upload -f fisier) */
    optind++;
    while ((opt = getopt(argc, argv, "f:o:m:r:")) != -1) {
        switch (opt) {
        case 'f': fp = optarg; break;
        case 'o': op = optarg; break;
        case 'm': n_mels = atoi(optarg); break;
        case 'r': sr = atoi(optarg); break;
        default: break;
        }
    }

    if (strcmp(cmd, "spectrogram") == 0) {
        if (!fp) { fprintf(stderr, "-f obligatoriu\n"); return 1; }
        proc_request_t req;
        memset(&req, 0, sizeof(req));
        strncpy(req.input_path, fp, MAX_PATH_LEN - 1);
        snprintf(req.output_path, MAX_PATH_LEN, "./output/raw_%d.bin", (int)getpid());
        req.target_sr = sr; req.n_mels = n_mels;
        req.n_fft = DEFAULT_N_FFT; req.hop_length = DEFAULT_HOP_LENGTH;
        proc_result_t res;
        if (raw_client_call(host, port, &req, &res) != 0) return 1;
        print_proc_result(&res);
        return res.status == 0 ? 0 : 1;
    } else if (strcmp(cmd, "upload") == 0) {
        if (!fp) { fprintf(stderr, "-f obligatoriu\n"); return 1; }
        return raw_upload(host, port, fp) == 0 ? 0 : 1;
    } else if (strcmp(cmd, "download") == 0) {
        if (!fp) { fprintf(stderr, "-f obligatoriu\n"); return 1; }
        return raw_download(host, port, fp, op ? op : fp) == 0 ? 0 : 1;
    }
    fprintf(stderr, "Comanda necunoscuta: %s\n", cmd);
    return 1;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,concurrency-mt-unsafe) */
