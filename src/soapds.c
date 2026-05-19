/**
 * @file soapds.c
 * @brief PCD T31 - Implementari handlere SOAP (Milestone 2)
 *
 * Fiecare handler corespunde unei operatii din proto.h.
 *
 * REMOTE/IN  (cu transfer fisiere si procesare):
 *   ns__uploadFile, ns__downloadFile, ns__analyzeAudio, ns__extractVideoFrame,
 *   ns__getAudioMetadata, ns__convertAudio, ns__getJobStatus, ns__cancelJob
 *
 * ADMIN/UX (intretinere, fara transfer):
 *   ns__pingServer, ns__getServerStatus, ns__listServerFiles,
 *   ns__deleteServerFile, ns__getServerConfig, ns__setLogLevel,
 *   ns__getQueueStats, ns__clearOutputDir
 *
 * NOTE:
 *  - Toate alocarile vizibile clientului sunt facute prin gSOAP (soap_malloc/strdup).
 *  - Validarea cailor: NU permitem ".." in basename - prevenire path traversal.
 *  - Fisierele intra in input_dir si ies in output_dir.
 */

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#include <sys/resource.h>

#include "soapH.h"
/* NOTE: nsmap (namespaces[]) este inclus o singura data in server.c */

#include "processing.h"
#include "server.h"
#include "jobqueue.h"

/* ---- Stari globale partajate (definite in server.c) ------ */
extern server_config_t g_cfg;
extern job_queue_t      g_jobqueue;

/* ---- Helpers --------------------------------------------- */

static int path_is_safe(const char *name)
{
    if (!name || !*name) return 0;
    if (strstr(name, "..")) return 0;
    if (strchr(name, '/'))  return 0;   /* doar basename */
    return 1;
}

static const char *pick_dir(const char *dir_token, int prefer_output)
{
    if (dir_token && strcmp(dir_token, "input")  == 0) return g_cfg.input_dir;
    if (dir_token && strcmp(dir_token, "output") == 0) return g_cfg.output_dir;
    return prefer_output ? g_cfg.output_dir : g_cfg.input_dir;
}

static void build_path(char *buf, size_t bufsz,
                       const char *dir, const char *name)
{
    snprintf(buf, bufsz, "%s/%s", dir, name);
}

static char *soap_dup_str(struct soap *soap, const char *s)
{
    if (!s) s = "";
    return soap_strdup(soap, s);
}

static void log_op(const char *op, const char *fmt, ...)
{
    if (g_cfg.log_level <= 0) return;
    fprintf(stdout, "[soap] %-22s ", op);
    va_list ap; va_start(ap, fmt);
    vfprintf(stdout, fmt, ap);
    va_end(ap);
    fprintf(stdout, "\n");
    fflush(stdout);
}

/* ============================================================ */
/*  REMOTE / IN                                                 */
/* ============================================================ */

/* ---- uploadFile (client -> server) ----------------------- */
int ns__uploadFile(struct soap *soap,
                   struct ns__UploadFileRequest *req,
                   struct ns__UploadFileResponse *res)
{
    memset(res, 0, sizeof(*res));
    if (!req || !req->filename || !path_is_safe(req->filename)) {
        res->statusCode    = -1;
        res->statusMessage = soap_dup_str(soap, "Nume fisier invalid/lipsa");
        return SOAP_OK;
    }
    const char *target = pick_dir(req->targetDir, 0 /* prefer input */);
    mkdir(target, 0755);

    char path[MAX_PATH_LEN];
    build_path(path, sizeof(path), target, req->filename);

