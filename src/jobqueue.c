/**
 * @file jobqueue.c
 * @brief PCD T31 - Coada de procesare asincrona (Milestone 2)
 */

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling) */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <pthread.h>
#include <stdint.h>

#include "server.h"
#include "jobqueue.h"
#include "processing.h"
#include "util.h"

#define UUID_SEGMENT_LEN_8  8
#define UUID_SEGMENT_LEN_4  4
#define UUID_SEGMENT_LEN_12 12
#define HEX_CHARS           "0123456789abcdef"

static void gen_job_id(char out[JOB_ID_LEN])
{
    unsigned int seed = (unsigned int)(time(NULL) ^ (unsigned long)pthread_self());
    int pos = 0;
    int idx;

    for (idx = 0; idx < UUID_SEGMENT_LEN_8; idx++) {
        out[pos++] = HEX_CHARS[rand_r(&seed) & HEX_NIBBLE_MASK];
    }
    out[pos++] = '-';
    for (idx = 0; idx < UUID_SEGMENT_LEN_4; idx++) {
        out[pos++] = HEX_CHARS[rand_r(&seed) & HEX_NIBBLE_MASK];
    }
    out[pos++] = '-';
    for (idx = 0; idx < UUID_SEGMENT_LEN_4; idx++) {
        out[pos++] = HEX_CHARS[rand_r(&seed) & HEX_NIBBLE_MASK];
    }
    out[pos++] = '-';
    for (idx = 0; idx < UUID_SEGMENT_LEN_4; idx++) {
        out[pos++] = HEX_CHARS[rand_r(&seed) & HEX_NIBBLE_MASK];
    }
    out[pos++] = '-';
    for (idx = 0; idx < UUID_SEGMENT_LEN_12; idx++) {
        out[pos++] = HEX_CHARS[rand_r(&seed) & HEX_NIBBLE_MASK];
    }
    out[pos] = '\0';
}

static job_entry_t *find_in_history_locked(job_queue_t *jqueue, const char *job_id)
{
    int idx;

    for (idx = 0; idx < jqueue->history_count; idx++) {
        if (jqueue->history[idx] != NULL &&
            strcmp(jqueue->history[idx]->job_id, job_id) == 0) {
            return jqueue->history[idx];
        }
    }
    return NULL;
}

static void push_history_locked(job_queue_t *jqueue, job_entry_t *entry)
{
    if (jqueue->history_count < JOB_HISTORY_MAX) {
        jqueue->history[jqueue->history_count++] = entry;
        return;
    }
    free(jqueue->history[jqueue->history_head]);
    jqueue->history[jqueue->history_head] = entry;
    jqueue->history_head = (jqueue->history_head + HISTORY_ADVANCE_STEP) %
                           JOB_HISTORY_MAX;
}

static void *worker_main(void *arg)
{
    job_queue_t *jqueue = (job_queue_t *)arg;

    for (;;) {
        pthread_mutex_lock(&jqueue->lock);
        while (!jqueue->shutdown && jqueue->queue_size == 0) {
            pthread_cond_wait(&jqueue->cond_not_empty, &jqueue->lock);
        }

        if (jqueue->shutdown && jqueue->queue_size == 0) {
            pthread_mutex_unlock(&jqueue->lock);
            break;
        }

        job_entry_t *entry = jqueue->queue_head;
        jqueue->queue_head = entry->next;
        if (jqueue->queue_head == NULL) {
            jqueue->queue_tail = NULL;
        }
        jqueue->queue_size--;
        pthread_cond_signal(&jqueue->cond_not_full);

        if (entry->state == JOB_STATE_CANCELLED) {
            jqueue->stat_cancelled++;
            pthread_mutex_unlock(&jqueue->lock);
            continue;
        }

        entry->state = JOB_STATE_RUNNING;
        entry->progress_percent = WORKER_PROGRESS_START;
        pthread_mutex_unlock(&jqueue->lock);

        proc_result_t res;
        safe_bzero(&res, sizeof(res));
        int ret_code = process_spectrogram(&entry->request, &res);

        pthread_mutex_lock(&jqueue->lock);
        entry->result = res;
        entry->progress_percent = WORKER_PROGRESS_DONE;
        if (ret_code == ERR_SUCCESS && res.status == ERR_SUCCESS) {
            entry->state = JOB_STATE_DONE;
            jqueue->stat_completed++;
        } else {
            entry->state = JOB_STATE_FAILED;
            jqueue->stat_failed++;
        }
        pthread_mutex_unlock(&jqueue->lock);
    }
    return NULL;
}

int jobqueue_init(job_queue_t *jqueue, int n_workers)
{
    int idx;

    if (jqueue == NULL || n_workers <= 0) {
        return ERR_FAILURE;
    }
    safe_bzero(jqueue, sizeof(*jqueue));

    pthread_mutex_init(&jqueue->lock, NULL);
    pthread_cond_init(&jqueue->cond_not_empty, NULL);
    pthread_cond_init(&jqueue->cond_not_full, NULL);

    jqueue->workers = calloc((size_t)n_workers, sizeof(pthread_t));
    if (jqueue->workers == NULL) {
        return ERR_FAILURE;
    }

    jqueue->n_workers = n_workers;
    jqueue->shutdown = 0;

    for (idx = 0; idx < n_workers; idx++) {
        if (pthread_create(&jqueue->workers[idx], NULL, worker_main, jqueue) != 0) {
            perror("[jobqueue] pthread_create");
            jqueue->n_workers = idx;
            jobqueue_destroy(jqueue);
            return ERR_FAILURE;
        }
    }
    return ERR_SUCCESS;
}

