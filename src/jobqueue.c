/**
 * @file jobqueue.c
 * @brief PCD T31 - Coada de procesare asincrona (Milestone 2)
 *
 * Pool de threads peste o coada FIFO, sincronizat cu mutex + 2 cond.
 * Workerii apeleaza process_spectrogram() pentru fiecare job.
 *
 * Istoricul recent (ultimele JOB_HISTORY_MAX joburi) este pastrat pentru
 * interogarea statusului prin job_id.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#include "jobqueue.h"
#include "processing.h"

/* ----------------------------------------------------------- */
/*  Utilitar: generator id de tip UUIDv4-light                 */
/* ----------------------------------------------------------- */
static void gen_job_id(char out[JOB_ID_LEN])
{
    static const char hex[] = "0123456789abcdef";
    unsigned int seed = (unsigned int)(time(NULL) ^ (unsigned long)pthread_self());
    int p = 0;
    for (int i = 0; i < 8; i++)  out[p++] = hex[rand_r(&seed) & 0xF];
    out[p++] = '-';
    for (int i = 0; i < 4; i++)  out[p++] = hex[rand_r(&seed) & 0xF];
    out[p++] = '-';
    for (int i = 0; i < 4; i++)  out[p++] = hex[rand_r(&seed) & 0xF];
    out[p++] = '-';
    for (int i = 0; i < 4; i++)  out[p++] = hex[rand_r(&seed) & 0xF];
    out[p++] = '-';
    for (int i = 0; i < 12; i++) out[p++] = hex[rand_r(&seed) & 0xF];
    out[p]   = '\0';
}

/* ----------------------------------------------------------- */
/*  Cautare in istoric (mutex tinut de apelant)                */
/* ----------------------------------------------------------- */
static job_entry_t *find_in_history_locked(job_queue_t *q, const char *id)
{
    for (int i = 0; i < q->history_count; i++) {
        if (q->history[i] && strcmp(q->history[i]->job_id, id) == 0)
            return q->history[i];
    }
    return NULL;
}

/* Adauga in istoric, evacuand cel mai vechi daca-i plin. */
static void push_history_locked(job_queue_t *q, job_entry_t *e)
{
    if (q->history_count < JOB_HISTORY_MAX) {
        q->history[q->history_count++] = e;
        return;
    }
    /* evacuam slot-ul history_head (round-robin) */
    free(q->history[q->history_head]);
    q->history[q->history_head] = e;
    q->history_head = (q->history_head + 1) % JOB_HISTORY_MAX;
}

/* ----------------------------------------------------------- */
/*  Worker thread main                                          */
/* ----------------------------------------------------------- */
static void *worker_main(void *arg)
{
    job_queue_t *q = (job_queue_t *)arg;

    for (;;) {
        pthread_mutex_lock(&q->lock);
        while (!q->shutdown && q->queue_size == 0)
            pthread_cond_wait(&q->cond_not_empty, &q->lock);

        if (q->shutdown && q->queue_size == 0) {
            pthread_mutex_unlock(&q->lock);
            break;
        }

        /* Dequeue */
        job_entry_t *e = q->queue_head;
        q->queue_head = e->next;
        if (!q->queue_head) q->queue_tail = NULL;
        q->queue_size--;
        pthread_cond_signal(&q->cond_not_full);

        /* Daca a fost intre timp cancelled, sarim peste */
        if (e->state == JOB_STATE_CANCELLED) {
            q->stat_cancelled++;
            pthread_mutex_unlock(&q->lock);
            continue;
        }

        e->state = JOB_STATE_RUNNING;
        e->progress_percent = 10;
        pthread_mutex_unlock(&q->lock);

        /* Procesare efectiva (poate dura) */
        proc_result_t res;
        memset(&res, 0, sizeof(res));
        int rc = process_spectrogram(&e->request, &res);

        pthread_mutex_lock(&q->lock);
        e->result = res;
        e->progress_percent = 100;
        if (rc == 0 && res.status == 0) {
            e->state = JOB_STATE_DONE;
            q->stat_completed++;
        } else {
            e->state = JOB_STATE_FAILED;
            q->stat_failed++;
        }
        pthread_mutex_unlock(&q->lock);
    }
    return NULL;
}

/* ----------------------------------------------------------- */
/*  API public                                                  */
/* ----------------------------------------------------------- */