    int fd = open(path, O_WRONLY|O_CREAT|O_TRUNC, 0644);
    if (fd < 0) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, strerror(errno));
        return SOAP_OK;
    }
    long total = 0;
    if (req->payload.__ptr && req->payload.__size > 0) {
        const unsigned char *p = req->payload.__ptr;
        size_t rem = (size_t)req->payload.__size;
        while (rem > 0) {
            ssize_t n = write(fd, p, rem);
            if (n < 0) { if (errno==EINTR) continue;
                         res->statusCode=-1;
                         res->statusMessage = soap_dup_str(soap, strerror(errno));
                         close(fd); return SOAP_OK; }
            p += n; rem -= (size_t)n; total += n;
        }
    }
    close(fd);

    res->statusCode = 0;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->savedPath     = soap_dup_str(soap, path);
    res->bytesWritten  = total;
    log_op("uploadFile", "%s (%ld bytes)", path, total);
    return SOAP_OK;
}

/* ---- downloadFile (server -> client) --------------------- */
int ns__downloadFile(struct soap *soap,
                     struct ns__DownloadFileRequest *req,
                     struct ns__DownloadFileResponse *res)
{
    memset(res, 0, sizeof(*res));
    if (!req || !req->filename || !path_is_safe(req->filename)) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "Nume fisier invalid/lipsa");
        return SOAP_OK;
    }
    const char *source = pick_dir(req->sourceDir, 1 /* prefer output */);
    char path[MAX_PATH_LEN];
    build_path(path, sizeof(path), source, req->filename);

    struct stat st;
    if (stat(path, &st) != 0 || !S_ISREG(st.st_mode)) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "Fisier negasit");
        return SOAP_OK;
    }
    if ((size_t)st.st_size > SOAP_MAX_MSG_SIZE) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap,
            "Fisier prea mare pentru transfer SOAP intr-un singur mesaj");
        return SOAP_OK;
    }
    int fd = open(path, O_RDONLY);
    if (fd < 0) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, strerror(errno));
        return SOAP_OK;
    }
    unsigned char *buf = (unsigned char *)soap_malloc(soap, (size_t)st.st_size);
    if (!buf) { close(fd);
        res->statusCode=-1;
        res->statusMessage = soap_dup_str(soap, "OOM la alocare buffer");
        return SOAP_OK; }
    long total = 0;
    while (total < st.st_size) {
        ssize_t n = read(fd, buf+total, (size_t)(st.st_size-total));
        if (n < 0) { if (errno==EINTR) continue;
                     close(fd);
                     res->statusCode=-1;
                     res->statusMessage = soap_dup_str(soap, strerror(errno));
                     return SOAP_OK; }
        if (n == 0) break;
        total += n;
    }
    close(fd);

    res->statusCode = 0;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->payload.__ptr  = buf;
    res->payload.__size = (int)total;
    res->bytesSent      = total;
    log_op("downloadFile", "%s (%ld bytes)", path, total);
    return SOAP_OK;
}

