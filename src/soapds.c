/**
 * @file soapds.c
 * @brief PCD T31 - Implementari handlere SOAP (Milestone 2)
 */

#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/stat.h>
#include <dirent.h>
#include <time.h>
#include <sys/resource.h>

#include "pcd_soap.h"

#include "processing.h"
#include "server.h"
#include "jobqueue.h"
#include "util.h"

#include <stddef.h>

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,bugprone-easily-swappable-parameters,concurrency-mt-unsafe) */

extern server_config_t g_cfg;
extern job_queue_t      g_jobqueue;

#define ERR_MSG_BUF_SIZE     256
#define SPEC_BASE_NAME_SIZE  256
#define SPEC_OUT_NAME_SIZE   512
#define LOG_LEVEL_MIN        0
#define LOG_LEVEL_MAX        2
#define ASYNC_STATUS_QUEUED  1
#define DIR_TOKEN_INPUT      "input"
#define DIR_TOKEN_OUTPUT     "output"
#define SPEC_OUT_PREFIX      "spec_%s_%d.bin"

static int path_is_safe(const char *name)
{
    if (name == NULL || *name == '\0') {
        return 0;
    }
    if (strstr(name, "..") != NULL) {
        return 0;
    }
    if (strchr(name, '/') != NULL) {
        return 0;
    }
    return PATH_SAFE;
}

static const char *pick_dir(const char *dir_token, int prefer_output)
{
    if (dir_token != NULL && strcmp(dir_token, DIR_TOKEN_INPUT) == 0) {
        return g_cfg.input_dir;
    }
    if (dir_token != NULL && strcmp(dir_token, DIR_TOKEN_OUTPUT) == 0) {
        return g_cfg.output_dir;
    }
    if (prefer_output != 0) {
        return g_cfg.output_dir;
    }
    return g_cfg.input_dir;
}

static void build_path(char *buf, size_t bufsz,
                       const char *dir, const char *name)
{
    (void)snprintf(buf, bufsz, "%s/%s", dir, name);
}

static char *soap_dup_str(struct soap *soap, const char *str)
{
    if (str == NULL) {
        str = "";
    }
    return soap_strdup(soap, str);
}

static void strerror_to_buf(char *buf, size_t bufsz)
{
    (void)strerror_r(errno, buf, bufsz);
}

static void log_op(const char *op_tag, const char *msg_fmt, ...)
{
    if (g_cfg.log_level <= 0) {
        return;
    }
    (void)fprintf(stdout, "[soap] %-22s ", op_tag);
    {
        va_list var_args;
        va_start(var_args, msg_fmt);
        (void)vfprintf(stdout, msg_fmt, var_args);
        va_end(var_args);
    }
    (void)fprintf(stdout, "\n");
    (void)fflush(stdout);
}

int ns__uploadFile(struct soap *soap,
                   struct ns__UploadFileRequest *req,
                   struct ns__UploadFileResponse *res)
{
    char err_buf[ERR_MSG_BUF_SIZE];

    safe_bzero(res, sizeof(*res));
    if (req == NULL || req->filename == NULL || !path_is_safe(req->filename)) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "Nume fisier invalid/lipsa");
        return SOAP_OK;
    }
    const char *target = pick_dir(req->targetDir, 0);
    mkdir(target, DIR_PERMISSIONS);

    char path[MAX_PATH_LEN];
    build_path(path, sizeof(path), target, req->filename);

    int file_fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, FILE_PERMISSIONS);
    if (file_fd < 0) {
        strerror_to_buf(err_buf, sizeof(err_buf));
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, err_buf);
        return SOAP_OK;
    }
    long total = 0;
    if (req->payload.__ptr != NULL && req->payload.__size > 0) {
        const unsigned char *ptr = req->payload.__ptr;
        size_t rem = (size_t)req->payload.__size;
        while (rem > 0U) {
            ssize_t nbytes = write(file_fd, ptr, rem);
            if (nbytes < 0) {
                if (errno == EINTR) {
                    continue;
                }
                strerror_to_buf(err_buf, sizeof(err_buf));
                res->statusCode = SOAP_STATUS_ERROR;
                res->statusMessage = soap_dup_str(soap, err_buf);
                (void)close(file_fd);
                return SOAP_OK;
            }
            ptr += nbytes;
            rem -= (size_t)nbytes;
            total += nbytes;
        }
    }
    (void)close(file_fd);

    res->statusCode = ERR_SUCCESS;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->savedPath = soap_dup_str(soap, path);
    res->bytesWritten = total;
    log_op("uploadFile", "%s (%ld bytes)", path, total);
    return SOAP_OK;
}

