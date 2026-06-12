/**
 * @file server.c
 * @brief PCD T31 - Server SOAP cu coada de procesare async (Milestone 2)
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <signal.h>
#include <sys/stat.h>
#include <time.h>

#include "pcd_cli.h"
#include "pcd_soap.h"
#include "ServiciulVideoSpectrograma.nsmap"

#include "server.h"
#include "config_loader.h"
#include "jobqueue.h"
#include "inotifyds.h"
#include "util.h"

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,bugprone-easily-swappable-parameters,concurrency-mt-unsafe) */

server_config_t g_cfg;
job_queue_t     g_jobqueue;
static volatile sig_atomic_t g_running = SERVER_RUNNING;

#define EXIT_ERR_CONFIG 1
#define EXIT_ERR_USAGE  1
#define EXIT_ERR_QUEUE  1
#define SOAP_ACCEPT_TIMEOUT_SEC 1

static void sigterm_handler(int sig)
{
    (void)sig;
    g_running = 0;
    {
        const char msg[] = "\n[server] Shutdown semnaltat, astept finalizare...\n";
        (void)write(STDERR_FILENO, msg, sizeof(msg) - MSG_WRITE_RESERVE);
    }
}

static void print_usage(const char *prog)
{
    (void)fprintf(stderr,
        "Utilizare: %s [OPTIUNI]\n"
        "  -c FISIER  Cale catre fisierul de configurare (implicit: %s)\n"
        "  -p PORT    Port SOAP (suprascrie config)\n"
        "  -w N       Numar workeri pentru coada async (suprascrie config)\n"
        "  -v         Log verbos\n"
        "  -h         Acest help\n",
        prog, DEFAULT_CONFIG_PATH);
}

static int run_soap_server(struct soap *soap, const server_config_t *cfg)
{
    SOAP_SOCKET master;
    SOAP_SOCKET slave;

    master = soap_bind(soap, NULL, cfg->port, SOAP_BACKLOG);
    if (!soap_valid_socket(master)) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    (void)fprintf(stdout, "[server] SOAP listening on port %d (endpoint %s)\n",
            cfg->port, cfg->soap_endpoint);
    (void)fprintf(stdout, "[server] Mod: soap_serve in procesul principal "
            "(fork doar in DSP)\n");

    while (g_running) {
        slave = soap_accept(soap);
        if (!soap_valid_socket(slave)) {
            soap->error = SOAP_OK;
            continue;
        }

        if (soap_serve(soap) != SOAP_OK) {
            if (soap->error != SOAP_EOF && soap->error != SOAP_TCP_ERROR) {
                soap_print_fault(soap, stderr);
            }
        }
        soap_destroy(soap);
        soap_end(soap);
    }
    return ERR_SUCCESS;
}

int main(int argc, char *argv[])
{
    const char *cfg_path = DEFAULT_CONFIG_PATH;
    int port_override = 0;
    int workers_override = 0;
    int verbose = 0;
    int opt;

    /* safe: single-threaded CLI parsing */
    /* safe: single-threaded CLI parsing */
    while ((opt = getopt(argc, argv, "c:p:w:vh")) != GETOPT_DONE) {
        switch (opt) {
        case 'c':
            cfg_path = optarg;
            break;
        case 'p':
            port_override = safe_atoi(optarg);
            break;
        case 'w':
            workers_override = safe_atoi(optarg);
            break;
        case 'v':
            verbose = VERBOSE_ENABLED;
            break;
        case 'h':
            print_usage(argv[0]);
            return EXIT_SUCCESS;
        default:
            print_usage(argv[0]);
            return EXIT_ERR_USAGE;
        }
    }

    if (config_load(cfg_path, &g_cfg) != ERR_SUCCESS) {
        (void)fprintf(stderr, "[server] esec incarcare config: %s\n", cfg_path);
        return EXIT_ERR_CONFIG;
    }
    if (port_override > 0) {
        g_cfg.port = port_override;
    }
    if (workers_override > 0) {
        g_cfg.max_workers = workers_override;
    }

    if (verbose) {
        (void)fprintf(stdout, "[server] config=%s port=%d workers=%d log=%d\n",
                cfg_path, g_cfg.port, g_cfg.max_workers, g_cfg.log_level);
        (void)fprintf(stdout, "[server] input_dir=%s output_dir=%s\n",
                g_cfg.input_dir, g_cfg.output_dir);
    }

    mkdir(g_cfg.input_dir, DIR_PERMISSIONS);
    mkdir(g_cfg.output_dir, DIR_PERMISSIONS);

    struct sigaction sig_action;
    safe_bzero(&sig_action, sizeof(sig_action));
    sig_action.sa_handler = sigterm_handler;
    sigemptyset(&sig_action.sa_mask);
    (void)sigaction(SIGTERM, &sig_action, NULL);
    (void)sigaction(SIGINT, &sig_action, NULL);

    (void)signal(SIGPIPE, SIG_IGN);
    (void)signal(SIGCHLD, SIG_DFL);

    if (jobqueue_init(&g_jobqueue, g_cfg.max_workers) != ERR_SUCCESS) {
        (void)fprintf(stderr, "[server] jobqueue_init esuat\n");
        return EXIT_ERR_QUEUE;
    }
    (void)fprintf(stdout, "[server] Job queue: %d workeri\n", g_cfg.max_workers);

    /* --- Pornire fir INotify pentru monitorizarea directoarelor input/ si output/ --- */
    pthread_t inotify_tid;
    volatile int inotify_shutdown = 0;
    inotify_config_t inotify_cfg;
    safe_bzero(&inotify_cfg, sizeof(inotify_cfg));
    inotify_cfg.input_dir     = g_cfg.input_dir;
    inotify_cfg.output_dir    = g_cfg.output_dir;
    inotify_cfg.job_queue     = &g_jobqueue;
    inotify_cfg.shutdown_flag = &inotify_shutdown;
    inotify_cfg.callback      = NULL; /* fara callback suplimentar */
    inotify_cfg.callback_data = NULL;

    if (inotify_start(&inotify_cfg, &inotify_tid) == ERR_SUCCESS) {
        (void)fprintf(stdout, "[server] INotify: monitorizare activa pe %s si %s\n",
                g_cfg.input_dir, g_cfg.output_dir);
    } else {
        (void)fprintf(stderr, "[server] AVERTISMENT: INotify nu a pornit "
                "(monitorizarea fisierelor dezactivata)\n");
    }

    struct soap soap;
    soap_init(&soap);
    soap.send_timeout = SOAP_TIMEOUT_S;
    soap.recv_timeout = SOAP_TIMEOUT_S;
    soap.accept_timeout = SOAP_ACCEPT_TIMEOUT_SEC;
    soap.max_keep_alive = SOAP_MAX_KEEP_ALIVE;
    soap.recv_maxlength = SOAP_MAX_MSG_SIZE;

    int ret_code = run_soap_server(&soap, &g_cfg);

    (void)fprintf(stdout, "[server] Cleanup...\n");

    /* Semnalam oprirea firului INotify (g_running == 0 din SIGTERM/SIGINT) */
    inotify_shutdown = 1;
    inotify_stop(inotify_tid);

    soap_destroy(&soap);
    soap_end(&soap);
    soap_done(&soap);

    jobqueue_destroy(&g_jobqueue);
    config_free(&g_cfg);

    (void)fprintf(stdout, "[server] Terminat.\n");
    return (ret_code == ERR_SUCCESS) ? EXIT_SUCCESS : EXIT_FAILURE;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,bugprone-easily-swappable-parameters,concurrency-mt-unsafe) */
