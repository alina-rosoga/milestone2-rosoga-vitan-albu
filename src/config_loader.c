/**
 * PCD T31 - Încărcarea configurației bazată pe libconfig
 * 
 * Încarcă configurația serverului din fișiere folosind libconfig.
 * Toate câmpurile au valori implicite sensate, deci serverul poate porni
 * chiar și cu configurație minimă sau lipsă.
 */

#include <stdio.h>
/* pentru I/O standard */
#include <string.h>
/* pentru funcții cu șiruri */
#include <libconfig.h>
/* pentru încărcare și analiză de fișiere de configurație */

#include "server.h"
/* pentru tipurile de configurație ale serverului */
#include "config_loader.h"
/* pentru declarațiile funcțiilor de configurație */

/* Încarcă configurația dintr-un fișier libconfig */
int config_load(const char*path, server_config_t*out)
{
    config_t cfg;
    config_init(&cfg);

    /* Setează valorile implicite mai întâi */
    out->port=DEFAULT_PORT;
    out->max_workers=MAX_WORKERS_DEFAULT;
    out->log_level=1;
    out->start_time=time(NULL);
    strncpy(out->output_dir,    "./output",                   MAX_PATH_LEN - 1);
    strncpy(out->input_dir,     "./input",                    MAX_PATH_LEN - 1);
    strncpy(out->soap_endpoint, "http://localhost:8080/soap", MAX_PATH_LEN - 1);

    if (config_read_file(&cfg, path)==CONFIG_FALSE) {
        fprintf(stderr, "[config] Avertisment: %s:%d - %s  (se folosesc valorile implicite)\n",
                config_error_file(&cfg),
                config_error_line(&cfg),
                config_error_text(&cfg));
        config_destroy(&cfg);
        return 0; /* Nu-i fatal: rulează cu valorile implicite */
    }

    /* Server.port */
    int port_val;
    if (config_lookup_int(&cfg, "server.port", &port_val)==CONFIG_TRUE)
        out->port=port_val;

    /* Server.max_workers */
    int workers_val;
    if (config_lookup_int(&cfg, "server.max_workers", &workers_val)==CONFIG_TRUE)
        out->max_workers=workers_val;

    /* Server.log_level */
    int log_val;
    if (config_lookup_int(&cfg, "server.log_level", &log_val)==CONFIG_TRUE)
        out->log_level=log_val;

    /* Server.output_dir */
    const char*odir;
    if (config_lookup_string(&cfg, "server.output_dir", &odir)==CONFIG_TRUE)
        strncpy(out->output_dir, odir, MAX_PATH_LEN - 1);

    /* Server.input_dir */
    const char*idir;
    if (config_lookup_string(&cfg, "server.input_dir", &idir)==CONFIG_TRUE)
        strncpy(out->input_dir, idir, MAX_PATH_LEN - 1);

    /* Server.soap_endpoint */
    const char*ep;
    if (config_lookup_string(&cfg, "server.soap_endpoint", &ep)==CONFIG_TRUE)
        strncpy(out->soap_endpoint, ep, MAX_PATH_LEN - 1);

    config_destroy(&cfg);
    return 0;
}

/* Release resources held by config */
void config_free(server_config_t*cfg)
{
    /* Nothing heap-allocated in struct; kept for future expansion */
    (void)cfg;
}