int ns__downloadFile(struct soap *soap,
                     struct ns__DownloadFileRequest *req,
                     struct ns__DownloadFileResponse *res)
{
    char err_buf[ERR_MSG_BUF_SIZE];

    safe_bzero(res, sizeof(*res));
    if (req == NULL || req->filename == NULL || !path_is_safe(req->filename)) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "Nume fisier invalid/lipsa");
        return SOAP_OK;
    }
    const char *source = pick_dir(req->sourceDir, PREFER_OUTPUT_DIR);
    char path[MAX_PATH_LEN];
    build_path(path, sizeof(path), source, req->filename);

    struct stat file_stat;
    if (stat(path, &file_stat) != 0 || !S_ISREG(file_stat.st_mode)) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "Fisier negasit");
        return SOAP_OK;
    }
    if ((size_t)file_stat.st_size > SOAP_MAX_MSG_SIZE) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap,
            "Fisier prea mare pentru transfer SOAP intr-un singur mesaj");
        return SOAP_OK;
    }
    int file_fd = open(path, O_RDONLY);
    if (file_fd < 0) {
        strerror_to_buf(err_buf, sizeof(err_buf));
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, err_buf);
        return SOAP_OK;
    }
    unsigned char *buf = (unsigned char *)soap_malloc(soap, (size_t)file_stat.st_size);
    if (buf == NULL) {
        (void)close(file_fd);
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "OOM la alocare buffer");
        return SOAP_OK;
    }
    long total = 0;
    while (total < file_stat.st_size) {
        ssize_t nbytes = read(file_fd, buf + total,
                              (size_t)(file_stat.st_size - total));
        if (nbytes < 0) {
            if (errno == EINTR) {
                continue;
            }
            strerror_to_buf(err_buf, sizeof(err_buf));
            (void)close(file_fd);
            res->statusCode = SOAP_STATUS_ERROR;
            res->statusMessage = soap_dup_str(soap, err_buf);
            return SOAP_OK;
        }
        if (nbytes == 0) {
            break;
        }
        total += nbytes;
    }
    (void)close(file_fd);

    res->statusCode = ERR_SUCCESS;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->payload.__ptr = buf;
    res->payload.__size = (int)total;
    res->bytesSent = total;
    log_op("downloadFile", "%s (%ld bytes)", path, total);
    return SOAP_OK;
}

