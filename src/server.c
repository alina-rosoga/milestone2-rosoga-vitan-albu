/**
 * PCD T31 - Server SOAP pentru analiza audio
 * 
 * Arhitectura:
 *   - Punct final de serviciu web SOAP (bazat pe gSOAP)
 *   - Configurație în timpul execuției via libconfig
 *   - Procesare audio/spectrograma cu LibrosaC
 *   - Procese copil creați cu fork pentru lucrul izolat
 *   - Apeluri sistem POSIX pentru operații cu fișiere (nu stdio)
 * 
 * Compilare: vezi Makefile
 * Utilizare: ./serverds [-c config.cfg] [-p port]
 */

#include <stdio.h>
/* pentru I/O standard */
#include <stdlib.h>
/* pentru memorie și utilitari */
#include <string.h>
/* pentru funcții cu șiruri */
#include <unistd.h>
/* pentru apeluri sistem POSIX */
#include <errno.h>
/* pentru gestionarea erorilor */
#include <signal.h>
/* pentru gestionarea semnalelor */
#include <sys/types.h>
/* pentru tipuri de date sistem */
#include <sys/stat.h>
/* pentru informații despre fișiere */
#include <sys/wait.h>
/* pentru așteptarea proceselor copil */
#include <fcntl.h>
/* pentru control de fișiere */
#include <getopt.h>

/* Bibliotecă de configurație */
#include <libconfig.h>
/* pentru încărcarea configurației din fișiere .cfg */

/* Anteturile generate de gSOAP */
#include "soapH.h"
/* pentru structurile și funcțiile generate de gSOAP */
#include "proto.nsmap"
/* pentru maparea namespace-urilor SOAP */

/* Anteturile proiectului */
#include "server.h"
/* pentru constantele și tipurile serverului */
#include "processing.h"
/* pentru funcțiile de procesare audio */
#include "config_loader.h"
/* pentru funcțiile de încărcare a configurației */

/* Starea globală a serverului */
static server_config_t g_cfg;
static volatile sig_atomic_t g_running=1;

/* Handler-ul semnalelor pentru oprire graciojsă */
static void sigterm_handler(int sig)
{
    (void)sig;
    g_running=0;
    /* write() este async-signal-safe (spre deosebire de printf) */
    const char msg[]="\n[server] Se oprește...\n";
    (void)write(STDERR_FILENO, msg, sizeof(msg) - 1);
}

/* Tipărește informații de utilizare */
static void print_usage(const char*prog)
{
    fprintf(stderr,
        "Utilizare: %s [OPȚIUNI]\n"
        "  -c FIȘIER  Cale către fișierul de configurație (implicit: server.cfg)\n"
        "  -p PORT    Port de asculare (suprascrie config-ul)\n"
        "  -v         Jurnal de consemnare detaliat\n"
        "  -h         Arată acest ajutor\n",
        prog);
}

/* Bucla principală de trimitere SOAP */
static int run_soap_server(struct soap*soap, const server_config_t*cfg)
{
    SOAP_SOCKET master, slave;

    master=soap_bind(soap, NULL, cfg->port, SOAP_BACKLOG);
    if (!soap_valid_socket(master)) {
        soap_print_fault(soap, stderr);
        return -1;
    }

    fprintf(stdout, "[server] Listening on port %d (SOAP endpoint: %s)\n",
            cfg->port, cfg->soap_endpoint);

    while (g_running) {
        slave=soap_accept(soap);
        if (!soap_valid_socket(slave)) {
            if (errno==EINTR) continue; /* interrupted by signal */
            soap_print_fault(soap, stderr);
            break;
        }

        /* Fork a child to handle each client request */
        pid_t pid=fork();
        if (pid < 0) {
            perror("[server] fork");
            soap_closesock(soap);
            continue;
        }

        if (pid==0) {
            /* Child process - handle this SOAP request */
            soap_serve(soap);
            soap_destroy(soap);
            soap_end(soap);
            soap_done(soap);
            exit(EXIT_SUCCESS);
        }

        /* Parent process */
        soap_closesock(soap);

        /* Reap zombie children (non-blocking) */
        while (waitpid(-1, NULL, WNOHANG) > 0)
            ;
    }

    /* Wait for all remaining children */
    while (wait(NULL) > 0)
        ;

    return 0;
}

int main(int argc, char*argv[])
{
    int opt;
    const char*cfg_path=DEFAULT_CONFIG_PATH;
    int port_override=0;
    int verbose=0;

    /* Parse command-line options */
    while ((opt=getopt(argc, argv, "c:p:vh"))!=-1) {
        switch (opt) {
        case 'c': cfg_path=optarg;            break;
        case 'p': port_override=atoi(optarg);      break;
        case 'v': verbose=1;                 break;
        case 'h': print_usage(argv[0]); return 0;
        default:  print_usage(argv[0]); return 1;
        }
    }

    /* Load configuration from file */
    if (config_load(cfg_path, &g_cfg)!=0) {
        fprintf(stderr, "[server] Failed to load config: %s\n", cfg_path);
        return 1;
    }

    if (port_override > 0)
        g_cfg.port=port_override;

    if (verbose) {
        fprintf(stdout, "[server] Config loaded from %s\n", cfg_path);
        fprintf(stdout, "[server] Port         : %d\n",   g_cfg.port);
        fprintf(stdout, "[server] Workers max  : %d\n",   g_cfg.max_workers);
        fprintf(stdout, "[server] Output dir   : %s\n",   g_cfg.output_dir);
        fprintf(stdout, "[server] SOAP endpoint: %s\n",   g_cfg.soap_endpoint);
    }

    /* Create output directory if needed */
    if (mkdir(g_cfg.output_dir, 0755)!=0 && errno!=EEXIST) {
        perror("[server] mkdir output_dir");
        return 1;
    }

    /* Setup signal handlers */
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler=sigterm_handler;
    sigemptyset(&sa.sa_mask);
    sigaction(SIGTERM, &sa, NULL);
    sigaction(SIGINT,  &sa, NULL);
    signal(SIGCHLD, SIG_DFL); /* Children become zombies until reaped */

    /* Initialize SOAP runtime */
    struct soap soap;
    soap_init(&soap);
    soap.send_timeout=SOAP_TIMEOUT_S;
    soap.recv_timeout=SOAP_TIMEOUT_S;
    soap.accept_timeout=1; /* 1s for responsive signal handling */
    soap.max_keep_alive=SOAP_MAX_KEEP_ALIVE;

    /* Run SOAP dispatch loop */
    int rc=run_soap_server(&soap, &g_cfg);

    /* Cleanup */
    soap_destroy(&soap);
    soap_end(&soap);
    soap_done(&soap);
    config_free(&g_cfg);

    fprintf(stdout, "[server] Exited cleanly.\n");
    return (rc==0) ? EXIT_SUCCESS : EXIT_FAILURE;
}