void jobqueue_destroy(job_queue_t *jqueue)
{
    int idx;

    if (jqueue == NULL) {
        return;
    }

    pthread_mutex_lock(&jqueue->lock);
    jqueue->shutdown = SHUTDOWN_FLAG;
    pthread_cond_broadcast(&jqueue->cond_not_empty);
    pthread_mutex_unlock(&jqueue->lock);

    for (idx = 0; idx < jqueue->n_workers; idx++) {
        pthread_join(jqueue->workers[idx], NULL);
    }

    free(jqueue->workers);
    jqueue->workers = NULL;

    job_entry_t *cur = jqueue->queue_head;
    while (cur != NULL) {
        job_entry_t *next = cur->next;
        free(cur);
        cur = next;
    }

    for (idx = 0; idx < jqueue->history_count; idx++) {
        free(jqueue->history[idx]);
    }

    pthread_mutex_destroy(&jqueue->lock);
    pthread_cond_destroy(&jqueue->cond_not_empty);
    pthread_cond_destroy(&jqueue->cond_not_full);
}

int jobqueue_submit(job_queue_t *jqueue, const proc_request_t *req,
                    char out_id[JOB_ID_LEN])
{
    if (jqueue == NULL || req == NULL || out_id == NULL) {
        return ERR_FAILURE;
    }

    job_entry_t *entry = calloc(SINGLE_ELEMENT, sizeof(*entry));
    if (entry == NULL) {
        return ERR_FAILURE;
    }

    gen_job_id(entry->job_id);
    (void)memcpy(&entry->request, req, sizeof(*req));
    entry->state = JOB_STATE_QUEUED;
    entry->progress_percent = 0;
    entry->next = NULL;

    pthread_mutex_lock(&jqueue->lock);
    if (jqueue->queue_size >= JOB_QUEUE_MAX) {
        pthread_mutex_unlock(&jqueue->lock);
        free(entry);
        return ERR_FAILURE;
    }

    if (jqueue->queue_tail != NULL) {
        jqueue->queue_tail->next = entry;
        jqueue->queue_tail = entry;
    } else {
        jqueue->queue_head = entry;
        jqueue->queue_tail = entry;
    }
    jqueue->queue_size++;
    push_history_locked(jqueue, entry);
    pthread_cond_signal(&jqueue->cond_not_empty);
    pthread_mutex_unlock(&jqueue->lock);

    safe_strncpy(out_id, entry->job_id, JOB_ID_LEN);
    return ERR_SUCCESS;
}

int jobqueue_query(job_queue_t *jqueue, const char *job_id,
                   job_state_t *state, int *progress, proc_result_t *res)
{
    if (jqueue == NULL || job_id == NULL) {
        return ERR_FAILURE;
    }

    pthread_mutex_lock(&jqueue->lock);
    job_entry_t *entry = find_in_history_locked(jqueue, job_id);
    if (entry == NULL) {
        pthread_mutex_unlock(&jqueue->lock);
        return ERR_FAILURE;
    }
    if (state != NULL) {
        *state = entry->state;
    }
    if (progress != NULL) {
        *progress = entry->progress_percent;
    }
    if (res != NULL && entry->state == JOB_STATE_DONE) {
        (void)memcpy(res, &entry->result, sizeof(*res));
    }
    pthread_mutex_unlock(&jqueue->lock);
    return ERR_SUCCESS;
}

int jobqueue_cancel(job_queue_t *jqueue, const char *job_id)
{
    int ret_code = ERR_FAILURE;

    if (jqueue == NULL || job_id == NULL) {
        return ERR_FAILURE;
    }

    pthread_mutex_lock(&jqueue->lock);
    job_entry_t *entry = find_in_history_locked(jqueue, job_id);
    if (entry != NULL &&
        (entry->state == JOB_STATE_QUEUED || entry->state == JOB_STATE_RUNNING)) {
        entry->state = JOB_STATE_CANCELLED;
        ret_code = ERR_SUCCESS;
    }
    pthread_mutex_unlock(&jqueue->lock);
    return ret_code;
}

void jobqueue_stats(job_queue_t *jqueue, job_queue_stats_t *stats)
{
    int idx;

    if (jqueue == NULL || stats == NULL) {
        return;
    }

    pthread_mutex_lock(&jqueue->lock);
    stats->queued = jqueue->queue_size;
    stats->running = 0;
    for (idx = 0; idx < jqueue->history_count; idx++) {
        if (jqueue->history[idx] != NULL &&
            jqueue->history[idx]->state == JOB_STATE_RUNNING) {
            stats->running++;
        }
    }
    stats->completed = jqueue->stat_completed;
    stats->failed = jqueue->stat_failed;
    stats->cancelled = jqueue->stat_cancelled;
    stats->worker_threads = jqueue->n_workers;
    pthread_mutex_unlock(&jqueue->lock);
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling) */