int ns__analyzeAudio(struct soap *soap,
                     struct ns__AnalyzeAudioRequest *req,
                     struct ns__AnalyzeAudioResponse *res)
{
    safe_bzero(res, sizeof(*res));
    if (req == NULL || req->inputFilename == NULL ||
        !path_is_safe(req->inputFilename)) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "inputFilename invalid/lipsa");
        return SOAP_OK;
    }

    proc_request_t preq;
    safe_bzero(&preq, sizeof(preq));
    build_path(preq.input_path, MAX_PATH_LEN,
               g_cfg.input_dir, req->inputFilename);

    char base[SPEC_BASE_NAME_SIZE];
    safe_strncpy(base, req->inputFilename, sizeof(base));
    {
        char *dot = strrchr(base, '.');
        if (dot != NULL) {
            *dot = '\0';
        }
    }
    char out_name[SPEC_OUT_NAME_SIZE];
    (void)snprintf(out_name, sizeof(out_name), SPEC_OUT_PREFIX,
                   base, (int)getpid());
    build_path(preq.output_path, MAX_PATH_LEN, g_cfg.output_dir, out_name);

    preq.target_sr = req->targetSampleRate > 0 ? req->targetSampleRate : DEFAULT_SR;
    preq.n_fft = req->nFft > 0 ? req->nFft : DEFAULT_N_FFT;
    preq.hop_length = req->hopLength > 0 ? req->hopLength : DEFAULT_HOP_LENGTH;
    preq.n_mels = req->nMels > 0 ? req->nMels : DEFAULT_N_MELS;

    if (req->async) {
        char jid[JOB_ID_LEN];
        if (jobqueue_submit(&g_jobqueue, &preq, jid) != ERR_SUCCESS) {
            res->statusCode = SOAP_STATUS_ERROR;
            res->statusMessage = soap_dup_str(soap, "Coada plina");
            return SOAP_OK;
        }
        res->statusCode = ASYNC_STATUS_QUEUED;
        res->statusMessage = soap_dup_str(soap, "Queued");
        res->jobId = soap_dup_str(soap, jid);
        log_op("analyzeAudio", "queued jobId=%s file=%s", jid, preq.input_path);
        return SOAP_OK;
    }

    proc_result_t pres;
    safe_bzero(&pres, sizeof(pres));
    int ret_code = process_spectrogram(&preq, &pres);

    res->statusCode = (ret_code == ERR_SUCCESS && pres.status == ERR_SUCCESS)
        ? ERR_SUCCESS : SOAP_STATUS_ERROR;
    res->statusMessage = soap_dup_str(soap, pres.error_msg);
    if (res->statusCode == ERR_SUCCESS) {
        const char *base_out = strrchr(pres.output_path, '/');
        res->resultFilename = soap_dup_str(soap,
            base_out != NULL ? base_out + PATH_SEP_OFFSET : pres.output_path);
        res->sampleRate = pres.sample_rate;
        res->durationSeconds = pres.duration_s;
        res->nMels = pres.n_mels;
        res->nFrames = pres.n_frames;
    } else {
        res->resultFilename = soap_dup_str(soap, "");
    }
    log_op("analyzeAudio", "sync %s -> status=%d", preq.input_path, res->statusCode);
    return SOAP_OK;
}

int ns__extractVideoFrame(struct soap *soap,
                          struct ns__ExtractFrameRequest *req,
                          struct ns__ExtractFrameResponse *res)
{
    safe_bzero(res, sizeof(*res));
    if (req == NULL || req->videoFilename == NULL || !path_is_safe(req->videoFilename) ||
        req->outputImageName == NULL || !path_is_safe(req->outputImageName)) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "Nume video/output invalid");
        return SOAP_OK;
    }
    frame_request_t freq;
    safe_bzero(&freq, sizeof(freq));
    build_path(freq.video_path, MAX_PATH_LEN, g_cfg.input_dir, req->videoFilename);
    build_path(freq.output_path, MAX_PATH_LEN, g_cfg.output_dir, req->outputImageName);
    freq.timestamp_s = req->timestampSeconds;

    frame_result_t fres;
    int ret_code = extract_video_frame(&freq, &fres);
    res->statusCode = (ret_code == ERR_SUCCESS) ? ERR_SUCCESS : SOAP_STATUS_ERROR;
    res->statusMessage = soap_dup_str(soap, fres.error_msg);
    res->resultFilename = soap_dup_str(soap, req->outputImageName);
    res->frameWidth = fres.width;
    res->frameHeight = fres.height;
    log_op("extractVideoFrame", "%s @%.2fs -> %dx%d (%d)",
           freq.video_path, freq.timestamp_s, fres.width, fres.height, ret_code);
    return SOAP_OK;
}

int ns__getAudioMetadata(struct soap *soap,
                         struct ns__GetAudioMetadataRequest *req,
                         struct ns__GetAudioMetadataResponse *res)
{
    safe_bzero(res, sizeof(*res));
    if (req == NULL || req->filename == NULL || !path_is_safe(req->filename)) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "filename invalid/lipsa");
        return SOAP_OK;
    }
    char path[MAX_PATH_LEN];
    build_path(path, sizeof(path), g_cfg.input_dir, req->filename);
    audio_meta_t meta;
    if (read_audio_metadata(path, &meta) != ERR_SUCCESS) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "Citire metadate esuata");
        return SOAP_OK;
    }
    res->statusCode = ERR_SUCCESS;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->sampleRate = meta.sample_rate;
    res->channels = meta.channels;
    res->bitsPerSample = meta.bits_per_sample;
    res->numSamples = meta.n_samples;
    res->durationSeconds = meta.duration_s;
    res->format = soap_dup_str(soap, meta.format);
    log_op("getAudioMetadata", "%s -> %s", path, meta.format);
    return SOAP_OK;
}

