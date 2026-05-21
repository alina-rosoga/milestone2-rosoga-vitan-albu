/**
 * @file jobqueue.h
 * @brief PCD T31 - Coada de procesare asincrona (Milestone 2)
 *
 * Implementeaza o coada FIFO thread-safe peste un pool de N threads.
 *
 * Fiecare job primeste un job ID (string UUID-style) si trece prin starile:
 *   QUEUED -> RUNNING -> { DONE | FAILED | CANCELLED }
 *
 * Statusul si rezultatul oricarui job pot fi interogate prin job ID, atat
 * timp cat job-ul nu a fost evacuat din istoric (cap configurabil).
 */

#ifndef JOBQUEUE_H
#define JOBQUEUE_H

#include <pthread.h>
#include <stdint.h>
#include <stddef.h>
#include "processing.h"

#define JOB_ID_LEN          37   /* UUID-like, "xxxxxxxx-...-xxxxxxxxxxxx\0" */
#define JOB_HISTORY_MAX     256
#define JOB_QUEUE_MAX       512

typedef enum {
    JOB_STATE_QUEUED    = 2,
    JOB_STATE_RUNNING   = 1,
    JOB_STATE_DONE      = 0,
    JOB_STATE_FAILED    = -1,
    JOB_STATE_CANCELLED = 3
} job_state_t;

typedef struct job_entry {
    char            job_id[JOB_ID_LEN];
    job_state_t     state;
    int             progress_percent;  /* 0..100, best-effort */
    proc_request_t  request;
    proc_result_t   result;
    struct job_entry *next;
} job_entry_t;

typedef struct {
    pthread_mutex_t lock;
    pthread_cond_t  cond_not_empty;
    pthread_cond_t  cond_not_full;

    job_entry_t   *queue_head;
    job_entry_t   *queue_tail;
    int            queue_size;

    job_entry_t   *history[JOB_HISTORY_MAX];
    int            history_head;
    int            history_count;

    pthread_t     *workers;
    int            n_workers;
    int            shutdown;

    int            stat_completed;
    int            stat_failed;
    int            stat_cancelled;
} job_queue_t;

/**
 * Initializeaza coada si porneste n_workers thread-uri worker.
 * @return 0 la succes, -1 la esec.
 */
int  jobqueue_init(job_queue_t *jqueue, int n_workers);

/**
 * Opreste workerii (asteapta finalizarea celor in lucru) si elibereaza memorie.
 */
void jobqueue_destroy(job_queue_t *jqueue);

/**
 * Adauga un job in coada. Genereaza job_id intern.
 * @param req    Cererea de procesare (copiata intern).
 * @param out_id Buffer >= JOB_ID_LEN, primeste id-ul generat.
 * @return 0 la succes, -1 la esec (coada plina sau alocare esuata).
 */
int  jobqueue_submit(job_queue_t *jqueue, const proc_request_t *req,
                     char out_id[JOB_ID_LEN]);

/**
 * Interogheaza statusul unui job dupa id.
 * @return 0 la succes (umple *state, *progress, *res daca state==DONE),
 *        -1 daca jobul nu este gasit.
 */
int  jobqueue_query(job_queue_t *jqueue, const char *job_id,
                    job_state_t *state, int *progress, proc_result_t *res);

/**
 * Cancel job by id. Daca este in coada -> cancelled. Daca este running, marcheaza
 * dar nu intrerupe brutal procesul curent (best-effort).
 * @return 0 la succes, -1 daca jobul nu exista sau este deja finalizat.
 */
int  jobqueue_cancel(job_queue_t *jqueue, const char *job_id);

typedef struct {
    int queued;
    int running;
    int completed;
    int failed;
    int cancelled;
    int worker_threads;
} job_queue_stats_t;

/**
 * Statistici totale coada.
 */
void jobqueue_stats(job_queue_t *jqueue, job_queue_stats_t *stats);

#endif /* JOBQUEUE_H */
