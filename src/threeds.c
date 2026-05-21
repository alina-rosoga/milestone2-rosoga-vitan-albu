/**
 * PCD T31 - Variantă opțională a serverului SOAP cu fire
 */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <pthread.h>
#include "pcd_soap.h"
#include "proto.nsmap"
#include "util.h"

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling) */

typedef struct {
    struct soap *soap;
} thread_arg_t;

static void *thread_worker(void *arg)
{
    thread_arg_t *thread_args = (thread_arg_t *)arg;
    struct soap *soap = thread_args->soap;
    free(thread_args);

    (void)pthread_detach(pthread_self());

    soap_serve(soap);
    soap_destroy(soap);
    soap_end(soap);
    soap_free(soap);

    return NULL;
}

int run_threaded_soap_server(struct soap *master_soap, int max_threads)
{
    (void)max_threads;

    (void)fprintf(stdout, "[threeds] Thread-per-request SOAP server started\n");

    for (;;) {
        SOAP_SOCKET slave = soap_accept(master_soap);
        if (!soap_valid_socket(slave)) {
            soap_print_fault(master_soap, stderr);
            return ERR_FAILURE;
        }

        struct soap *thread_soap = soap_copy(master_soap);
        if (thread_soap == NULL) {
            (void)fprintf(stderr, "[threeds] soap_copy failed\n");
            soap_closesock(master_soap);
            continue;
        }

        thread_arg_t *thread_args = malloc(sizeof(thread_arg_t));
        if (thread_args == NULL) {
            perror("[threeds] malloc");
            soap_free(thread_soap);
            continue;
        }
        thread_args->soap = thread_soap;

        pthread_t thread_id;
        if (pthread_create(&thread_id, NULL, thread_worker, thread_args) != 0) {
            perror("[threeds] pthread_create");
            free(thread_args);
            soap_free(thread_soap);
        }
    }

    return ERR_SUCCESS;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling) */
