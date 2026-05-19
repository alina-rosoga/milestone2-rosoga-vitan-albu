/**
 * @file server.h
 * @brief PCD T31 - Constante si tipuri partajate (Milestone 2)
 */

#ifndef SERVER_H
#define SERVER_H

#include <stdint.h>
#include <time.h>

/* ---- Build-time constants -------------------------------- */
#define DEFAULT_PORT          8080
#define DEFAULT_CONFIG_PATH   "config/server.cfg"
#define MAX_PATH_LEN          512
#define MAX_WORKERS_DEFAULT   4
#define SOAP_BACKLOG          10
#define SOAP_TIMEOUT_S        300        /* generos pentru transfer fisiere mari */
#define SOAP_MAX_KEEP_ALIVE   100
#define SOAP_MAX_MSG_SIZE     (512*1024*1024) /* 512 MB maxim mesaj SOAP */

#define SERVER_VERSION_STR    "PCD-T31 M2 v2.0"

/* ---- Server runtime configuration ------------------------ */
typedef struct {
    int   port;
    int   max_workers;
    int   log_level;             /* atomic-ish prin SetLogLevel */
    char  output_dir[MAX_PATH_LEN];
    char  input_dir [MAX_PATH_LEN];
    char  soap_endpoint[MAX_PATH_LEN];
    time_t start_time;           /* pentru uptime */
} server_config_t;

#endif /* SERVER_H */
