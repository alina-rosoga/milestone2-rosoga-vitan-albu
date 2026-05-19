/**
 * @file admin_client.c
 * @brief PCD T31 - Admin client (UX) - Milestone 2
 *
 * Client SOAP de administrare. Implementeaza operatii de intretinere
 * (FARA transfer de fisiere) - corespunde rolului ADMIN/UX din SRS.
 *
 * Mod de utilizare:
 *   1. Interactiv: ./admin_client            (meniu numerotat)
 *   2. Singular  : ./admin_client <comanda> [args...]
 *
 * Variabile de mediu:
 *   PCD_SERVER   URL endpoint (default: http://localhost:8080/soap)
 *
 * Comenzi suportate:
 *   ping [tag]
 *   status
 *   config
 *   set-log <level 0|1|2>
 *   queue-stats
 *   list-files <input|output>
 *   delete-file <input|output> <name>
 *   clear-output
 *   job-status <jobId>
 *   cancel-job <jobId>
 *   quit
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <getopt.h>
#include <time.h>

#include "soapH.h"
#include "ServiciulVideoSpectrograma.nsmap"

#define DEFAULT_ENDPOINT "http://localhost:8080/soap"
#define ENV_SERVER_KEY   "PCD_SERVER"

/* ---- Helper: stamp prefix ---------------------------------- */
static const char *now_str(void)
{
    static char buf[32];
    time_t t = time(NULL);
    struct tm tm;
    localtime_r(&t, &tm);
    strftime(buf, sizeof(buf), "%H:%M:%S", &tm);
    return buf;
}