int jobqueue_init(job_queue_t *q, int n_workers)
{
    if (!q || n_workers <= 0) return -1;
    memset(q, 0, sizeof(*q));

    pthread_mutex_init(&q->lock, NULL);
    pthread_cond_init(&q->cond_not_empty, NULL);
    pthread_cond_init(&q->cond_not_full, NULL);

    q->workers = calloc(n_workers, sizeof(pthread_t));
    if (!q->workers) return -1;

    q->n_workers = n_workers;
    q->shutdown  = 0;

    for (int i = 0; i < n_workers; i++) {
        if (pthread_create(&q->workers[i], NULL, worker_main, q) != 0) {
            perror("[jobqueue] pthread_create");
            q->n_workers = i;
            jobqueue_destroy(q);
            return -1;
        }
    }
    return 0;
}

void jobqueue_destroy(job_queue_t *q)
{
    if (!q) return;

    pthread_mutex_lock(&q->lock);
    q->shutdown = 1;
    pthread_cond_broadcast(&q->cond_not_empty);
    pthread_mutex_unlock(&q->lock);

    for (int i = 0; i < q->n_workers; i++)
        pthread_join(q->workers[i], NULL);

    free(q->workers);
    q->workers = NULL;

    /* Eliberam coada ramasa */
    job_entry_t *cur = q->queue_head;
    while (cur) {
        job_entry_t *next = cur->next;
        free(cur);
        cur = next;
    }

    /* Eliberam istoricul */
    for (int i = 0; i < q->history_count; i++)
        free(q->history[i]);

    pthread_mutex_destroy(&q->lock);
    pthread_cond_destroy(&q->cond_not_empty);
    pthread_cond_destroy(&q->cond_not_full);
}

int jobqueue_submit(job_queue_t *q, const proc_request_t *req,
                    char out_id[JOB_ID_LEN])
{
    if (!q || !req || !out_id) return -1;

    job_entry_t *e = calloc(1, sizeof(*e));
    if (!e) return -1;

    gen_job_id(e->job_id);
    memcpy(&e->request, req, sizeof(*req));
    e->state = JOB_STATE_QUEUED;
    e->progress_percent = 0;
    e->next = NULL;

    pthread_mutex_lock(&q->lock);
    if (q->queue_size >= JOB_QUEUE_MAX) {
        pthread_mutex_unlock(&q->lock);
        free(e);
        return -1;
    }

    if (q->queue_tail) {
        q->queue_tail->next = e;
        q->queue_tail = e;
    } else {
        q->queue_head = q->queue_tail = e;
    }
    q->queue_size++;
    push_history_locked(q, e);
    pthread_cond_signal(&q->cond_not_empty);
    pthread_mutex_unlock(&q->lock);

    strncpy(out_id, e->job_id, JOB_ID_LEN);
    return 0;
}

int jobqueue_query(job_queue_t *q, const char *job_id,
                   job_state_t *state, int *progress, proc_result_t *res)
{
    if (!q || !job_id) return -1;

    pthread_mutex_lock(&q->lock);
    job_entry_t *e = find_in_history_locked(q, job_id);
    if (!e) {
        pthread_mutex_unlock(&q->lock);
        return -1;
    }
    if (state)    *state    = e->state;
    if (progress) *progress = e->progress_percent;
    if (res && e->state == JOB_STATE_DONE) memcpy(res, &e->result, sizeof(*res));
    pthread_mutex_unlock(&q->lock);
    return 0;
}

int jobqueue_cancel(job_queue_t *q, const char *job_id)
{
    if (!q || !job_id) return -1;
    int rc = -1;

    pthread_mutex_lock(&q->lock);
    job_entry_t *e = find_in_history_locked(q, job_id);
    if (e && (e->state == JOB_STATE_QUEUED || e->state == JOB_STATE_RUNNING)) {
        e->state = JOB_STATE_CANCELLED;
        rc = 0;
    }
    pthread_mutex_unlock(&q->lock);
    return rc;
}

void jobqueue_stats(job_queue_t *q,
                    int *queued, int *running,
                    int *completed, int *failed, int *cancelled,
                    int *worker_threads)
{
    pthread_mutex_lock(&q->lock);
    int q_n = q->queue_size;
    int run = 0;
    for (int i = 0; i < q->history_count; i++) {
        if (q->history[i] && q->history[i]->state == JOB_STATE_RUNNING) run++;
    }
    if (queued)        *queued = q_n;
    if (running)       *running = run;
    if (completed)     *completed = q->stat_completed;
    if (failed)        *failed = q->stat_failed;
    if (cancelled)     *cancelled = q->stat_cancelled;
    if (worker_threads)*worker_threads = q->n_workers;
    pthread_mutex_unlock(&q->lock);
}