/* ---- analyzeAudio (sincron sau async via coada) ---------- */
int ns__analyzeAudio(struct soap *soap,
                     struct ns__AnalyzeAudioRequest *req,
                     struct ns__AnalyzeAudioResponse *res)
{
    memset(res, 0, sizeof(*res));
    if (!req || !req->inputFilename || !path_is_safe(req->inputFilename)) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "inputFilename invalid/lipsa");
        return SOAP_OK;
    }

    proc_request_t preq;
    memset(&preq, 0, sizeof(preq));
    build_path(preq.input_path, MAX_PATH_LEN,
               g_cfg.input_dir, req->inputFilename);

    /* output: spec_<input>.bin in output_dir */
    char base[256]; strncpy(base, req->inputFilename, sizeof(base)-1);
    char *dot = strrchr(base, '.'); if (dot) *dot = '\0';
    char out_name[512];
    snprintf(out_name, sizeof(out_name), "spec_%s_%d.bin",
             base, (int)getpid());
    build_path(preq.output_path, MAX_PATH_LEN, g_cfg.output_dir, out_name);

    preq.target_sr  = req->targetSampleRate > 0 ? req->targetSampleRate : DEFAULT_SR;
    preq.n_fft      = req->nFft     > 0 ? req->nFft     : DEFAULT_N_FFT;
    preq.hop_length = req->hopLength> 0 ? req->hopLength: DEFAULT_HOP_LENGTH;
    preq.n_mels     = req->nMels    > 0 ? req->nMels    : DEFAULT_N_MELS;

    if (req->async) {
        char jid[JOB_ID_LEN];
        if (jobqueue_submit(&g_jobqueue, &preq, jid) != 0) {
            res->statusCode = -1;
            res->statusMessage = soap_dup_str(soap, "Coada plina");
            return SOAP_OK;
        }
        res->statusCode    = 1;
        res->statusMessage = soap_dup_str(soap, "Queued");
        res->jobId         = soap_dup_str(soap, jid);
        log_op("analyzeAudio", "queued jobId=%s file=%s", jid, preq.input_path);
        return SOAP_OK;
    }

    /* Sincron */
    proc_result_t pres;
    memset(&pres, 0, sizeof(pres));
    int rc = process_spectrogram(&preq, &pres);

    res->statusCode    = (rc == 0 && pres.status == 0) ? 0 : -1;
    res->statusMessage = soap_dup_str(soap, pres.error_msg);
    if (res->statusCode == 0) {
        const char *base_out = strrchr(pres.output_path, '/');
        res->resultFilename = soap_dup_str(soap,
                                base_out ? base_out+1 : pres.output_path);
        res->sampleRate     = pres.sample_rate;
        res->durationSeconds= pres.duration_s;
        res->nMels          = pres.n_mels;
        res->nFrames        = pres.n_frames;
    } else {
        res->resultFilename = soap_dup_str(soap, "");
    }
    log_op("analyzeAudio", "sync %s -> status=%d", preq.input_path, res->statusCode);
    return SOAP_OK;
}

/* ---- extractVideoFrame ----------------------------------- */
int ns__extractVideoFrame(struct soap *soap,
                          struct ns__ExtractFrameRequest *req,
                          struct ns__ExtractFrameResponse *res)
{
    memset(res, 0, sizeof(*res));
    if (!req || !req->videoFilename || !path_is_safe(req->videoFilename) ||
        !req->outputImageName || !path_is_safe(req->outputImageName)) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "Nume video/output invalid");
        return SOAP_OK;
    }
    frame_request_t freq;
    memset(&freq, 0, sizeof(freq));
    build_path(freq.video_path,  MAX_PATH_LEN, g_cfg.input_dir,  req->videoFilename);
    build_path(freq.output_path, MAX_PATH_LEN, g_cfg.output_dir, req->outputImageName);
    freq.timestamp_s = req->timestampSeconds;

    frame_result_t fres;
    int rc = extract_video_frame(&freq, &fres);
    res->statusCode    = (rc == 0) ? 0 : -1;
    res->statusMessage = soap_dup_str(soap, fres.error_msg);
    res->resultFilename= soap_dup_str(soap, req->outputImageName);
    res->frameWidth    = fres.width;
    res->frameHeight   = fres.height;
    log_op("extractVideoFrame", "%s @%.2fs -> %dx%d (%d)",
           freq.video_path, freq.timestamp_s, fres.width, fres.height, rc);
    return SOAP_OK;
}

/* ---- getAudioMetadata ------------------------------------ */
int ns__getAudioMetadata(struct soap *soap,
                         struct ns__GetAudioMetadataRequest *req,
                         struct ns__GetAudioMetadataResponse *res)
{
    memset(res, 0, sizeof(*res));
    if (!req || !req->filename || !path_is_safe(req->filename)) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "filename invalid/lipsa");
        return SOAP_OK;
    }
    char path[MAX_PATH_LEN];
    build_path(path, sizeof(path), g_cfg.input_dir, req->filename);
    audio_meta_t m;
    if (read_audio_metadata(path, &m) != 0) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "Citire metadate esuata");
        return SOAP_OK;
    }
    res->statusCode      = 0;
    res->statusMessage   = soap_dup_str(soap, "OK");
    res->sampleRate      = m.sample_rate;
    res->channels        = m.channels;
    res->bitsPerSample   = m.bits_per_sample;
    res->numSamples      = m.n_samples;
    res->durationSeconds = m.duration_s;
    res->format          = soap_dup_str(soap, m.format);
    log_op("getAudioMetadata", "%s -> %s", path, m.format);
    return SOAP_OK;
}

