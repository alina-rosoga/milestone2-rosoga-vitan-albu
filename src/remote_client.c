/**
 * @file remote_client.c
 * @brief PCD T31 - Client remote (IN) cu transfer bidirectional de fisiere
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <stddef.h>
#include <time.h>

#include "pcd_cli.h"
#include "pcd_soap.h"
#include "ServiciulVideoSpectrograma.nsmap"

#include "server.h"
#include "util.h"

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,bugprone-easily-swappable-parameters,concurrency-mt-unsafe) */

#define DEFAULT_ENDPOINT "http://localhost:8080/soap"
#define ENV_SERVER_KEY   "PCD_SERVER"
#define EXIT_ERR_USAGE   1
#define RECV_PREFIX      "./recv_"

static const char *now_str(void)
{
    static char buf[TIMESTAMP_BUF_SIZE];
    time_t now = time(NULL);
    struct tm time_info;
    localtime_r(&now, &time_info);
    (void)strftime(buf, sizeof(buf), "%H:%M:%S", &time_info);
    return buf;
}

#define LOG(tag, fmt, ...) \
    do { \
        (void)fprintf(stdout, "[%s][%s] " fmt "\n", now_str(), tag, ##__VA_ARGS__); \
    } while (0)

static int slurp_file(const char *path, unsigned char **out_buf, long *out_sz)
{
    FILE *file_ptr = fopen(path, "rb");
    if (file_ptr == NULL) {
        perror("fopen");
        return ERR_FAILURE;
    }
    (void)fseek(file_ptr, 0, SEEK_END);
    long file_size = ftell(file_ptr);
    (void)fseek(file_ptr, 0, SEEK_SET);
    if (file_size < 0) {
        (void)fclose(file_ptr);
        return ERR_FAILURE;
    }
    unsigned char *buf = (unsigned char *)malloc((size_t)file_size);
    if (buf == NULL) {
        (void)fclose(file_ptr);
        return ERR_FAILURE;
    }
    if (fread(buf, SINGLE_ELEMENT, (size_t)file_size, file_ptr) !=
        (size_t)file_size) {
        (void)fclose(file_ptr);
        free(buf);
        return ERR_FAILURE;
    }
    (void)fclose(file_ptr);
    *out_buf = buf;
    *out_sz = file_size;
    return ERR_SUCCESS;
}

static int dump_to_file(const char *path, const unsigned char *buf, long file_size)
{
    FILE *file_ptr = fopen(path, "wb");
    if (file_ptr == NULL) {
        perror("fopen out");
        return ERR_FAILURE;
    }
    if (fwrite(buf, SINGLE_ELEMENT, (size_t)file_size, file_ptr) !=
        (size_t)file_size) {
        (void)fclose(file_ptr);
        return ERR_FAILURE;
    }
    (void)fclose(file_ptr);
    return ERR_SUCCESS;
}

static const char *base_name(const char *path)
{
    const char *ptr = strrchr(path, '/');
    return (ptr != NULL) ? ptr + PATH_SEP_OFFSET : path;
}

static int op_upload(struct soap *soap, const char *endpoint,
                     const char *local_path, const char *target_dir)
{
    unsigned char *buf = NULL;
    long file_size = 0;
    if (slurp_file(local_path, &buf, &file_size) != ERR_SUCCESS) {
        return ERR_FAILURE;
    }

    struct ns__UploadFileRequest  req;
    struct ns__UploadFileResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.filename = (char *)base_name(local_path);
    req.targetDir = (char *)(target_dir != NULL ? target_dir : "input");
    req.payload.__ptr = buf;
    req.payload.__size = (int)file_size;

    LOG("UPLOAD", "%s -> %s/%s (%ld bytes)",
        local_path, req.targetDir, req.filename, file_size);

    int ret_code = soap_call_ns__uploadFile(soap, endpoint, NULL, &req, &res);
    free(buf);
    if (ret_code != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }

    LOG("UPLOAD", "server reply: status=%d msg=%s saved=%s bytes=%ld",
        res.statusCode,
        res.statusMessage != NULL ? res.statusMessage : "",
        res.savedPath != NULL ? res.savedPath : "",
        res.bytesWritten);
    return res.statusCode;
}

static int op_download(struct soap *soap, const char *endpoint,
                       const char *remote_name, const char *source_dir,
                       const char *local_out)
{
    struct ns__DownloadFileRequest  req;
    struct ns__DownloadFileResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.filename = (char *)remote_name;
    req.sourceDir = (char *)(source_dir != NULL ? source_dir : "output");

    LOG("DOWNLOAD", "%s/%s -> %s", req.sourceDir, req.filename, local_out);

    if (soap_call_ns__downloadFile(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    if (res.statusCode != ERR_SUCCESS) {
        LOG("DOWNLOAD", "ESEC: %s", res.statusMessage != NULL ? res.statusMessage : "");
        return ERR_FAILURE;
    }
    if (dump_to_file(local_out, res.payload.__ptr, res.payload.__size) != ERR_SUCCESS) {
        return ERR_FAILURE;
    }

    LOG("DOWNLOAD", "OK %ld bytes scrisi local in %s", res.bytesSent, local_out);
    return ERR_SUCCESS;
}

static int log_analyze_async_result(const struct ns__AnalyzeAudioResponse *res)
{
    LOG("ANALYZE", "QUEUED jobId=%s (%s)",
        res->jobId != NULL ? res->jobId : "?",
        res->statusMessage != NULL ? res->statusMessage : "");
    return ERR_SUCCESS;
}

static int log_analyze_sync_result(const struct ns__AnalyzeAudioResponse *res)
{
    if (res->statusCode == ERR_SUCCESS) {
        LOG("ANALYZE", "OK result=%s sr=%d dur=%.2fs mels=%d frames=%d",
            res->resultFilename != NULL ? res->resultFilename : "",
            res->sampleRate, res->durationSeconds, res->nMels, res->nFrames);
    } else {
        LOG("ANALYZE", "ESEC: %s", res->statusMessage != NULL ? res->statusMessage : "");
    }
    return res->statusCode;
}

static int op_analyze(struct soap *soap, const char *endpoint,
                      const char *input_filename, int async,
                      int sample_rate, int mel_bands, int n_fft, int hop_len,
                      char *job_out_id)
{
    struct ns__AnalyzeAudioRequest  req;
    struct ns__AnalyzeAudioResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.inputFilename = (char *)input_filename;
    req.targetSampleRate = sample_rate;
    req.nMels = mel_bands;
    req.nFft = n_fft;
    req.hopLength = hop_len;
    req.async = async;

    LOG("ANALYZE", "%s async=%d sr=%d mels=%d",
        input_filename, async, sample_rate, mel_bands);

    if (soap_call_ns__analyzeAudio(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    if (async) {
        if (job_out_id != NULL && res.jobId != NULL) {
            safe_strncpy(job_out_id, res.jobId, JOB_ID_COPY_LEN + NUL_TERM_OFFSET);
        }
        return log_analyze_async_result(&res);
    }
    return log_analyze_sync_result(&res);
}

static int op_status(struct soap *soap, const char *endpoint, const char *jid)
{
    struct ns__JobStatusRequest  req;
    struct ns__JobStatusResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.jobId = (char *)jid;

    if (soap_call_ns__getJobStatus(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("STATUS", "%s -> code=%d msg=%s prog=%d%% file=%s",
        jid, res.statusCode,
        res.statusMessage != NULL ? res.statusMessage : "",
        res.progressPercent,
        res.resultFilename != NULL ? res.resultFilename : "");
    return res.statusCode;
}

static int op_cancel(struct soap *soap, const char *endpoint, const char *jid)
{
    struct ns__CancelJobRequest  req;
    struct ns__CancelJobResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.jobId = (char *)jid;
    if (soap_call_ns__cancelJob(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("CANCEL", "%s -> %s", jid, res.statusMessage != NULL ? res.statusMessage : "");
    return res.statusCode;
}

static int op_meta(struct soap *soap, const char *endpoint, const char *fname)
{
    struct ns__GetAudioMetadataRequest  req;
    struct ns__GetAudioMetadataResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.filename = (char *)fname;
    if (soap_call_ns__getAudioMetadata(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    if (res.statusCode != ERR_SUCCESS) {
        LOG("META", "ESEC: %s", res.statusMessage != NULL ? res.statusMessage : "");
        return ERR_FAILURE;
    }
    LOG("META", "%s -> %s sr=%d ch=%d bits=%d samples=%ld dur=%.2fs",
        fname, res.format != NULL ? res.format : "(?)",
        res.sampleRate, res.channels, res.bitsPerSample,
        res.numSamples, res.durationSeconds);
    return ERR_SUCCESS;
}

static int op_convert(struct soap *soap, const char *endpoint,
                      const char *in_name, const char *out_name,
                      int sample_rate, int num_channels)
{
    struct ns__ConvertAudioRequest  req;
    struct ns__ConvertAudioResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.inputFilename = (char *)in_name;
    req.outputFilename = (char *)out_name;
    req.targetSampleRate = sample_rate;
    req.targetChannels = num_channels;
    if (soap_call_ns__convertAudio(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("CONVERT", "%s -> %s sr=%d ch=%d samples=%ld (%s)",
        in_name, out_name, res.sampleRate, res.channels, res.numSamples,
        res.statusMessage != NULL ? res.statusMessage : "");
    return res.statusCode;
}

static int op_frame(struct soap *soap, const char *endpoint,
                    const char *video, double timestamp, const char *out_png)
{
    struct ns__ExtractFrameRequest  req;
    struct ns__ExtractFrameResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.videoFilename = (char *)video;
    req.timestampSeconds = timestamp;
    req.outputImageName = (char *)out_png;
    if (soap_call_ns__extractVideoFrame(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("FRAME", "%s @%.2fs -> %s (%dx%d) %s",
        video, timestamp, out_png, res.frameWidth, res.frameHeight,
        res.statusMessage != NULL ? res.statusMessage : "");
    return res.statusCode;
}

static int op_chain(struct soap *soap, const char *endpoint,
                    const char *local_audio)
{
    LOG("CHAIN", "Demo bidirectional: %s", local_audio);
    if (op_upload(soap, endpoint, local_audio, "input") != ERR_SUCCESS) {
        return ERR_FAILURE;
    }

    struct ns__AnalyzeAudioRequest  req;
    struct ns__AnalyzeAudioResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.inputFilename = (char *)base_name(local_audio);
    req.async = ERR_SUCCESS;
    if (soap_call_ns__analyzeAudio(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    if (res.statusCode != ERR_SUCCESS) {
        LOG("CHAIN", "Analyze ESEC: %s", res.statusMessage != NULL ? res.statusMessage : "");
        return ERR_FAILURE;
    }
    LOG("CHAIN", "Analyze OK -> %s (%d Mel x %d frames)",
        res.resultFilename, res.nMels, res.nFrames);

    char local_out[PATH_BUF_SIZE];
    (void)snprintf(local_out, sizeof(local_out), "%s%s",
                   RECV_PREFIX, res.resultFilename);
    return op_download(soap, endpoint, res.resultFilename, "output", local_out);
}

static void usage(const char *prog)
{
    (void)fprintf(stderr,
        "Utilizare: %s [-s URL] [comanda [args...]]\n"
        "  Fara comanda -> meniu interactiv cu toate operatiile\n\n"
        "Comenzi disponibile:\n"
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
        prog);
}

typedef int (*remote_cmd_fn)(struct soap *soap, const char *endpoint,
                             char **args, int n_args);

typedef struct {
    const char    *name;
    int            min_args;
    remote_cmd_fn  run;
} remote_cmd_def_t;

static int run_cmd_upload(struct soap *soap, const char *endpoint,
                          char **args, int n_args)
{
    const char *target = (n_args > MIN_CLI_ARGS) ? args[INDEX_SECOND] : "input";
    return op_upload(soap, endpoint, args[INDEX_FIRST], target);
}

static int run_cmd_download(struct soap *soap, const char *endpoint,
                            char **args, int n_args)
{
    (void)n_args;
    return op_download(soap, endpoint,
                       args[INDEX_FIRST], args[INDEX_SECOND], args[INDEX_THIRD]);
}

static int run_cmd_analyze(struct soap *soap, const char *endpoint,
                           char **args, int n_args)
{
    int sample_rate = (n_args > MIN_CLI_ARGS) ? safe_atoi(args[INDEX_SECOND]) : 0;
    int mel_bands = (n_args > MIN_CLI_ARGS_TWO) ? safe_atoi(args[INDEX_THIRD]) : 0;
    return op_analyze(soap, endpoint, args[INDEX_FIRST], ERR_SUCCESS,
                      sample_rate, mel_bands, 0, 0, NULL);
}

static int run_cmd_analyze_async(struct soap *soap, const char *endpoint,
                                 char **args, int n_args)
{
    char job_id[MENU_JOB_BUF_SIZE] = {0};
    int ret_code;

    (void)n_args;
    ret_code = op_analyze(soap, endpoint, args[INDEX_FIRST], ASYNC_MODE_ON,
                          0, 0, 0, 0, job_id);
    if (ret_code == ERR_SUCCESS && job_id[0] != '\0') {
        (void)printf("JOB_ID=%s\n", job_id);
    }
    return ret_code;
}

static int run_cmd_status(struct soap *soap, const char *endpoint,
                          char **args, int n_args)
{
    (void)n_args;
    return op_status(soap, endpoint, args[INDEX_FIRST]);
}

static int run_cmd_cancel(struct soap *soap, const char *endpoint,
                          char **args, int n_args)
{
    (void)n_args;
    return op_cancel(soap, endpoint, args[INDEX_FIRST]);
}

static int run_cmd_meta(struct soap *soap, const char *endpoint,
                        char **args, int n_args)
{
    (void)n_args;
    return op_meta(soap, endpoint, args[INDEX_FIRST]);
}

static int run_cmd_convert(struct soap *soap, const char *endpoint,
                           char **args, int n_args)
{
    int sample_rate = (n_args > MIN_CLI_ARGS_TWO) ? safe_atoi(args[INDEX_THIRD]) : 0;
    int num_channels = (n_args > MIN_CLI_ARGS_THREE) ?
                       safe_atoi(args[INDEX_FOURTH]) : 0;
    return op_convert(soap, endpoint, args[INDEX_FIRST], args[INDEX_SECOND],
                      sample_rate, num_channels);
}

static int run_cmd_frame(struct soap *soap, const char *endpoint,
                         char **args, int n_args)
{
    (void)n_args;
    return op_frame(soap, endpoint, args[INDEX_FIRST],
                  safe_atof(args[INDEX_SECOND]), args[INDEX_THIRD]);
}

static int run_cmd_chain(struct soap *soap, const char *endpoint,
                         char **args, int n_args)
{
    (void)n_args;
    return op_chain(soap, endpoint, args[INDEX_FIRST]);
}

static const remote_cmd_def_t g_remote_cmds[] = {
    { "upload",         MIN_CLI_ARGS,         run_cmd_upload },
    { "download",       MIN_CLI_ARGS_THREE,   run_cmd_download },
    { "analyze",        MIN_CLI_ARGS,         run_cmd_analyze },
    { "analyze-async",  MIN_CLI_ARGS,         run_cmd_analyze_async },
    { "status",         MIN_CLI_ARGS,         run_cmd_status },
    { "cancel",         MIN_CLI_ARGS,         run_cmd_cancel },
    { "meta",           MIN_CLI_ARGS,         run_cmd_meta },
    { "convert",        MIN_CLI_ARGS_TWO,     run_cmd_convert },
    { "frame",          MIN_CLI_ARGS_THREE,   run_cmd_frame },
    { "chain",          MIN_CLI_ARGS,         run_cmd_chain },
};

/* ============================================================ */
/*  Citire linie din stdin (utilitara pentru meniu interactiv)    */
/* ============================================================ */

static int read_line(char *buf, size_t bufsz)
{
    if (fgets(buf, (int)bufsz, stdin) == NULL) {
        return ERR_FAILURE;
    }
    size_t line_len = strlen(buf);
    while (line_len > 0U &&
           (buf[line_len - TRIM_CHAR_OFFSET] == '\n' ||
            buf[line_len - TRIM_CHAR_OFFSET] == '\r')) {
        buf[--line_len] = '\0';
    }
    return (int)line_len;
}

/* ============================================================ */
/*  Meniu interactiv remote_client (interfata text)              */
/* ============================================================ */

/**
 * Tipuri de optiuni disponibile in meniul interactiv.
 * Aceleasi operatii ca in modul CLI, dar cu interfata prietenoasa.
 */
typedef enum {
    RMENU_EXIT          = 0,
    RMENU_UPLOAD        = 1,
    RMENU_DOWNLOAD      = 2,
    RMENU_ANALYZE       = 3,
    RMENU_ANALYZE_ASYNC = 4,
    RMENU_STATUS        = 5,
    RMENU_CANCEL        = 6,
    RMENU_META          = 7,
    RMENU_CONVERT       = 8,
    RMENU_FRAME         = 9,
    RMENU_CHAIN         = 10
} remote_menu_opt_t;

/**
 * Afiseaza meniul interactiv cu toate operatiile disponibile.
 */
static void show_remote_menu(void)
{
    (void)fprintf(stdout,
        "\n=== PCD T31 - CLIENT REMOTE (IN) - MENIU INTERACTIV ===\n"
        "  1) upload          - Incarca fisier pe server\n"
        "  2) download        - Descarca fisier de pe server\n"
        "  3) analyze (sinc)  - Analiza spectrograma (sincron)\n"
        "  4) analyze (async) - Analiza spectrograma (asincrona)\n"
        "  5) status job      - Verifica starea unui job\n"
        "  6) cancel job      - Anuleaza un job\n"
        "  7) metadata audio  - Afiseaza metadate fisier audio\n"
        "  8) convert audio   - Converteste format audio\n"
        "  9) extract frame   - Extrage cadru din video\n"
        " 10) chain           - Flux complet: upload+analiza+download\n"
        "  0) exit\n"
        "Optiune: ");
    (void)fflush(stdout);
}

/**
 * Bucla interactiva a clientului remote.
 * Citeste optiunea utilizatorului, solicita parametrii necesari
 * si apeleaza operatia SOAP corespunzatoare.
 */
static void interactive_loop(struct soap *soap, const char *endpoint)
{
    char line[LINE_BUF_SIZE];
    char buf1[PATH_BUF_SIZE], buf2[PATH_BUF_SIZE], buf3[PATH_BUF_SIZE];

    for (;;) {
        show_remote_menu();
        if (read_line(line, sizeof(line)) < 0) {
            break;
        }

        remote_menu_opt_t menu_opt = (remote_menu_opt_t)safe_atoi(line);

        switch (menu_opt) {
        case RMENU_EXIT:
            return;

        case RMENU_UPLOAD:
            (void)fprintf(stdout, "Cale fisier local: ");
            if (read_line(buf1, sizeof(buf1)) <= 0) { break; }
            (void)fprintf(stdout, "Director destinatie (input/output) [input]: ");
            if (read_line(buf2, sizeof(buf2)) <= 0) {
                safe_strncpy(buf2, "input", sizeof(buf2));
            }
            op_upload(soap, endpoint, buf1, buf2);
            break;

        case RMENU_DOWNLOAD:
            (void)fprintf(stdout, "Nume fisier remote: ");
            if (read_line(buf1, sizeof(buf1)) <= 0) { break; }
            (void)fprintf(stdout, "Director sursa (input/output) [output]: ");
            if (read_line(buf2, sizeof(buf2)) <= 0) {
                safe_strncpy(buf2, "output", sizeof(buf2));
            }
            (void)fprintf(stdout, "Cale fisier local de salvare: ");
            if (read_line(buf3, sizeof(buf3)) <= 0) { break; }
            op_download(soap, endpoint, buf1, buf2, buf3);
            break;

        case RMENU_ANALYZE:
            (void)fprintf(stdout, "Nume fisier audio (pe server): ");
            if (read_line(buf1, sizeof(buf1)) <= 0) { break; }
            (void)fprintf(stdout, "Sample rate (0=implicit): ");
            if (read_line(buf2, sizeof(buf2)) <= 0) { buf2[0] = '0'; buf2[1] = '\0'; }
            (void)fprintf(stdout, "Nr benzi Mel (0=implicit): ");
            if (read_line(buf3, sizeof(buf3)) <= 0) { buf3[0] = '0'; buf3[1] = '\0'; }
            op_analyze(soap, endpoint, buf1, 0,
                       safe_atoi(buf2), safe_atoi(buf3), 0, 0, NULL);
            break;

        case RMENU_ANALYZE_ASYNC: {
            char job_id[MENU_JOB_BUF_SIZE] = {0};
            (void)fprintf(stdout, "Nume fisier audio (pe server): ");
            if (read_line(buf1, sizeof(buf1)) <= 0) { break; }
            op_analyze(soap, endpoint, buf1, ASYNC_MODE_ON,
                       0, 0, 0, 0, job_id);
            if (job_id[0] != '\0') {
                (void)fprintf(stdout, "Job ID returnat: %s\n", job_id);
            }
            break;
        }

        case RMENU_STATUS:
            (void)fprintf(stdout, "Job ID: ");
            if (read_line(buf1, sizeof(buf1)) <= 0) { break; }
            op_status(soap, endpoint, buf1);
            break;

        case RMENU_CANCEL:
            (void)fprintf(stdout, "Job ID de anulat: ");
            if (read_line(buf1, sizeof(buf1)) <= 0) { break; }
            op_cancel(soap, endpoint, buf1);
            break;

        case RMENU_META:
            (void)fprintf(stdout, "Nume fisier audio (pe server): ");
            if (read_line(buf1, sizeof(buf1)) <= 0) { break; }
            op_meta(soap, endpoint, buf1);
            break;

        case RMENU_CONVERT:
            (void)fprintf(stdout, "Fisier intrare (pe server): ");
            if (read_line(buf1, sizeof(buf1)) <= 0) { break; }
            (void)fprintf(stdout, "Fisier iesire (pe server): ");
            if (read_line(buf2, sizeof(buf2)) <= 0) { break; }
            (void)fprintf(stdout, "Sample rate (0=pastrat): ");
            if (read_line(buf3, sizeof(buf3)) <= 0) { buf3[0] = '0'; buf3[1] = '\0'; }
            (void)fprintf(stdout, "Nr canale (0=mono): ");
            if (read_line(line, sizeof(line)) <= 0) { line[0] = '0'; line[1] = '\0'; }
            op_convert(soap, endpoint, buf1, buf2,
                       safe_atoi(buf3), safe_atoi(line));
            break;

        case RMENU_FRAME:
            (void)fprintf(stdout, "Fisier video (pe server): ");
            if (read_line(buf1, sizeof(buf1)) <= 0) { break; }
            (void)fprintf(stdout, "Timestamp (secunde): ");
            if (read_line(buf2, sizeof(buf2)) <= 0) { break; }
            (void)fprintf(stdout, "Nume PNG iesire: ");
            if (read_line(buf3, sizeof(buf3)) <= 0) { break; }
            op_frame(soap, endpoint, buf1, safe_atof(buf2), buf3);
            break;

        case RMENU_CHAIN:
            (void)fprintf(stdout, "Cale fisier audio local: ");
            if (read_line(buf1, sizeof(buf1)) <= 0) { break; }
            op_chain(soap, endpoint, buf1);
            break;

        default:
            (void)fprintf(stdout, "Optiune necunoscuta.\n");
            break;
        }
    }
}

static int dispatch_command(struct soap *soap, const char *endpoint,
                            const char *cmd, char **args, int n_args)
{
    size_t idx;

    for (idx = 0U; idx < sizeof(g_remote_cmds) / sizeof(g_remote_cmds[0]); idx++) {
        if (strcmp(cmd, g_remote_cmds[idx].name) != 0) {
            continue;
        }
        if (n_args < g_remote_cmds[idx].min_args) {
            usage("remote_client");
            return ERR_FAILURE;
        }
        return g_remote_cmds[idx].run(soap, endpoint, args, n_args);
    }
    usage("remote_client");
    return ERR_FAILURE;
}

int main(int argc, char *argv[])
{
    /* safe: called before threads start */
    const char *endpoint = getenv(ENV_SERVER_KEY);
    if (endpoint == NULL) {
        endpoint = DEFAULT_ENDPOINT;
    }

    int opt;
    /* safe: single-threaded CLI parsing */
    while ((opt = getopt(argc, argv, "+s:h")) != GETOPT_DONE) {
        switch (opt) {
        case 's':
            endpoint = optarg;
            break;
        case 'h':
            usage(argv[0]);
            return EXIT_SUCCESS;
        default:
            return EXIT_ERR_USAGE;
        }
    }
    struct soap soap;
    soap_init(&soap);
    soap.send_timeout = SOAP_TIMEOUT_LONG_SEC;
    soap.recv_timeout = SOAP_TIMEOUT_LONG_SEC;
    soap.recv_maxlength = SOAP_MAX_MSG_SIZE;

    LOG("INIT", "endpoint=%s", endpoint);

    int ret_code = ERR_SUCCESS;

    if (optind >= argc) {
        /* Fara comanda CLI -> lansam meniul interactiv */
        interactive_loop(&soap, endpoint);
    } else {
        /* Mod CLI: dispatch comanda direct */
        char **cmd_args = argv + optind;
        int n_cmd_args = argc - optind;
        ret_code = dispatch_command(&soap, endpoint, cmd_args[INDEX_FIRST],
                                    cmd_args + INDEX_SECOND,
                                    n_cmd_args - INDEX_SECOND);
    }

    soap_destroy(&soap);
    soap_end(&soap);
    soap_done(&soap);
    return (ret_code == ERR_SUCCESS) ? EXIT_SUCCESS : EXIT_FAILURE;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,bugprone-easily-swappable-parameters,concurrency-mt-unsafe) */
