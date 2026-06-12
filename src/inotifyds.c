/**
 * @file inotifyds.c
 * @brief PCD T31 - Monitorizare inotify pe directoarele input/ si output/
 *
 * Acest modul implementeaza un fir dedicat care foloseste mecanismul
 * Linux inotify(7) pentru a detecta si raporta in timp real evenimentele
 * de sistem de fisiere din directoarele de lucru ale serverului.
 *
 * Evenimentele monitorizate (acoperire completa):
 *   - IN_CREATE      : un fisier nou a fost creat
 *   - IN_CLOSE_WRITE : un fisier a fost inchis dupa scriere (upload complet)
 *   - IN_DELETE       : un fisier a fost sters
 *   - IN_MOVED_TO    : un fisier a fost mutat in directorul monitorizat
 *
 * Integrare cu sistemul:
 *   - Logheaza fiecare eveniment la stdout cu timestamp si directorul sursa
 *   - La IN_CLOSE_WRITE pe output/ cu prefix "spec_" -> logheaza finalizarea
 *     procesarii (notificare ca rezultatul este disponibil)
 *   - La IN_CREATE pe input/ -> logheaza primirea unui fisier nou de la client
 *   - Suporta callback extern pentru extensibilitate
 *
 * Firul se opreste curat cand flag-ul de shutdown este setat.
 * Foloseste poll() pe descriptorul inotify cu timeout pentru a verifica
 * periodic flag-ul de shutdown (evitam blocarea infinita in read()).
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <pthread.h>
#include <poll.h>
#include <time.h>
#include <sys/inotify.h>

#include "inotifyds.h"
#include "server.h"
#include "util.h"

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,concurrency-mt-unsafe) */

/* ============================================================ */
/*  Constante                                                    */
/* ============================================================ */

/** Dimensiunea buffer-ului pentru citirea evenimentelor inotify */
#define INOTIFY_BUF_SIZE   4096

/** Timeout poll in milisecunde (pentru verificarea flag-ului shutdown) */
#define INOTIFY_POLL_MS    500

/** Masca de evenimente monitorizate - acoperire completa */
#define INOTIFY_WATCH_MASK (IN_CREATE | IN_CLOSE_WRITE | IN_DELETE | IN_MOVED_TO)

/** Prefixul fisierelor de spectrograma generate */
#define SPEC_FILE_PREFIX   "spec_"

/* ============================================================ */
/*  Structura interna a firului inotify                           */
/* ============================================================ */

typedef struct {
    inotify_config_t config;    /**< copia configuratiei */
    int              inotify_fd; /**< descriptorul inotify */
    int              wd_input;   /**< watch descriptor pentru input/ */
    int              wd_output;  /**< watch descriptor pentru output/ */
} inotify_ctx_t;

/* ============================================================ */
/*  Utilitare - timestamp pentru logare                           */
/* ============================================================ */

static const char *timestamp_str(void)
{
    static char buf[TIMESTAMP_BUF_SIZE];
    time_t now = time(NULL);
    struct tm tm_info;
    localtime_r(&now, &tm_info);
    (void)strftime(buf, sizeof(buf), "%H:%M:%S", &tm_info);
    return buf;
}

/* ============================================================ */
/*  Conversie masca inotify -> text descriptiv                    */
/* ============================================================ */

/**
 * Returneaza un string descriptiv pentru masca de eveniment inotify.
 * Folosit pentru logarea lizibila a evenimentelor.
 */
static const char *mask_to_str(uint32_t mask)
{
    if (mask & IN_CREATE)       { return "CREAT"; }
    if (mask & IN_CLOSE_WRITE)  { return "SCRIS_COMPLET"; }
    if (mask & IN_DELETE)       { return "STERS"; }
    if (mask & IN_MOVED_TO)    { return "MUTAT_AICI"; }
    return "NECUNOSCUT";
}

/* ============================================================ */
/*  Procesarea unui eveniment inotify                             */
/* ============================================================ */

/**
 * Proceseaza un singur eveniment inotify:
 *   - Determina directorul sursa (input/ sau output/)
 *   - Logheaza evenimentul cu timestamp, director si tip
 *   - Notifica la finalizarea procesarii (spec_ in output/)
 *   - Notifica la primirea fisierelor noi in input/
 *   - Apeleaza callback-ul extern daca este setat
 */