/* ---- convertAudio --------------------------------------- */
int ns__convertAudio(struct soap *soap,
                     struct ns__ConvertAudioRequest *req,
                     struct ns__ConvertAudioResponse *res)
{
    memset(res, 0, sizeof(*res));
    if (!req || !req->inputFilename || !req->outputFilename ||
        !path_is_safe(req->inputFilename) || !path_is_safe(req->outputFilename)) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "Nume fisiere invalide");
        return SOAP_OK;
    }
    convert_request_t creq;
    memset(&creq, 0, sizeof(creq));
    build_path(creq.input_path,  MAX_PATH_LEN, g_cfg.input_dir,  req->inputFilename);
    build_path(creq.output_path, MAX_PATH_LEN, g_cfg.output_dir, req->outputFilename);
    creq.target_sr       = req->targetSampleRate;
    creq.target_channels = req->targetChannels;

    convert_result_t cres;
    int rc = convert_audio(&creq, &cres);
    res->statusCode    = (rc == 0) ? 0 : -1;
    res->statusMessage = soap_dup_str(soap, cres.error_msg);
    res->resultFilename= soap_dup_str(soap, req->outputFilename);
    res->sampleRate    = cres.sample_rate;
    res->channels      = cres.channels;
    res->numSamples    = cres.n_samples;
    log_op("convertAudio", "%s -> %s (%d Hz, %d ch)",
           creq.input_path, creq.output_path, cres.sample_rate, cres.channels);
    return SOAP_OK;
}

/* ---- getJobStatus --------------------------------------- */
int ns__getJobStatus(struct soap *soap,
                     struct ns__JobStatusRequest *req,
                     struct ns__JobStatusResponse *res)
{
    memset(res, 0, sizeof(*res));
    if (!req || !req->jobId) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "jobId lipsa");
        return SOAP_OK;
    }
    job_state_t st;
    int prog;
    proc_result_t pres;
    memset(&pres, 0, sizeof(pres));
    if (jobqueue_query(&g_jobqueue, req->jobId, &st, &prog, &pres) != 0) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "jobId necunoscut");
        return SOAP_OK;
    }
    res->statusCode      = (int)st;
    res->progressPercent = prog;
    switch (st) {
    case JOB_STATE_DONE: {
        const char *base_out = strrchr(pres.output_path, '/');
        res->resultFilename = soap_dup_str(soap,
                                base_out ? base_out+1 : pres.output_path);
        res->statusMessage = soap_dup_str(soap, "Done");
        break;
    }
    case JOB_STATE_RUNNING:    res->statusMessage = soap_dup_str(soap, "Running");    break;
    case JOB_STATE_QUEUED:     res->statusMessage = soap_dup_str(soap, "Queued");     break;
    case JOB_STATE_CANCELLED:  res->statusMessage = soap_dup_str(soap, "Cancelled");  break;
    case JOB_STATE_FAILED:
    default:                   res->statusMessage = soap_dup_str(soap, "Failed");     break;
    }
    if (!res->resultFilename) res->resultFilename = soap_dup_str(soap, "");
    return SOAP_OK;
}

