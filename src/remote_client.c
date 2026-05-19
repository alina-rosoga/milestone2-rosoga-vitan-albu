/**
 * @file remote_client.c
 * @brief PCD T31 - Client remote (IN) cu transfer bidirectional de fisiere
 *
 * Acest client implementeaza operatiile complexe ale rolului REMOTE/IN:
 *   - upload      : client -> server (transfer fisier intrare)
 *   - download    : server -> client (transfer fisier rezultat)
 *   - analyze     : submit job de spectrograma (sincron sau async)
 *   - status      : poll status job
 *   - cancel      : cancel job
 *   - meta        : obtine metadate audio
 *   - convert     : converteste audio (resample/canal)
 *   - frame       : extrage cadru video
 *   - chain       : upload + analyze sync + download spectrograma (test integrat)
 *
 * Variabile de mediu:
 *   PCD_SERVER     URL endpoint (default: http://localhost:8080/soap)
 *
 * Exemplu utilizare:
 *   ./remote_client upload audio.wav
 *   ./remote_client analyze audio.wav
 *   ./remote_client analyze-async audio.wav
 *   ./remote_client status <jobId>
 *   ./remote_client download <name> output
 *   ./remote_client chain audio.wav
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <getopt.h>
#include <time.h>
#include <sys/stat.h>
#include <libgen.h>

#include "soapH.h"
#include "ServiciulVideoSpectrograma.nsmap"

#define DEFAULT_ENDPOINT "http://localhost:8080/soap"
#define ENV_SERVER_KEY   "PCD_SERVER"

/* ---- Logging helper --------------------------------------- */
static const char *now_str(void)
{
    static char buf[32];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
    return buf;
}
#define LOG(tag, fmt, ...) \
    do { fprintf(stdout, "[%s][%s] " fmt "\n", now_str(), tag, ##__VA_ARGS__); } while (0)

/* ---- Util: read whole file into memory --------------------- */
static int slurp_file(const char *path, unsigned char **out_buf, long *out_sz)
{
    FILE *f = fopen(path, "rb");
    if (!f) { perror("fopen"); return -1; }
    fseek(f, 0, SEEK_END);
    long sz = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (sz < 0) { fclose(f); return -1; }
    unsigned char *b = (unsigned char *)malloc((size_t)sz);
    if (!b) { fclose(f); return -1; }
    if (fread(b, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); free(b); return -1; }
    fclose(f);
    *out_buf = b; *out_sz = sz;
    return 0;
}

static int dump_to_file(const char *path, const unsigned char *buf, long sz)
{
    FILE *f = fopen(path, "wb");
    if (!f) { perror("fopen out"); return -1; }
    if (fwrite(buf, 1, (size_t)sz, f) != (size_t)sz) { fclose(f); return -1; }
    fclose(f);
    return 0;
}

static const char *base_name(const char *path)
{
    const char *p = strrchr(path, '/');
    return p ? p+1 : path;
}

/* ============================================================ */
/*  Operatii                                                    */
/* ============================================================ */

static int op_upload(struct soap *soap, const char *endpoint,
                     const char *local_path, const char *target_dir)
{
    unsigned char *buf = NULL;
    long sz = 0;
    if (slurp_file(local_path, &buf, &sz) != 0) return -1;

    struct ns__UploadFileRequest  req;
    struct ns__UploadFileResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.filename       = (char *)base_name(local_path);
    req.targetDir      = (char *)(target_dir ? target_dir : "input");
    req.payload.__ptr  = buf;
    req.payload.__size = (int)sz;

    LOG("UPLOAD", "%s -> %s/%s (%ld bytes)",
        local_path, req.targetDir, req.filename, sz);

    int rc = soap_call_ns__uploadFile(soap, endpoint, NULL, &req, &res);
    free(buf);
    if (rc != SOAP_OK) { soap_print_fault(soap, stderr); return -1; }

    LOG("UPLOAD", "server reply: status=%d msg=%s saved=%s bytes=%ld",
        res.statusCode,
        res.statusMessage ? res.statusMessage : "",
        res.savedPath     ? res.savedPath     : "",
        res.bytesWritten);
    return res.statusCode;
}

static int op_download(struct soap *soap, const char *endpoint,
                       const char *remote_name, const char *source_dir,
                       const char *local_out)
{
    struct ns__DownloadFileRequest  req;
    struct ns__DownloadFileResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.filename  = (char *)remote_name;
    req.sourceDir = (char *)(source_dir ? source_dir : "output");

    LOG("DOWNLOAD", "%s/%s -> %s", req.sourceDir, req.filename, local_out);

    if (soap_call_ns__downloadFile(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    if (res.statusCode != 0) {
        LOG("DOWNLOAD", "ESEC: %s", res.statusMessage ? res.statusMessage : "");
        return -1;
    }
    if (dump_to_file(local_out, res.payload.__ptr, res.payload.__size) != 0)
        return -1;

    LOG("DOWNLOAD", "OK %ld bytes scrisi local in %s", res.bytesSent, local_out);
    return 0;
}

static int op_analyze(struct soap *soap, const char *endpoint,
                      const char *input_filename, int async,
                      int sr, int mels, int n_fft, int hop,
                      char *job_out_id)
{
    struct ns__AnalyzeAudioRequest  req;
    struct ns__AnalyzeAudioResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.inputFilename    = (char *)input_filename;
    req.targetSampleRate = sr;
    req.nMels            = mels;
    req.nFft             = n_fft;
    req.hopLength        = hop;
    req.async            = async;

    LOG("ANALYZE", "%s async=%d sr=%d mels=%d", input_filename, async, sr, mels);

    if (soap_call_ns__analyzeAudio(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    if (async) {
        LOG("ANALYZE", "QUEUED jobId=%s (%s)",
            res.jobId ? res.jobId : "?",
            res.statusMessage ? res.statusMessage : "");
        if (job_out_id && res.jobId) strncpy(job_out_id, res.jobId, 63);
        return 0;
    }
    if (res.statusCode == 0) {
        LOG("ANALYZE", "OK result=%s sr=%d dur=%.2fs mels=%d frames=%d",
            res.resultFilename ? res.resultFilename : "",
            res.sampleRate, res.durationSeconds, res.nMels, res.nFrames);
    } else {
        LOG("ANALYZE", "ESEC: %s", res.statusMessage ? res.statusMessage : "");
    }
    return res.statusCode;
}

static int op_status(struct soap *soap, const char *endpoint, const char *jid)
{
    struct ns__JobStatusRequest  req;
    struct ns__JobStatusResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.jobId = (char *)jid;

    if (soap_call_ns__getJobStatus(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("STATUS", "%s -> code=%d msg=%s prog=%d%% file=%s",
        jid, res.statusCode,
        res.statusMessage ? res.statusMessage : "",
        res.progressPercent,
        res.resultFilename ? res.resultFilename : "");
    return res.statusCode;
}

static int op_cancel(struct soap *soap, const char *endpoint, const char *jid)
{
    struct ns__CancelJobRequest  req;
    struct ns__CancelJobResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.jobId = (char *)jid;
    if (soap_call_ns__cancelJob(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("CANCEL", "%s -> %s", jid, res.statusMessage ? res.statusMessage : "");
    return res.statusCode;
}

static int op_meta(struct soap *soap, const char *endpoint, const char *fname)
{
    struct ns__GetAudioMetadataRequest  req;
    struct ns__GetAudioMetadataResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.filename = (char *)fname;
    if (soap_call_ns__getAudioMetadata(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    if (res.statusCode != 0) {
        LOG("META", "ESEC: %s", res.statusMessage ? res.statusMessage : "");
        return -1;
    }
    LOG("META", "%s -> %s sr=%d ch=%d bits=%d samples=%ld dur=%.2fs",
        fname, res.format ? res.format : "(?)",
        res.sampleRate, res.channels, res.bitsPerSample,
        res.numSamples, res.durationSeconds);
    return 0;
}

static int op_convert(struct soap *soap, const char *endpoint,
                      const char *in_name, const char *out_name,
                      int sr, int ch)
{
    struct ns__ConvertAudioRequest  req;
    struct ns__ConvertAudioResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.inputFilename    = (char *)in_name;
    req.outputFilename   = (char *)out_name;
    req.targetSampleRate = sr;
    req.targetChannels   = ch;
    if (soap_call_ns__convertAudio(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("CONVERT", "%s -> %s sr=%d ch=%d samples=%ld (%s)",
        in_name, out_name, res.sampleRate, res.channels, res.numSamples,
        res.statusMessage ? res.statusMessage : "");
    return res.statusCode;
}

static int op_frame(struct soap *soap, const char *endpoint,
                    const char *video, double ts, const char *out_png)
{
    struct ns__ExtractFrameRequest  req;
    struct ns__ExtractFrameResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.videoFilename    = (char *)video;
    req.timestampSeconds = ts;
    req.outputImageName  = (char *)out_png;
    if (soap_call_ns__extractVideoFrame(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("FRAME", "%s @%.2fs -> %s (%dx%d) %s",
        video, ts, out_png, res.frameWidth, res.frameHeight,
        res.statusMessage ? res.statusMessage : "");
    return res.statusCode;
}

/* op_chain = upload + analyze(sync) + download spectrograma rezultata */
static int op_chain(struct soap *soap, const char *endpoint,
                    const char *local_audio)
{
    LOG("CHAIN", "Demo bidirectional: %s", local_audio);
    if (op_upload(soap, endpoint, local_audio, "input") != 0) return -1;

    struct ns__AnalyzeAudioRequest  req;
    struct ns__AnalyzeAudioResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.inputFilename = (char *)base_name(local_audio);
    req.async = 0;
    if (soap_call_ns__analyzeAudio(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    if (res.statusCode != 0) {
        LOG("CHAIN", "Analyze ESEC: %s", res.statusMessage ? res.statusMessage : "");
        return -1;
    }
    LOG("CHAIN", "Analyze OK -> %s (%d Mel x %d frames)",
        res.resultFilename, res.nMels, res.nFrames);

    /* Local out: ./recv_<name> */
    char local_out[512];
    snprintf(local_out, sizeof(local_out), "./recv_%s", res.resultFilename);
    return op_download(soap, endpoint, res.resultFilename, "output", local_out);
}

/* ============================================================ */
/*  CLI dispatch                                                */
/* ============================================================ */

static void usage(const char *p)
{
    fprintf(stderr,
        "Utilizare: %s [-s URL] <comanda> [args]\n"
        "  upload         <local-file> [target-dir]\n"
        "  download       <remote-name> <source-dir> <local-out>\n"
        "  analyze        <remote-name> [sr] [mels]\n"
        "  analyze-async  <remote-name>\n"
        "  status         <jobId>\n"
        "  cancel         <jobId>\n"
        "  meta           <remote-name>\n"
        "  convert        <in-name> <out-name> [sr] [ch]\n"
        "  frame          <video-name> <timestamp> <out-png>\n"
        "  chain          <local-file>\n"
        "Env: PCD_SERVER pentru endpoint URL.\n",
        p);
}

int main(int argc, char *argv[])
{
    const char *endpoint = getenv(ENV_SERVER_KEY);
    if (!endpoint) endpoint = DEFAULT_ENDPOINT;

    int opt;
    while ((opt = getopt(argc, argv, "+s:h")) != -1) {
        switch (opt) {
        case 's': endpoint = optarg; break;
        case 'h': usage(argv[0]); return 0;
        default: return 1;
        }
    }
    if (optind >= argc) { usage(argv[0]); return 1; }

    char **a = argv + optind;
    int    n = argc - optind;

    struct soap soap;
    soap_init(&soap);
    soap.send_timeout = soap.recv_timeout = 600;
    soap.recv_maxlength = (size_t)512 * 1024 * 1024;

    LOG("INIT", "endpoint=%s", endpoint);

    int rc = -1;
    if (strcmp(a[0], "upload") == 0 && n >= 2) {
        rc = op_upload(&soap, endpoint, a[1], n > 2 ? a[2] : "input");
    } else if (strcmp(a[0], "download") == 0 && n >= 4) {
        rc = op_download(&soap, endpoint, a[1], a[2], a[3]);
    } else if (strcmp(a[0], "analyze") == 0 && n >= 2) {
        rc = op_analyze(&soap, endpoint, a[1], 0,
            n > 2 ? atoi(a[2]) : 0,
            n > 3 ? atoi(a[3]) : 0, 0, 0, NULL);
    } else if (strcmp(a[0], "analyze-async") == 0 && n >= 2) {
        char jid[64] = {0};
        rc = op_analyze(&soap, endpoint, a[1], 1, 0, 0, 0, 0, jid);
        if (rc == 0 && jid[0]) printf("JOB_ID=%s\n", jid);
    } else if (strcmp(a[0], "status") == 0 && n >= 2) {
        rc = op_status(&soap, endpoint, a[1]);
    } else if (strcmp(a[0], "cancel") == 0 && n >= 2) {
        rc = op_cancel(&soap, endpoint, a[1]);
    } else if (strcmp(a[0], "meta") == 0 && n >= 2) {
        rc = op_meta(&soap, endpoint, a[1]);
    } else if (strcmp(a[0], "convert") == 0 && n >= 3) {
        rc = op_convert(&soap, endpoint, a[1], a[2],
            n > 3 ? atoi(a[3]) : 0, n > 4 ? atoi(a[4]) : 0);
    } else if (strcmp(a[0], "frame") == 0 && n >= 4) {
        rc = op_frame(&soap, endpoint, a[1], atof(a[2]), a[3]);
    } else if (strcmp(a[0], "chain") == 0 && n >= 2) {
        rc = op_chain(&soap, endpoint, a[1]);
    } else {
        usage(argv[0]);
        rc = -1;
    }

    soap_destroy(&soap);
    soap_end(&soap);
    soap_done(&soap);
    return (rc == 0) ? 0 : 1;
}