int ns__convertAudio(struct soap *soap,
                     struct ns__ConvertAudioRequest *req,
                     struct ns__ConvertAudioResponse *res)
{
    safe_bzero(res, sizeof(*res));
    if (req == NULL || req->inputFilename == NULL || req->outputFilename == NULL ||
        !path_is_safe(req->inputFilename) || !path_is_safe(req->outputFilename)) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "Nume fisiere invalide");
        return SOAP_OK;
    }
    convert_request_t creq;
    safe_bzero(&creq, sizeof(creq));
    build_path(creq.input_path, MAX_PATH_LEN, g_cfg.input_dir, req->inputFilename);
    build_path(creq.output_path, MAX_PATH_LEN, g_cfg.output_dir, req->outputFilename);
    creq.target_sr = req->targetSampleRate;
    creq.target_channels = req->targetChannels;

    convert_result_t cres;
    int ret_code = convert_audio(&creq, &cres);
    res->statusCode = (ret_code == ERR_SUCCESS) ? ERR_SUCCESS : SOAP_STATUS_ERROR;
    res->statusMessage = soap_dup_str(soap, cres.error_msg);
    res->resultFilename = soap_dup_str(soap, req->outputFilename);
    res->sampleRate = cres.sample_rate;
    res->channels = cres.channels;
    res->numSamples = cres.n_samples;
    log_op("convertAudio", "%s -> %s (%d Hz, %d ch)",
           creq.input_path, creq.output_path, cres.sample_rate, cres.channels);
    return SOAP_OK;
}

int ns__getJobStatus(struct soap *soap,
                     struct ns__JobStatusRequest *req,
                     struct ns__JobStatusResponse *res)
{
    safe_bzero(res, sizeof(*res));
    if (req == NULL || req->jobId == NULL) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "jobId lipsa");
        return SOAP_OK;
    }
    job_state_t job_st;
    int prog;
    proc_result_t pres;
    safe_bzero(&pres, sizeof(pres));
    if (jobqueue_query(&g_jobqueue, req->jobId, &job_st, &prog, &pres) != ERR_SUCCESS) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "jobId necunoscut");
        return SOAP_OK;
    }
    res->statusCode = (int)job_st;
    res->progressPercent = prog;
    switch (job_st) {
    case JOB_STATE_DONE: {
        const char *base_out = strrchr(pres.output_path, '/');
        res->resultFilename = soap_dup_str(soap,
            base_out != NULL ? base_out + PATH_SEP_OFFSET : pres.output_path);
        res->statusMessage = soap_dup_str(soap, "Done");
        break;
    }
    case JOB_STATE_RUNNING:
        res->statusMessage = soap_dup_str(soap, "Running");
        break;
    case JOB_STATE_QUEUED:
        res->statusMessage = soap_dup_str(soap, "Queued");
        break;
    case JOB_STATE_CANCELLED:
        res->statusMessage = soap_dup_str(soap, "Cancelled");
        break;
    case JOB_STATE_FAILED:
    default:
        res->statusMessage = soap_dup_str(soap, "Failed");
        break;
    }
    if (res->resultFilename == NULL) {
        res->resultFilename = soap_dup_str(soap, "");
    }
    return SOAP_OK;
}

int ns__cancelJob(struct soap *soap,
                  struct ns__CancelJobRequest *req,
                  struct ns__CancelJobResponse *res)
{
    safe_bzero(res, sizeof(*res));
    if (req == NULL || req->jobId == NULL) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "jobId lipsa");
        return SOAP_OK;
    }
    int ret_code = jobqueue_cancel(&g_jobqueue, req->jobId);
    res->statusCode = (ret_code == ERR_SUCCESS) ? ERR_SUCCESS : SOAP_STATUS_ERROR;
    res->statusMessage = soap_dup_str(soap,
        ret_code == ERR_SUCCESS ? "Cancelled" : "Job inexistent sau deja terminat");
    log_op("cancelJob", "%s -> %d", req->jobId, ret_code);
    return SOAP_OK;
}

