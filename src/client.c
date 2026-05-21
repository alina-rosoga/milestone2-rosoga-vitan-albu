/**
 * PCD T31 - Client SOAP pentru analiza spectrogramelor
 *
 * Se conectează la server și apelează serviciul de analiză audio.
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "pcd_cli.h"
#include "pcd_soap.h"
#include "proto.nsmap"

#include "processing.h"
#include "util.h"

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,bugprone-easily-swappable-parameters,concurrency-mt-unsafe) */

#define DEFAULT_ENDPOINT "http://localhost:8080/soap"
#define ENV_SERVER_KEY   "PCD_SERVER"
#define EXIT_ERR_USAGE   1
#define EXIT_ERR_SOAP    1

static void print_usage(const char *prog)
{
    (void)fprintf(stderr,
        "Usage: %s [OPTIONS]\n"
        "  -s URL    SOAP server endpoint (default: " DEFAULT_ENDPOINT ")\n"
        "  -f FILE   Audio/video file to analyse\n"
        "  -m MELS   Number of Mel bands (default: 128)\n"
        "  -r SR     Target sample rate   (default: 22050)\n"
        "  -h        Show this help\n"
        "\n"
        "Environment:\n"
        "  PCD_SERVER   Overrides the default server endpoint\n",
        prog);
}

int main(int argc, char *argv[])
{
    /* safe: called before threads start */
    /* safe: called before threads start */
    const char *env_server = getenv(ENV_SERVER_KEY);

    const char *endpoint = env_server != NULL ? env_server : DEFAULT_ENDPOINT;
    const char *file_path = NULL;
    int n_mels = DEFAULT_N_MELS;
    int sample_rate = DEFAULT_SR;

    /* safe: single-threaded CLI parsing */
    int opt;
    /* safe: single-threaded before any worker threads */
    while ((opt = getopt(argc, argv, "s:f:m:r:h")) != GETOPT_DONE) {
        switch (opt) {
        case 's':
            endpoint = optarg;
            break;
        case 'f':
            file_path = optarg;
            break;
        case 'm':
            n_mels = safe_atoi(optarg);
            break;
        case 'r':
            sample_rate = safe_atoi(optarg);
            break;
        case 'h':
            print_usage(argv[0]);
            return EXIT_SUCCESS;
        default:
            print_usage(argv[0]);
            return EXIT_ERR_USAGE;
        }
    }

    if (file_path == NULL) {
        (void)fprintf(stderr, "[client] Error: -f <file> is required\n\n");
        print_usage(argv[0]);
        return EXIT_ERR_USAGE;
    }

    (void)fprintf(stdout, "[client] Connecting to: %s\n", endpoint);
    (void)fprintf(stdout, "[client] File         : %s\n", file_path);
    (void)fprintf(stdout, "[client] Mel bands    : %d\n", n_mels);
    (void)fprintf(stdout, "[client] Sample rate  : %d Hz\n", sample_rate);

    struct soap soap;
    soap_init(&soap);

    struct ns__AnalyzeAudioRequest  req;
    struct ns__AnalyzeAudioResponse res;

    safe_bzero(&req, sizeof(req));
    safe_bzero(&res, sizeof(res));

    req.inputFilename = (char *)file_path;
    req.targetSampleRate = sample_rate;
    req.nMels = n_mels;
    req.nFft = DEFAULT_N_FFT;
    req.hopLength = DEFAULT_HOP_LENGTH;

    int ret_code = soap_call_ns__analyzeAudio(&soap, endpoint, NULL, &req, &res);

    if (ret_code != SOAP_OK) {
        soap_print_fault(&soap, stderr);
        soap_end(&soap);
        soap_done(&soap);
        return EXIT_ERR_SOAP;
    }

    (void)fprintf(stdout, "\n[client] === Server Response ===\n");
    (void)fprintf(stdout, "[client] Status     : %d (%s)\n",
            res.statusCode, res.statusMessage != NULL ? res.statusMessage : "");

    if (res.statusCode == ERR_SUCCESS) {
        (void)fprintf(stdout, "[client] Result file: %s\n",
                res.resultFilename != NULL ? res.resultFilename : "<none>");
        (void)fprintf(stdout, "[client] Sample rate: %d Hz\n", res.sampleRate);
        (void)fprintf(stdout, "[client] Duration   : %.2f s\n", res.durationSeconds);
        (void)fprintf(stdout, "[client] Mel bands  : %d\n", res.nMels);
        (void)fprintf(stdout, "[client] Time frames: %d\n", res.nFrames);
    }

    soap_end(&soap);
    soap_done(&soap);

    return (res.statusCode == ERR_SUCCESS) ? EXIT_SUCCESS : EXIT_FAILURE;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling,bugprone-easily-swappable-parameters,concurrency-mt-unsafe) */
