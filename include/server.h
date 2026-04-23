/**
 * PCD T31 - Constante și tipuri partajate ale serverului
 */

#ifndef SERVER_H
#define SERVER_H

#include <stdint.h>
/* pentru tipuri întregi cu lățime fixă (int32_t, uint16_t, etc.) */

/* Build-time constants */
#define DEFAULT_PORT         8080
#define DEFAULT_CONFIG_PATH  "config/server.cfg"
#define MAX_PATH_LEN         512
#define MAX_WORKERS_DEFAULT  4
#define SOAP_BACKLOG         10
#define SOAP_TIMEOUT_S       30
#define SOAP_MAX_KEEP_ALIVE  100

/* Server runtime configuration */
typedef struct {
    int  port;
    int  max_workers;
    int  log_level;
    char output_dir[MAX_PATH_LEN];
    char soap_endpoint[MAX_PATH_LEN];
} server_config_t;

#endif /* SERVER_H */