static void process_event(const inotify_ctx_t *ctx,
                          const struct inotify_event *event)
{
    /* Ignoram evenimentele pentru directoare (ne intereseaza doar fisiere) */
    if (event->mask & IN_ISDIR) {
        return;
    }

    /* Ignoram evenimentele fara nume de fisier */
    if (event->len == 0) {
        return;
    }

    /* Determinam directorul sursa pe baza watch descriptor-ului */
    const char *dir_name = "?";
    const char *dir_path = NULL;

    if (event->wd == ctx->wd_input) {
        dir_name = "input";
        dir_path = ctx->config.input_dir;
    } else if (event->wd == ctx->wd_output) {
        dir_name = "output";
        dir_path = ctx->config.output_dir;
    }

    /* Logam evenimentul: [timestamp][INOTIFY] director: tip - fisier */
    (void)fprintf(stdout, "[%s][INOTIFY] %s: %s - %s\n",
            timestamp_str(), dir_name, mask_to_str(event->mask), event->name);

    /* === Notificare la primirea fisierelor noi in input/ === */
    if (event->wd == ctx->wd_input && (event->mask & IN_CLOSE_WRITE)) {
        (void)fprintf(stdout, "[%s][INOTIFY] Fisier nou disponibil in input/: %s "
                "(upload finalizat, gata de procesare)\n",
                timestamp_str(), event->name);
    }

    /* === Notificare la crearea rezultatelor in output/ === */
    if (event->wd == ctx->wd_output && (event->mask & IN_CLOSE_WRITE)) {
        (void)fprintf(stdout, "[%s][INOTIFY] Rezultat nou in output/: %s "
                "(procesare finalizata, disponibil pentru descarcare)\n",
                timestamp_str(), event->name);

        /* Daca fisierul are prefixul "spec_", e un rezultat de spectrograma */
        if (strncmp(event->name, SPEC_FILE_PREFIX, strlen(SPEC_FILE_PREFIX)) == 0) {
            (void)fprintf(stdout, "[%s][INOTIFY] Spectrograma generata: %s "
                    "(clientul poate descarca rezultatul)\n",
                    timestamp_str(), event->name);
        }
    }

    /* === Notificare la stergerea fisierelor === */
    if (event->mask & IN_DELETE) {
        (void)fprintf(stdout, "[%s][INOTIFY] Fisier sters din %s/: %s\n",
                timestamp_str(), dir_name, event->name);
    }

    /* === Notificare la mutarea fisierelor in director === */
    if (event->mask & IN_MOVED_TO) {
        (void)fprintf(stdout, "[%s][INOTIFY] Fisier mutat in %s/: %s\n",
                timestamp_str(), dir_name, event->name);
    }

    /* Apelam callback-ul extern daca este configurat */
    if (ctx->config.callback != NULL) {
        ctx->config.callback(dir_path, event->name, event->mask,
                             ctx->config.callback_data);
    }
}

/* ============================================================ */
/*  Functia principala a firului inotify                          */
/* ============================================================ */

/**
 * Bucla principala a firului de monitorizare inotify.
 *
 * Algoritmul:
 *   1. Folosim poll() pe descriptorul inotify cu timeout INOTIFY_POLL_MS
 *   2. Daca poll() returneaza POLLIN -> citim evenimentele cu read()
 *   3. Parsam buffer-ul de evenimente si procesam fiecare eveniment
 *   4. La fiecare iteratie verificam flag-ul de shutdown
 *   5. La shutdown -> iesim curat din bucla
 */
static void *inotify_thread_main(void *arg)
{
    inotify_ctx_t *ctx = (inotify_ctx_t *)arg;

    (void)fprintf(stdout, "[%s][INOTIFY] Fir monitorizare pornit\n", timestamp_str());
    (void)fprintf(stdout, "[%s][INOTIFY] Monitorizez: %s (input), %s (output)\n",
            timestamp_str(), ctx->config.input_dir, ctx->config.output_dir);
    (void)fprintf(stdout, "[%s][INOTIFY] Evenimente: CREATE, CLOSE_WRITE, DELETE, MOVED_TO\n",
            timestamp_str());

    /* Buffer pentru citirea evenimentelor inotify */
    char buf[INOTIFY_BUF_SIZE]
        __attribute__((aligned(__alignof__(struct inotify_event))));

    /* Structura poll pentru asteptare cu timeout */
    struct pollfd pfd;
    pfd.fd = ctx->inotify_fd;
    pfd.events = POLLIN;

    /* Bucla principala - ruleaza pana la setarea flag-ului shutdown */
    while (ctx->config.shutdown_flag == NULL || !(*ctx->config.shutdown_flag)) {
        pfd.revents = 0;
        int ret = poll(&pfd, 1, INOTIFY_POLL_MS);

        if (ret < 0) {
            if (errno == EINTR) {
                continue; /* Intrerupt de semnal, reluam */
            }
            perror("[INOTIFY] poll");
            break;
        }

        if (ret == 0) {
            continue; /* Timeout - verificam flag-ul shutdown si reluam */
        }

        /* Avem evenimente de citit */
        if (pfd.revents & POLLIN) {
            ssize_t len = read(ctx->inotify_fd, buf, sizeof(buf));
            if (len < 0) {
                if (errno == EINTR) {
                    continue;
                }
                perror("[INOTIFY] read");
                break;
            }

            /* Parsam toate evenimentele din buffer */
            const char *ptr = buf;
            while (ptr < buf + len) {
                const struct inotify_event *event =
                    (const struct inotify_event *)ptr;

                process_event(ctx, event);

                /* Avansam la urmatorul eveniment din buffer */
                ptr += sizeof(struct inotify_event) + event->len;
            }
        }
    }

    (void)fprintf(stdout, "[%s][INOTIFY] Fir monitorizare oprit\n", timestamp_str());

    /* Curatare: eliminam watch-urile si inchidem descriptorul inotify */
    if (ctx->wd_input >= 0) {
        inotify_rm_watch(ctx->inotify_fd, ctx->wd_input);
    }
    if (ctx->wd_output >= 0) {
        inotify_rm_watch(ctx->inotify_fd, ctx->wd_output);
    }
    (void)close(ctx->inotify_fd);
    free(ctx);
    return NULL;
}

