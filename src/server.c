/**
 * @file server.c
 * @brief PCD T31 - Server SOAP cu coada de procesare async (Milestone 2)
 *
 * Arhitectura:
 *   - Endpoint SOAP (gSOAP) ascultand pe portul configurat
 *   - Configuratie runtime via libconfig (server.cfg)
 *   - Process pool: fiecare cerere SOAP este preluata intr-un proces copil
 *     creat cu fork() -> izolare la crash
 *   - Thread pool: pe langa procesarea sincrona, exista o coada interna
 *     (jobqueue) cu N workeri pentru job-uri async (analyzeAudio cu async=1)
 *   - Operatii admin (intretinere) prin acelasi endpoint SOAP
 *
 * Apeluri sistem POSIX: write, open, close, fork, waitpid, sigaction.
 *
 * CLI: ./serverds [-c cfg] [-p port] [-w workers] [-v] [-h]
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <signal.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <fcntl.h>
#include <getopt.h>
#include <time.h>

#include <libconfig.h>

#include "soapH.h"
#include "ServiciulVideoSpectrograma.nsmap"

#include "server.h"
#include "processing.h"
#include "config_loader.h"
#include "jobqueue.h"

/* ---- Stare globala ---------------------------------------- */
server_config_t g_cfg;
job_queue_t     g_jobqueue;
static volatile sig_atomic_t g_running = 1;

/* ---- Signal handler --------------------------------------- */
static void sigterm_handler(int sig)
{
    (void)sig;
    g_running = 0;
    const char msg[] = "\n[server] Shutdown semnaltat, astept finalizare...\n";
    (void)write(STDERR_FILENO, msg, sizeof(msg) - 1);
}

/* ---- Usage ------------------------------------------------ */
static void print_usage(const char *prog)
{
    fprintf(stderr,
        "Utilizare: %s [OPTIUNI]\n"
        "  -c FISIER  Cale catre fisierul de configurare (implicit: %s)\n"
        "  -p PORT    Port SOAP (suprascrie config)\n"
        "  -w N       Numar workeri pentru coada async (suprascrie config)\n"
        "  -v         Log verbos\n"
        "  -h         Acest help\n",
        prog, DEFAULT_CONFIG_PATH);
}

/* ---- Bucla SOAP cu fork() per request --------------------- */
static int run_soap_server(struct soap *soap, const server_config_t *cfg)
{
    SOAP_SOCKET master, slave;

    master = soap_bind(soap, NULL, cfg->port, SOAP_BACKLOG);
    if (!soap_valid_socket(master)) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    fprintf(stdout, "[server] SOAP listening on port %d (endpoint %s)\n",
            cfg->port, cfg->soap_endpoint);

    while (g_running) {
        slave = soap_accept(soap);
        if (!soap_valid_socket(slave)) {
            /* Timeout / EINTR / EAGAIN: continuam. Resetam eroarea SOAP. */
            soap->error = SOAP_OK;
            continue;
        }
        pid_t pid = fork();
        if (pid < 0) {
            perror("[server] fork");
            soap_closesock(soap);
            continue;
        }
        if (pid == 0) {
            /* COPIL: serveste o singura cerere si iese */
            soap_serve(soap);
            soap_destroy(soap);
            soap_end(soap);
            soap_done(soap);
            _exit(EXIT_SUCCESS);
        }
        /* PARINTE */
        soap_closesock(soap);
        while (waitpid(-1, NULL, WNOHANG) > 0) ;
    }
    while (wait(NULL) > 0) ;
    return 0;
}

/* ---- main() ----------------------------------------------- */
int main(int argc, char *argv[])
{
    const char *cfg_path = DEFAULT_CONFIG_PATH;
    int port_override = 0;
    int workers_override = 0;
    int verbose = 0;
    int opt;

    while ((opt = getopt(argc, argv, "c:p:w:vh")) != -1) {
        switch (opt) {
        case 'c': cfg_path        = optarg;       break;
        case 'p': port_override   = atoi(optarg); break;
        case 'w': workers_override= atoi(optarg); break;
        case 'v': verbose         = 1;            break;
        case 'h': print_usage(argv[0]); return 0;
        default:  print_usage(argv[0]); return 1;
        }
    }

    if (config_load(cfg_path, &g_cfg) != 0) {
        fprintf(stderr, "[server] esec incarcare config: %s\n", cfg_path);
        return 1;
    }
    if (port_override > 0)    g_cfg.port        = port_override;
    if (workers_override > 0) g_cfg.max_workers = workers_override;

    if (verbose) {
        fprintf(stdout, "[server] config=%s port=%d workers=%d log=%d\n",
                cfg_path, g_cfg.port, g_cfg.max_workers, g_cfg.log_level);
        fprintf(stdout, "[server] input_dir=%s output_dir=%s\n",
                g_cfg.input_dir, g_cfg.output_dir);
    }

    /* Creeaza directoarele de I/O */
    mkdir(g_cfg.input_dir,  0755);
    mkdir(g_cfg.output_dir, 0755);

    /* Signal handlers */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = sigterm_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT,  &sa, NULL);

    /* SIGPIPE -> ignore (clientul poate inchide socket-ul brusc) */
    signal(SIGPIPE, SIG_IGN);
    signal(SIGCHLD, SIG_DFL);

    /* Initializare coada de procesare async */
    if (jobqueue_init(&g_jobqueue, g_cfg.max_workers) != 0) {
        fprintf(stderr, "[server] jobqueue_init esuat\n");
        return 1;
    }
    fprintf(stdout, "[server] Job queue: %d workeri\n", g_cfg.max_workers);

    /* SOAP runtime */
    struct soap soap;
    soap_init(&soap);
    soap.send_timeout    = SOAP_TIMEOUT_S;
    soap.recv_timeout    = SOAP_TIMEOUT_S;
    soap.accept_timeout  = 1;
    soap.max_keep_alive  = SOAP_MAX_KEEP_ALIVE;
    /* gSOAP variabilele de limita sunt size_t; setam pe ambele cai */
    soap.recv_maxlength  = (size_t)SOAP_MAX_MSG_SIZE;

    int rc = run_soap_server(&soap, &g_cfg);

    fprintf(stdout, "[server] Cleanup...\n");
    soap_destroy(&soap);
    soap_end(&soap);
    soap_done(&soap);

    jobqueue_destroy(&g_jobqueue);
    config_free(&g_cfg);

    fprintf(stdout, "[server] Terminat.\n");
    return (rc == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
