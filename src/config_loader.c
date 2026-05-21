/**
 * PCD T31 - Încărcarea configurației bazată pe libconfig
 */

#include <stdio.h>
#include <string.h>
#include <time.h>
#include <libconfig.h>

#include "server.h"
#include "config_loader.h"
#include "util.h"

/* NOLINTBEGIN(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling) */

#define DEFAULT_LOG_LEVEL 1

int config_load(const char *path, server_config_t *out)
{
    config_t cfg;
    config_init(&cfg);

    out->port = DEFAULT_PORT;
    out->max_workers = MAX_WORKERS_DEFAULT;
    out->log_level = DEFAULT_LOG_LEVEL;
    out->start_time = time(NULL);
    safe_strncpy(out->output_dir, "./output", MAX_PATH_LEN);
    safe_strncpy(out->input_dir, "./input", MAX_PATH_LEN);
    safe_strncpy(out->soap_endpoint, "http://localhost:8080/soap", MAX_PATH_LEN);

    if (config_read_file(&cfg, path) == CONFIG_FALSE) {
        (void)fprintf(stderr, "[config] Avertisment: %s:%d - %s  (se folosesc valorile implicite)\n",
                config_error_file(&cfg),
                config_error_line(&cfg),
                config_error_text(&cfg));
        config_destroy(&cfg);
        return ERR_SUCCESS;
    }

    int port_val;
    if (config_lookup_int(&cfg, "server.port", &port_val) == CONFIG_TRUE) {
        out->port = port_val;
    }

    int workers_val;
    if (config_lookup_int(&cfg, "server.max_workers", &workers_val) == CONFIG_TRUE) {
        out->max_workers = workers_val;
    }

    int log_val;
    if (config_lookup_int(&cfg, "server.log_level", &log_val) == CONFIG_TRUE) {
        out->log_level = log_val;
    }

    const char *odir;
    if (config_lookup_string(&cfg, "server.output_dir", &odir) == CONFIG_TRUE) {
        safe_strncpy(out->output_dir, odir, MAX_PATH_LEN);
    }

    const char *idir;
    if (config_lookup_string(&cfg, "server.input_dir", &idir) == CONFIG_TRUE) {
        safe_strncpy(out->input_dir, idir, MAX_PATH_LEN);
    }

    const char *endpoint_str;
    if (config_lookup_string(&cfg, "server.soap_endpoint", &endpoint_str) == CONFIG_TRUE) {
        safe_strncpy(out->soap_endpoint, endpoint_str, MAX_PATH_LEN);
    }

    config_destroy(&cfg);
    return ERR_SUCCESS;
}

void config_free(server_config_t *cfg)
{
    (void)cfg;
}
/* NOLINTEND(clang-analyzer-security.insecureAPI.DeprecatedOrUnsafeBufferHandling) */