#define LOG(prefix, fmt, ...) \
    do { fprintf(stdout, "[%s][%s] " fmt "\n", now_str(), prefix, ##__VA_ARGS__); } while (0)

/* ---- Each command implementation -------------------------- */

static int cmd_ping(struct soap *soap, const char *endpoint, const char *tag)
{
    struct ns__PingRequest  req;
    struct ns__PingResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.clientTag = (char *)(tag ? tag : "admin_client");

    if (soap_call_ns__pingServer(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("PING", "%s | server %s | epoch %ld",
        res.statusMessage ? res.statusMessage : "(null)",
        res.serverVersion ? res.serverVersion : "(unknown)",
        res.serverEpoch);
    return 0;
}

static int cmd_status(struct soap *soap, const char *endpoint)
{
    struct ns__ServerStatusRequest  req;
    struct ns__ServerStatusResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.verbose = 1;

    if (soap_call_ns__getServerStatus(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("STATUS",
        "host=%s uptime=%lds workers=%d queued=%d done=%d failed=%d mem=%ldKB",
        res.hostname ? res.hostname : "(?)",
        res.uptimeSeconds, res.activeWorkers,
        res.queuedJobs, res.completedJobs, res.failedJobs,
        res.memoryKB);
    return 0;
}

static int cmd_config(struct soap *soap, const char *endpoint)
{
    struct ns__ConfigRequest  req;
    struct ns__ConfigResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));

    if (soap_call_ns__getServerConfig(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("CONFIG", "port=%d workers=%d log=%d", res.port, res.maxWorkers, res.logLevel);
    LOG("CONFIG", "input=%s",  res.inputDir   ? res.inputDir   : "(?)");
    LOG("CONFIG", "output=%s", res.outputDir  ? res.outputDir  : "(?)");
    LOG("CONFIG", "endpoint=%s", res.soapEndpoint ? res.soapEndpoint : "(?)");
    return 0;
}

static int cmd_set_log(struct soap *soap, const char *endpoint, int new_lvl)
{
    struct ns__SetLogLevelRequest  req;
    struct ns__SetLogLevelResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.newLogLevel = new_lvl;

    if (soap_call_ns__setLogLevel(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("SET-LOG", "old=%d new=%d (%s)", res.oldLogLevel, new_lvl,
        res.statusMessage ? res.statusMessage : "");
    return res.statusCode;
}

static int cmd_queue_stats(struct soap *soap, const char *endpoint)
{
    struct ns__QueueStatsRequest  req;
    struct ns__QueueStatsResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));

    if (soap_call_ns__getQueueStats(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("QUEUE", "workers=%d queued=%d running=%d done=%d failed=%d cancelled=%d",
        res.workerThreads, res.queued, res.running,
        res.completed, res.failed, res.cancelled);
    return 0;
}

static int cmd_list_files(struct soap *soap, const char *endpoint, const char *dir)
{
    struct ns__ListFilesRequest  req;
    struct ns__ListFilesResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.dir = (char *)dir;

    if (soap_call_ns__listServerFiles(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    if (res.statusCode != 0) {
        LOG("LIST", "ESEC: %s", res.statusMessage);
        return -1;
    }
    fprintf(stdout, "[%s][LIST] %s (%d fisiere):\n",
            now_str(), dir, res.entries.__size);
    for (int i = 0; i < res.entries.__size; i++) {
        struct ns__FileEntry *e = &res.entries.__ptr[i];
        char tbuf[32];
        struct tm tm; time_t t = (time_t)e->mtime;
        localtime_r(&t, &tm);
        strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M", &tm);
        fprintf(stdout, "  %-40s %10ld B  %s\n",
                e->name ? e->name : "?", e->size, tbuf);
    }
    return 0;
}

static int cmd_delete_file(struct soap *soap, const char *endpoint,
                           const char *dir, const char *name)
{
    struct ns__DeleteFileRequest  req;
    struct ns__DeleteFileResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.dir = (char *)dir; req.filename = (char *)name;

    if (soap_call_ns__deleteServerFile(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("DELETE", "%s/%s -> %s (%d)", dir, name,
        res.statusMessage ? res.statusMessage : "", res.statusCode);
    return res.statusCode;
}

static int cmd_clear_output(struct soap *soap, const char *endpoint)
{
    struct ns__ClearOutputRequest  req;
    struct ns__ClearOutputResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.confirm = 1;

    if (soap_call_ns__clearOutputDir(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("CLEAR", "deleted=%d freed=%ld B (%s)",
        res.filesDeleted, res.bytesFreed,
        res.statusMessage ? res.statusMessage : "");
    return res.statusCode;
}

static int cmd_job_status(struct soap *soap, const char *endpoint, const char *jid)
{
    struct ns__JobStatusRequest  req;
    struct ns__JobStatusResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.jobId = (char *)jid;

    if (soap_call_ns__getJobStatus(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("JOB", "%s -> code=%d msg=%s progress=%d%% file=%s",
        jid, res.statusCode,
        res.statusMessage ? res.statusMessage : "",
        res.progressPercent,
        res.resultFilename ? res.resultFilename : "");
    return 0;
}

static int cmd_cancel_job(struct soap *soap, const char *endpoint, const char *jid)
{
    struct ns__CancelJobRequest  req;
    struct ns__CancelJobResponse res;
    memset(&req, 0, sizeof(req)); memset(&res, 0, sizeof(res));
    req.jobId = (char *)jid;

    if (soap_call_ns__cancelJob(soap, endpoint, NULL, &req, &res) != SOAP_OK) {
        soap_print_fault(soap, stderr);
        return -1;
    }
    LOG("CANCEL", "%s -> %s (%d)", jid,
        res.statusMessage ? res.statusMessage : "", res.statusCode);
    return res.statusCode;
}

/* ---- Interactive menu ------------------------------------- */
static void show_menu(void)
{
    fprintf(stdout,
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
    fflush(stdout);
}

static int read_line(char *buf, size_t bufsz)
{
    if (!fgets(buf, (int)bufsz, stdin)) return -1;
    size_t L = strlen(buf);
    while (L && (buf[L-1] == '\n' || buf[L-1] == '\r')) buf[--L] = '\0';
    return (int)L;
}

static void interactive_loop(struct soap *soap, const char *endpoint)
{
    for (;;) {
        show_menu();
        char line[256];
        if (read_line(line, sizeof(line)) < 0) break;
        int opt = atoi(line);
        switch (opt) {
        case 0: return;
        case 1: {
            fprintf(stdout, "Tag (optional): ");
            char tag[128] = ""; read_line(tag, sizeof(tag));
            cmd_ping(soap, endpoint, tag[0] ? tag : NULL);
            break;
        }
        case 2: cmd_status(soap, endpoint); break;
        case 3: cmd_config(soap, endpoint); break;
        case 4: {
            fprintf(stdout, "Noul log level (0/1/2): ");
            char l[16]; if (read_line(l, sizeof(l)) > 0)
                cmd_set_log(soap, endpoint, atoi(l));
            break;
        }
        case 5: cmd_queue_stats(soap, endpoint); break;
        case 6: {
            fprintf(stdout, "Director (input/output): ");
            char d[16]; if (read_line(d, sizeof(d)) > 0)
                cmd_list_files(soap, endpoint, d);
            break;
        }
        case 7: {
            fprintf(stdout, "Director (input/output): ");
            char d[16]; read_line(d, sizeof(d));
            fprintf(stdout, "Nume fisier: ");
            char n[256]; read_line(n, sizeof(n));
            if (d[0] && n[0]) cmd_delete_file(soap, endpoint, d, n);
            break;
        }
        case 8: {
            fprintf(stdout, "Confirma stergere completa output [yes]: ");
            char c[16]; read_line(c, sizeof(c));
            if (strcmp(c, "yes") == 0) cmd_clear_output(soap, endpoint);
            else fprintf(stdout, "Anulat.\n");
            break;
        }
        case 9: {
            fprintf(stdout, "Job ID: ");
            char j[64]; if (read_line(j, sizeof(j)) > 0)
                cmd_job_status(soap, endpoint, j);
            break;
        }
        case 10: {
            fprintf(stdout, "Job ID: ");
            char j[64]; if (read_line(j, sizeof(j)) > 0)
                cmd_cancel_job(soap, endpoint, j);
            break;
        }
        default:
            fprintf(stdout, "Optiune necunoscuta.\n");
        }
    }
}

/* ---- CLI dispatch ----------------------------------------- */
static int dispatch_cli(struct soap *soap, const char *endpoint,
                        int argc, char **argv)
{
    const char *cmd = argv[0];
    if (strcmp(cmd, "ping") == 0)
        return cmd_ping(soap, endpoint, argc > 1 ? argv[1] : NULL);
    if (strcmp(cmd, "status") == 0)
        return cmd_status(soap, endpoint);
    if (strcmp(cmd, "config") == 0)
        return cmd_config(soap, endpoint);
    if (strcmp(cmd, "set-log") == 0 && argc > 1)
        return cmd_set_log(soap, endpoint, atoi(argv[1]));
    if (strcmp(cmd, "queue-stats") == 0)
        return cmd_queue_stats(soap, endpoint);
    if (strcmp(cmd, "list-files") == 0 && argc > 1)
        return cmd_list_files(soap, endpoint, argv[1]);
    if (strcmp(cmd, "delete-file") == 0 && argc > 2)
        return cmd_delete_file(soap, endpoint, argv[1], argv[2]);
    if (strcmp(cmd, "clear-output") == 0)
        return cmd_clear_output(soap, endpoint);
    if (strcmp(cmd, "job-status") == 0 && argc > 1)
        return cmd_job_status(soap, endpoint, argv[1]);
    if (strcmp(cmd, "cancel-job") == 0 && argc > 1)
        return cmd_cancel_job(soap, endpoint, argv[1]);
    fprintf(stderr, "Comanda necunoscuta sau argumente incomplete: %s\n", cmd);
    return -1;
}

/* ---- main() ----------------------------------------------- */
int main(int argc, char *argv[])
{
    const char *endpoint = getenv(ENV_SERVER_KEY);
    if (!endpoint) endpoint = DEFAULT_ENDPOINT;

    /* Optiune -s URL pentru override CLI inainte de comanda */
    int opt;
    while ((opt = getopt(argc, argv, "+s:h")) != -1) {
        switch (opt) {
        case 's': endpoint = optarg; break;
        case 'h':
            fprintf(stdout,
                "Utilizare: %s [-s URL] [comanda [args...]]\n"
                "  Fara comanda -> meniu interactiv\n"
                "  Vezi sursa pentru lista de comenzi disponibile.\n", argv[0]);
            return 0;
        default: return 1;
        }
    }

    struct soap soap;
    soap_init(&soap);
    soap.send_timeout = soap.recv_timeout = 120;

    LOG("INIT", "endpoint=%s", endpoint);

    int rc = 0;
    if (optind < argc) {
        rc = dispatch_cli(&soap, endpoint, argc - optind, argv + optind);
    } else {
        interactive_loop(&soap, endpoint);
    }

    soap_destroy(&soap);
    soap_end(&soap);
    soap_done(&soap);
    return (rc == 0) ? EXIT_SUCCESS : EXIT_FAILURE;
}
