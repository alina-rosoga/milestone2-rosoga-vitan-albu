/**
 * @file admin_client.c
 * @brief PCD T31 - Admin client (UX) - Milestone 2
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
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

typedef enum {
    MENU_OPT_EXIT        = 0,
    MENU_OPT_PING        = 1,
    MENU_OPT_STATUS      = 2,
    MENU_OPT_CONFIG      = 3,
    MENU_OPT_SET_LOG     = 4,
    MENU_OPT_QUEUE_STATS = 5,
    MENU_OPT_LIST_FILES  = 6,
    MENU_OPT_DELETE_FILE = 7,
    MENU_OPT_CLEAR_OUT   = 8,
    MENU_OPT_JOB_STATUS  = 9,
    MENU_OPT_CANCEL_JOB  = 10
} menu_option_t;

static const char *now_str(void)
{
    static char buf[TIMESTAMP_BUF_SIZE];
    time_t now = time(NULL);
    struct tm time_info;
    localtime_r(&now, &time_info);
    (void)strftime(buf, sizeof(buf), "%H:%M:%S", &time_info);
    return buf;
}

#define LOG(prefix, fmt, ...) \
    do { \
        (void)fprintf(stdout, "[%s][%s] " fmt "\n", now_str(), prefix, ##__VA_ARGS__); \
    } while (0)

static int cmd_ping(struct soap *soap, const char *endpoint, const char *tag)
{
    struct ns__PingRequest  req;
    struct ns__PingResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.clientTag = (char *)(tag != NULL ? tag : "admin_client");

    if (soap_call_ns__pingServer(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("PING", "%s | server %s | epoch %ld",
        res.statusMessage != NULL ? res.statusMessage : "(null)",
        res.serverVersion != NULL ? res.serverVersion : "(unknown)",
        res.serverEpoch);
    return ERR_SUCCESS;
}

static int cmd_status(struct soap *soap, const char *endpoint)
{
    struct ns__ServerStatusRequest  req;
    struct ns__ServerStatusResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.verbose = VERBOSE_ENABLED;

    if (soap_call_ns__getServerStatus(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("STATUS",
        "host=%s uptime=%lds workers=%d queued=%d done=%d failed=%d mem=%ldKB",
        res.hostname != NULL ? res.hostname : "(?)",
        res.uptimeSeconds, res.activeWorkers,
        res.queuedJobs, res.completedJobs, res.failedJobs,
        res.memoryKB);
    return ERR_SUCCESS;
}

static int cmd_config(struct soap *soap, const char *endpoint)
{
    struct ns__ConfigRequest  req;
    struct ns__ConfigResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));

    if (soap_call_ns__getServerConfig(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("CONFIG", "port=%d workers=%d log=%d", res.port, res.maxWorkers, res.logLevel);
    LOG("CONFIG", "input=%s", res.inputDir != NULL ? res.inputDir : "(?)");
    LOG("CONFIG", "output=%s", res.outputDir != NULL ? res.outputDir : "(?)");
    LOG("CONFIG", "endpoint=%s", res.soapEndpoint != NULL ? res.soapEndpoint : "(?)");
    return ERR_SUCCESS;
}

static int cmd_set_log(struct soap *soap, const char *endpoint, int new_lvl)
{
    struct ns__SetLogLevelRequest  req;
    struct ns__SetLogLevelResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.newLogLevel = new_lvl;

    if (soap_call_ns__setLogLevel(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("SET-LOG", "old=%d new=%d (%s)", res.oldLogLevel, new_lvl,
        res.statusMessage != NULL ? res.statusMessage : "");
    return res.statusCode;
}

static int cmd_queue_stats(struct soap *soap, const char *endpoint)
{
    struct ns__QueueStatsRequest  req;
    struct ns__QueueStatsResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));

    if (soap_call_ns__getQueueStats(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("QUEUE", "workers=%d queued=%d running=%d done=%d failed=%d cancelled=%d",
        res.workerThreads, res.queued, res.running,
        res.completed, res.failed, res.cancelled);
    return ERR_SUCCESS;
}

static int cmd_list_files(struct soap *soap, const char *endpoint, const char *dir)
{
    struct ns__ListFilesRequest  req;
    struct ns__ListFilesResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.dir = (char *)dir;

    if (soap_call_ns__listServerFiles(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    if (res.statusCode != ERR_SUCCESS) {
        LOG("LIST", "ESEC: %s", res.statusMessage);
        return ERR_FAILURE;
    }
    (void)fprintf(stdout, "[%s][LIST] %s (%d fisiere):\n",
            now_str(), dir, res.entries.__size);
    for (int idx = 0; idx < res.entries.__size; idx++) {
        struct ns__FileEntry *entry = &res.entries.__ptr[idx];
        char time_buf[TIMESTAMP_BUF_SIZE];
        struct tm time_info;
        time_t mtime = (time_t)entry->mtime;
        localtime_r(&mtime, &time_info);
        (void)strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M", &time_info);
        (void)fprintf(stdout, "  %-40s %10ld B  %s\n",
                entry->name != NULL ? entry->name : "?",
                entry->size, time_buf);
    }
    return ERR_SUCCESS;
}

static int cmd_delete_file(struct soap *soap, const char *endpoint,
                           const char *dir, const char *name)
{
    struct ns__DeleteFileRequest  req;
    struct ns__DeleteFileResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.dir = (char *)dir;
    req.filename = (char *)name;

    if (soap_call_ns__deleteServerFile(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("DELETE", "%s/%s -> %s (%d)", dir, name,
        res.statusMessage != NULL ? res.statusMessage : "", res.statusCode);
    return res.statusCode;
}

static int cmd_clear_output(struct soap *soap, const char *endpoint)
{
    struct ns__ClearOutputRequest  req;
    struct ns__ClearOutputResponse res;
    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));
    req.confirm = VERBOSE_ENABLED;

    if (soap_call_ns__clearOutputDir(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return ERR_FAILURE;
    }
    LOG("CLEAR", "deleted=%d freed=%ld B (%s)",
        res.filesDeleted, res.bytesFreed,
        res.statusMessage != NULL ? res.statusMessage : "");
    return res.statusCode;
}

static int cmd_job_status(struct soap *soap, const char *endpoint, const char *jid)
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
    LOG("JOB", "%s -> code=%d msg=%s progress=%d%% file=%s",
        jid, res.statusCode,
        res.statusMessage != NULL ? res.statusMessage : "",
        res.progressPercent,
        res.resultFilename != NULL ? res.resultFilename : "");
    return ERR_SUCCESS;
}

static int cmd_cancel_job(struct soap *soap, const char *endpoint, const char *jid)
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
    LOG("CANCEL", "%s -> %s (%d)", jid,
        res.statusMessage != NULL ? res.statusMessage : "", res.statusCode);
    return res.statusCode;
}

static void show_menu(void)
{
    (void)fprintf(stdout,
        "\n=== PCD T31 - ADMIN CLIENT (UX) ===\n"
        "  1) ping\n"
        "  2) status server\n"
        "  3) get config\n"
        "  4) set log level\n"
        "  5) queue stats\n"
        "  6) list files (input/output)\n"
        "  7) delete file (input/output)\n"
        "  8) clear output\n"
        "  9) job status\n"
        " 10) cancel job\n"
        "  0) exit\n"
        "Optiune: ");
    (void)fflush(stdout);
}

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

static void handle_option_ping(struct soap *soap, const char *endpoint)
{
    (void)fprintf(stdout, "Tag (optional): ");
    char tag_buf[TAG_BUF_SIZE] = "";
    (void)read_line(tag_buf, sizeof(tag_buf));
    cmd_ping(soap, endpoint, tag_buf[0] != '\0' ? tag_buf : NULL);
}

static void handle_option_set_log(struct soap *soap, const char *endpoint)
{
    (void)fprintf(stdout, "Noul log level (0/1/2): ");
    char level_buf[MENU_LOG_BUF_SIZE];
    if (read_line(level_buf, sizeof(level_buf)) > 0) {
        cmd_set_log(soap, endpoint, safe_atoi(level_buf));
    }
}

static void handle_option_list_files(struct soap *soap, const char *endpoint)
{
    (void)fprintf(stdout, "Director (input/output): ");
    char dir_buf[MENU_DIR_BUF_SIZE];
    if (read_line(dir_buf, sizeof(dir_buf)) > 0) {
        cmd_list_files(soap, endpoint, dir_buf);
    }
}

static void handle_option_delete_file(struct soap *soap, const char *endpoint)
{
    char dir_buf[MENU_DIR_BUF_SIZE];
    char name_buf[LINE_BUF_SIZE];
    (void)fprintf(stdout, "Director (input/output): ");
    (void)read_line(dir_buf, sizeof(dir_buf));
    (void)fprintf(stdout, "Nume fisier: ");
    (void)read_line(name_buf, sizeof(name_buf));
    if (dir_buf[0] != '\0' && name_buf[0] != '\0') {
        cmd_delete_file(soap, endpoint, dir_buf, name_buf);
    }
}

static void handle_option_clear_output(struct soap *soap, const char *endpoint)
{
    char confirm_buf[MENU_DIR_BUF_SIZE];
    (void)fprintf(stdout, "Confirma stergere completa output [yes]: ");
    (void)read_line(confirm_buf, sizeof(confirm_buf));
    if (strcmp(confirm_buf, "yes") == 0) {
        cmd_clear_output(soap, endpoint);
    } else {
        (void)fprintf(stdout, "Anulat.\n");
    }
}

static void handle_option_job_status(struct soap *soap, const char *endpoint)
{
    (void)fprintf(stdout, "Job ID: ");
    char job_buf[MENU_JOB_BUF_SIZE];
    if (read_line(job_buf, sizeof(job_buf)) > 0) {
        cmd_job_status(soap, endpoint, job_buf);
    }
}

static void handle_option_cancel_job(struct soap *soap, const char *endpoint)
{
    (void)fprintf(stdout, "Job ID: ");
    char job_buf[MENU_JOB_BUF_SIZE];
    if (read_line(job_buf, sizeof(job_buf)) > 0) {
        cmd_cancel_job(soap, endpoint, job_buf);
    }
}

static void interactive_loop(struct soap *soap, const char *endpoint)
{
    for (;;) {
        show_menu();
        char line[LINE_BUF_SIZE];
        if (read_line(line, sizeof(line)) < 0) {
            break;
        }
        menu_option_t opt = (menu_option_t)safe_atoi(line);
        switch (opt) {
        case MENU_OPT_EXIT:
            return;
        case MENU_OPT_PING:
            handle_option_ping(soap, endpoint);
            break;
        case MENU_OPT_STATUS:
            cmd_status(soap, endpoint);
            break;
        case MENU_OPT_CONFIG:
            cmd_config(soap, endpoint);
            break;
        case MENU_OPT_SET_LOG:
            handle_option_set_log(soap, endpoint);
            break;
        case MENU_OPT_QUEUE_STATS:
            cmd_queue_stats(soap, endpoint);
            break;
        case MENU_OPT_LIST_FILES:
            handle_option_list_files(soap, endpoint);
            break;
        case MENU_OPT_DELETE_FILE:
            handle_option_delete_file(soap, endpoint);
            break;
        case MENU_OPT_CLEAR_OUT:
            handle_option_clear_output(soap, endpoint);
            break;
        case MENU_OPT_JOB_STATUS:
            handle_option_job_status(soap, endpoint);
            break;
        case MENU_OPT_CANCEL_JOB:
            handle_option_cancel_job(soap, endpoint);
            break;
        default:
            (void)fprintf(stdout, "Optiune necunoscuta.\n");
            break;
        }
    }
}

static int dispatch_cli(struct soap *soap, const char *endpoint,
                        int argc, char **argv)
{
    const char *cmd = argv[0];
    if (strcmp(cmd, "ping") == 0) {
        return cmd_ping(soap, endpoint, argc > MIN_CLI_ARGS ? argv[INDEX_FIRST] : NULL);
    }
    if (strcmp(cmd, "status") == 0) {
        return cmd_status(soap, endpoint);
    }
    if (strcmp(cmd, "config") == 0) {
        return cmd_config(soap, endpoint);
    }
    if (strcmp(cmd, "set-log") == 0 && argc > MIN_CLI_ARGS) {
        return cmd_set_log(soap, endpoint, safe_atoi(argv[INDEX_FIRST]));
    }
    if (strcmp(cmd, "queue-stats") == 0) {
        return cmd_queue_stats(soap, endpoint);
    }
    if (strcmp(cmd, "list-files") == 0 && argc > MIN_CLI_ARGS) {
        return cmd_list_files(soap, endpoint, argv[INDEX_FIRST]);
    }
    if (strcmp(cmd, "delete-file") == 0 && argc > MIN_CLI_ARGS_TWO) {
        return cmd_delete_file(soap, endpoint, argv[INDEX_FIRST], argv[INDEX_SECOND]);
    }
    if (strcmp(cmd, "clear-output") == 0) {
        return cmd_clear_output(soap, endpoint);
    }
    if (strcmp(cmd, "job-status") == 0 && argc > MIN_CLI_ARGS) {
        return cmd_job_status(soap, endpoint, argv[INDEX_FIRST]);
    }
    if (strcmp(cmd, "cancel-job") == 0 && argc > MIN_CLI_ARGS) {
        return cmd_cancel_job(soap, endpoint, argv[INDEX_FIRST]);
    }
    (void)fprintf(stderr, "Comanda necunoscuta sau argumente incomplete: %s\n", cmd);
    return ERR_FAILURE;
}

int main(int argc, char *argv[])
{
    /* safe: called before threads start */
    /* safe: called before threads start */
    const char *endpoint = getenv(ENV_SERVER_KEY);
    if (endpoint == NULL) {
        endpoint = DEFAULT_ENDPOINT;
    }

    int opt;
    /* safe: single-threaded CLI parsing */
    /* safe: single-threaded CLI parsing */
    while ((opt = getopt(argc, argv, "+s:h")) != GETOPT_DONE) {
        switch (opt) {
        case 's':
            endpoint = optarg;
            break;
        case 'h':
            (void)fprintf(stdout,
                "Utilizare: %s [-s URL] [comanda [args...]]\n"
                "  Fara comanda -> meniu interactiv\n"
                "  Vezi sursa pentru lista de comenzi disponibile.\n", argv[0]);
            return EXIT_SUCCESS;
        default:
            return EXIT_ERR_USAGE;
        }
    }

    struct soap soap;
    soap_init(&soap);
    soap.send_timeout = SOAP_TIMEOUT_SEC;
    soap.recv_timeout = SOAP_TIMEOUT_SEC;

    LOG("INIT", "endpoint=%s", endpoint);

    int ret_code = ERR_SUCCESS;
    if (optind < argc) {
        ret_code = dispatch_cli(&soap, endpoint, argc - optind, argv + optind);
    } else {
        interactive_loop(&soap, endpoint);
    }

    soap_destroy(&soap);
    soap_end(&soap);
    soap_done(&soap);
    return (ret_code == ERR_SUCCESS) ? EXIT_SUCCESS : EXIT_FAILURE;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,bugprone-easily-swappable-parameters,concurrency-mt-unsafe) */