int ns__pingServer(struct soap *soap,
                   struct ns__PingRequest *req,
                   struct ns__PingResponse *res)
{
    safe_bzero(res, sizeof(*res));
    res->statusCode = ERR_SUCCESS;
    res->statusMessage = soap_dup_str(soap, "pong");
    res->serverVersion = soap_dup_str(soap, SERVER_VERSION_STR);
    res->serverEpoch = (long)time(NULL);
    log_op("pingServer", "from tag=%s",
           req != NULL && req->clientTag != NULL ? req->clientTag : "(none)");
    return SOAP_OK;
}

int ns__getServerStatus(struct soap *soap,
                        struct ns__ServerStatusRequest *req,
                        struct ns__ServerStatusResponse *res)
{
    (void)req;
    safe_bzero(res, sizeof(*res));

    job_queue_stats_t qstats;
    jobqueue_stats(&g_jobqueue, &qstats);

    struct rusage res_usage;
    getrusage(RUSAGE_SELF, &res_usage);

    char host[HOSTNAME_BUF_SIZE] = {0};
    (void)gethostname(host, sizeof(host) - HOSTNAME_RESERVE_BYTE);

    res->statusCode = ERR_SUCCESS;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->uptimeSeconds = (long)(time(NULL) - g_cfg.start_time);
    res->activeWorkers = qstats.running;
    res->queuedJobs = qstats.queued;
    res->completedJobs = qstats.completed;
    res->failedJobs = qstats.failed;
    res->memoryKB = res_usage.ru_maxrss;
    res->hostname = soap_dup_str(soap, host);
    return SOAP_OK;
}

int ns__listServerFiles(struct soap *soap,
                        struct ns__ListFilesRequest *req,
                        struct ns__ListFilesResponse *res)
{
    safe_bzero(res, sizeof(*res));
    const char *dir = pick_dir(req != NULL ? req->dir : NULL, PREFER_OUTPUT_DIR);
    DIR *dir_ptr = opendir(dir);
    if (dir_ptr == NULL) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "opendir esuat");
        return SOAP_OK;
    }
    struct dirent *dir_entry;
    int count = 0;
    /* safe: handler SOAP serializat */
    while ((dir_entry = readdir(dir_ptr)) != NULL) {
        if (dir_entry->d_name[0] == '.') {
            continue;
        }
        count++;
    }
    (void)closedir(dir_ptr);

    struct ns__FileEntry *arr = (struct ns__FileEntry *)
        soap_malloc(soap, sizeof(struct ns__FileEntry) * (size_t)count);
    int idx = 0;
    dir_ptr = opendir(dir);
    while (dir_ptr != NULL && (dir_entry = readdir(dir_ptr)) != NULL) {
        if (dir_entry->d_name[0] == '.') {
            continue;
        }
        char path[MAX_PATH_LEN];
        build_path(path, sizeof(path), dir, dir_entry->d_name);
        struct stat file_stat;
        safe_bzero(&file_stat, sizeof(file_stat));
        (void)stat(path, &file_stat);
        arr[idx].name = soap_dup_str(soap, dir_entry->d_name);
        arr[idx].size = (long)file_stat.st_size;
        arr[idx].mtime = (long)file_stat.st_mtime;
        idx++;
        if (idx >= count) {
            break;
        }
    }
    if (dir_ptr != NULL) {
        (void)closedir(dir_ptr);
    }

    res->statusCode = ERR_SUCCESS;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->entries.__ptr = arr;
    res->entries.__size = idx;
    log_op("listServerFiles", "%s -> %d entries", dir, idx);
    return SOAP_OK;
}

int ns__deleteServerFile(struct soap *soap,
                         struct ns__DeleteFileRequest *req,
                         struct ns__DeleteFileResponse *res)
{
    char err_buf[ERR_MSG_BUF_SIZE];

    safe_bzero(res, sizeof(*res));
    if (req == NULL || req->filename == NULL || !path_is_safe(req->filename)) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "Nume invalid/lipsa");
        return SOAP_OK;
    }
    const char *dir = pick_dir(req->dir, PREFER_OUTPUT_DIR);
    char path[MAX_PATH_LEN];
    build_path(path, sizeof(path), dir, req->filename);
    if (unlink(path) != 0) {
        strerror_to_buf(err_buf, sizeof(err_buf));
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, err_buf);
        return SOAP_OK;
    }
    res->statusCode = ERR_SUCCESS;
    res->statusMessage = soap_dup_str(soap, "OK");
    log_op("deleteServerFile", "%s", path);
    return SOAP_OK;
}