/* ---- cancelJob ------------------------------------------ */
int ns__cancelJob(struct soap *soap,
                  struct ns__CancelJobRequest *req,
                  struct ns__CancelJobResponse *res)
{
    memset(res, 0, sizeof(*res));
    if (!req || !req->jobId) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "jobId lipsa");
        return SOAP_OK;
    }
    int rc = jobqueue_cancel(&g_jobqueue, req->jobId);
    res->statusCode    = (rc == 0) ? 0 : -1;
    res->statusMessage = soap_dup_str(soap,
        rc == 0 ? "Cancelled" : "Job inexistent sau deja terminat");
    log_op("cancelJob", "%s -> %d", req->jobId, rc);
    return SOAP_OK;
}

/* ============================================================ */
/*  ADMIN / UX                                                  */
/* ============================================================ */

/* ---- pingServer ----------------------------------------- */
int ns__pingServer(struct soap *soap,
                   struct ns__PingRequest *req,
                   struct ns__PingResponse *res)
{
    memset(res, 0, sizeof(*res));
    res->statusCode    = 0;
    res->statusMessage = soap_dup_str(soap, "pong");
    res->serverVersion = soap_dup_str(soap, SERVER_VERSION_STR);
    res->serverEpoch   = (long)time(NULL);
    log_op("pingServer", "from tag=%s",
           req && req->clientTag ? req->clientTag : "(none)");
    return SOAP_OK;
}

/* ---- getServerStatus ------------------------------------ */
int ns__getServerStatus(struct soap *soap,
                        struct ns__ServerStatusRequest *req,
                        struct ns__ServerStatusResponse *res)
{
    (void)req;
    memset(res, 0, sizeof(*res));

    int q, run, comp, fail, can, nw;
    jobqueue_stats(&g_jobqueue, &q, &run, &comp, &fail, &can, &nw);
    struct rusage ru;
    getrusage(RUSAGE_SELF, &ru);

    char host[128] = {0};
    gethostname(host, sizeof(host)-1);

    res->statusCode    = 0;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->uptimeSeconds = (long)(time(NULL) - g_cfg.start_time);
    res->activeWorkers = run;
    res->queuedJobs    = q;
    res->completedJobs = comp;
    res->failedJobs    = fail;
    res->memoryKB      = ru.ru_maxrss;
    res->hostname      = soap_dup_str(soap, host);
    return SOAP_OK;
}

/* ---- listServerFiles ------------------------------------ */
int ns__listServerFiles(struct soap *soap,
                        struct ns__ListFilesRequest *req,
                        struct ns__ListFilesResponse *res)
{
    memset(res, 0, sizeof(*res));
    const char *dir = pick_dir(req ? req->dir : NULL, 1 /* default output */);
    DIR *d = opendir(dir);
    if (!d) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "opendir esuat");
        return SOAP_OK;
    }
    struct dirent *de;
    int count = 0;
    /* primul pas: numaram */
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        count++;
    }
    closedir(d);

    struct ns__FileEntry *arr = (struct ns__FileEntry *)
        soap_malloc(soap, sizeof(struct ns__FileEntry) * (size_t)count);
    int idx = 0;
    d = opendir(dir);
    while (d && (de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char path[MAX_PATH_LEN];
        build_path(path, sizeof(path), dir, de->d_name);
        struct stat st; memset(&st, 0, sizeof(st));
        stat(path, &st);
        arr[idx].name  = soap_dup_str(soap, de->d_name);
        arr[idx].size  = (long)st.st_size;
        arr[idx].mtime = (long)st.st_mtime;
        idx++;
        if (idx >= count) break;
    }
    if (d) closedir(d);

    res->statusCode = 0;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->entries.__ptr  = arr;
    res->entries.__size = idx;
    log_op("listServerFiles", "%s -> %d entries", dir, idx);
    return SOAP_OK;
}