/* ============================================================ */
/*  API public - pornire si oprire fir inotify                    */
/* ============================================================ */

/**
 * Porneste firul de monitorizare inotify.
 *
 * Pasi:
 *   1. Cream descriptorul inotify cu inotify_init1(IN_NONBLOCK)
 *   2. Adaugam watch pe input/ si output/ cu masca completa
 *   3. Lansam firul dedicat cu pthread_create
 *
 * @param config  Configuratia (pointerii trebuie sa ramana valizi)
 * @param out_tid Primeste ID-ul firului creat
 * @return 0 la succes, -1 la eroare
 */
int inotify_start(const inotify_config_t *config, pthread_t *out_tid)
{
    if (config == NULL || out_tid == NULL) {
        return ERR_FAILURE;
    }

    /* Alocam contextul intern al firului */
    inotify_ctx_t *ctx = (inotify_ctx_t *)calloc(1, sizeof(*ctx));
    if (ctx == NULL) {
        perror("[INOTIFY] calloc");
        return ERR_FAILURE;
    }
    ctx->config = *config;

    /* Cream instanta inotify (non-blocanta pentru compatibilitate cu poll) */
    ctx->inotify_fd = inotify_init1(IN_NONBLOCK);
    if (ctx->inotify_fd < 0) {
        perror("[INOTIFY] inotify_init1");
        free(ctx);
        return ERR_FAILURE;
    }

    /* Adaugam watch pe directorul input/ */
    ctx->wd_input = inotify_add_watch(ctx->inotify_fd,
                                       config->input_dir,
                                       INOTIFY_WATCH_MASK);
    if (ctx->wd_input < 0) {
        (void)fprintf(stderr, "[INOTIFY] Eroare watch pe %s: %s\n",
                config->input_dir, strerror(errno));
        (void)close(ctx->inotify_fd);
        free(ctx);
        return ERR_FAILURE;
    }

    /* Adaugam watch pe directorul output/ */
    ctx->wd_output = inotify_add_watch(ctx->inotify_fd,
                                        config->output_dir,
                                        INOTIFY_WATCH_MASK);
    if (ctx->wd_output < 0) {
        (void)fprintf(stderr, "[INOTIFY] Eroare watch pe %s: %s\n",
                config->output_dir, strerror(errno));
        inotify_rm_watch(ctx->inotify_fd, ctx->wd_input);
        (void)close(ctx->inotify_fd);
        free(ctx);
        return ERR_FAILURE;
    }

    /* Lansam firul dedicat de monitorizare */
    if (pthread_create(out_tid, NULL, inotify_thread_main, ctx) != 0) {
        perror("[INOTIFY] pthread_create");
        inotify_rm_watch(ctx->inotify_fd, ctx->wd_input);
        inotify_rm_watch(ctx->inotify_fd, ctx->wd_output);
        (void)close(ctx->inotify_fd);
        free(ctx);
        return ERR_FAILURE;
    }

    return ERR_SUCCESS;
}

/**
 * Opreste firul de monitorizare inotify si asteapta terminarea lui.
 * Flag-ul de shutdown trebuie sa fi fost deja setat de apelant.
 *
 * @param tid ID-ul firului returnat de inotify_start()
 */
void inotify_stop(pthread_t tid)
{
    (void)pthread_join(tid, NULL);
    (void)fprintf(stdout, "[INOTIFY] Fir monitorizare terminat si curatat\n");
}

/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,concurrency-mt-unsafe) */