int ns__getServerConfig(struct soap *soap,
                        struct ns__ConfigRequest *req,
                        struct ns__ConfigResponse *res)
{
    (void)req;
    safe_bzero(res, sizeof(*res));
    res->statusCode = ERR_SUCCESS;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->port = g_cfg.port;
    res->maxWorkers = g_cfg.max_workers;
    res->logLevel = g_cfg.log_level;
    res->outputDir = soap_dup_str(soap, g_cfg.output_dir);
    res->inputDir = soap_dup_str(soap, g_cfg.input_dir);
    res->soapEndpoint = soap_dup_str(soap, g_cfg.soap_endpoint);
    return SOAP_OK;
}

int ns__setLogLevel(struct soap *soap,
                    struct ns__SetLogLevelRequest *req,
                    struct ns__SetLogLevelResponse *res)
{
    safe_bzero(res, sizeof(*res));
    int old = g_cfg.log_level;
    if (req != NULL && req->newLogLevel >= LOG_LEVEL_MIN &&
        req->newLogLevel <= LOG_LEVEL_MAX) {
        g_cfg.log_level = req->newLogLevel;
        res->statusCode = ERR_SUCCESS;
        res->statusMessage = soap_dup_str(soap, "OK");
    } else {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "Nivel invalid (0..2)");
    }
    res->oldLogLevel = old;
    log_op("setLogLevel", "%d -> %d", old, g_cfg.log_level);
    return SOAP_OK;
}

int ns__getQueueStats(struct soap *soap,
                      struct ns__QueueStatsRequest *req,
                      struct ns__QueueStatsResponse *res)
{
    (void)req;
    safe_bzero(res, sizeof(*res));
    {
        job_queue_stats_t qstats;
        jobqueue_stats(&g_jobqueue, &qstats);
        res->queued = qstats.queued;
        res->running = qstats.running;
        res->completed = qstats.completed;
        res->failed = qstats.failed;
        res->cancelled = qstats.cancelled;
        res->workerThreads = qstats.worker_threads;
    }
    res->statusCode = ERR_SUCCESS;
    res->statusMessage = soap_dup_str(soap, "OK");
    return SOAP_OK;
}

int ns__clearOutputDir(struct soap *soap,
                       struct ns__ClearOutputRequest *req,
                       struct ns__ClearOutputResponse *res)
{
    safe_bzero(res, sizeof(*res));
    if (req == NULL || req->confirm != VERBOSE_ENABLED) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "Trebuie confirm=1");
        return SOAP_OK;
    }
    DIR *dir_ptr = opendir(g_cfg.output_dir);
    if (dir_ptr == NULL) {
        res->statusCode = SOAP_STATUS_ERROR;
        res->statusMessage = soap_dup_str(soap, "opendir esuat");
        return SOAP_OK;
    }
    struct dirent *dir_entry;
    int deleted = 0;
    long freed = 0;
    /* safe: handler SOAP serializat */
    while ((dir_entry = readdir(dir_ptr)) != NULL) {
        if (dir_entry->d_name[0] == '.') {
            continue;
        }
        char path[MAX_PATH_LEN];
        build_path(path, sizeof(path), g_cfg.output_dir, dir_entry->d_name);
        struct stat file_stat;
        if (stat(path, &file_stat) == 0 && S_ISREG(file_stat.st_mode)) {
            if (unlink(path) == 0) {
                deleted++;
                freed += (long)file_stat.st_size;
            }
        }
    }
    (void)closedir(dir_ptr);
    res->statusCode = ERR_SUCCESS;
    res->statusMessage = soap_dup_str(soap, "OK");
    res->filesDeleted = deleted;
    res->bytesFreed = freed;
    log_op("clearOutputDir", "deleted=%d freed=%ld", deleted, freed);
    return SOAP_OK;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,bugprone-easily-swappable-parameters,concurrency-mt-unsafe) */