/* ---- deleteServerFile ----------------------------------- */
int ns__deleteServerFile(struct soap *soap,
                         struct ns__DeleteFileRequest *req,
                         struct ns__DeleteFileResponse *res)
{
    memset(res, 0, sizeof(*res));
    if (!req || !req->filename || !path_is_safe(req->filename)) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "Nume invalid/lipsa");
        return SOAP_OK;
    }
    const char *dir = pick_dir(req->dir, 1);
    char path[MAX_PATH_LEN];
    build_path(path, sizeof(path), dir, req->filename);
    if (unlink(path) != 0) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, strerror(errno));
        return SOAP_OK;
    }
    res->statusCode = 0;
    res->statusMessage = soap_dup_str(soap, "OK");
    log_op("deleteServerFile", "%s", path);
    return SOAP_OK;
}

/* ---- getServerConfig ------------------------------------ */
int ns__getServerConfig(struct soap *soap,
                        struct ns__ConfigRequest *req,
                        struct ns__ConfigResponse *res)
{
    (void)req;
    memset(res, 0, sizeof(*res));
    res->statusCode    = 0;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->port          = g_cfg.port;
    res->maxWorkers    = g_cfg.max_workers;
    res->logLevel      = g_cfg.log_level;
    res->outputDir     = soap_dup_str(soap, g_cfg.output_dir);
    res->inputDir      = soap_dup_str(soap, g_cfg.input_dir);
    res->soapEndpoint  = soap_dup_str(soap, g_cfg.soap_endpoint);
    return SOAP_OK;
}

/* ---- setLogLevel ---------------------------------------- */
int ns__setLogLevel(struct soap *soap,
                    struct ns__SetLogLevelRequest *req,
                    struct ns__SetLogLevelResponse *res)
{
    memset(res, 0, sizeof(*res));
    int old = g_cfg.log_level;
    if (req && req->newLogLevel >= 0 && req->newLogLevel <= 2) {
        g_cfg.log_level = req->newLogLevel;
        res->statusCode = 0;
        res->statusMessage = soap_dup_str(soap, "OK");
    } else {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "Nivel invalid (0..2)");
    }
    res->oldLogLevel = old;
    log_op("setLogLevel", "%d -> %d", old, g_cfg.log_level);
    return SOAP_OK;
}

/* ---- getQueueStats -------------------------------------- */
int ns__getQueueStats(struct soap *soap,
                      struct ns__QueueStatsRequest *req,
                      struct ns__QueueStatsResponse *res)
{
    (void)req;
    memset(res, 0, sizeof(*res));
    jobqueue_stats(&g_jobqueue,
        &res->queued, &res->running,
        &res->completed, &res->failed, &res->cancelled,
        &res->workerThreads);
    res->statusCode = 0;
    res->statusMessage = soap_dup_str(soap, "OK");
    return SOAP_OK;
}

/* ---- clearOutputDir ------------------------------------- */
int ns__clearOutputDir(struct soap *soap,
                       struct ns__ClearOutputRequest *req,
                       struct ns__ClearOutputResponse *res)
{
    memset(res, 0, sizeof(*res));
    if (!req || req->confirm != 1) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "Trebuie confirm=1");
        return SOAP_OK;
    }
    DIR *d = opendir(g_cfg.output_dir);
    if (!d) {
        res->statusCode = -1;
        res->statusMessage = soap_dup_str(soap, "opendir esuat");
        return SOAP_OK;
    }
    struct dirent *de;
    int deleted = 0;
    long freed  = 0;
    while ((de = readdir(d)) != NULL) {
        if (de->d_name[0] == '.') continue;
        char path[MAX_PATH_LEN];
        build_path(path, sizeof(path), g_cfg.output_dir, de->d_name);
        struct stat st;
        if (stat(path, &st) == 0 && S_ISREG(st.st_mode)) {
            if (unlink(path) == 0) {
                deleted++;
                freed += (long)st.st_size;
            }
        }
    }
    closedir(d);
    res->statusCode    = 0;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->filesDeleted  = deleted;
    res->bytesFreed    = freed;
    log_op("clearOutputDir", "deleted=%d freed=%ld", deleted, freed);
    return SOAP_OK;
}
