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
#define SOAP_MAX_MSG_SIZE     ((size_t)512 * 1024UL * 1024UL) /* 512 MB maxim mesaj SOAP */

#define TIMESTAMP_BUF_SIZE    32
#define LINE_BUF_SIZE         256
#define PATH_BUF_SIZE         512
#define HOSTNAME_BUF_SIZE     128
#define TAG_BUF_SIZE          128
#define DIR_PERMISSIONS       0755
#define FILE_PERMISSIONS      0644
#define SOAP_TIMEOUT_SEC      120
#define SOAP_TIMEOUT_LONG_SEC 600
#define SOAP_STATUS_ERROR     (-1)
#define WAIT_ANY_CHILD        (-1)
#define VERBOSE_ENABLED       1
#define HEX_NIBBLE_MASK       0x0FU
#define JOB_ID_COPY_LEN       63
#define MENU_DIR_BUF_SIZE     16
#define MENU_LOG_BUF_SIZE     16
#define MENU_JOB_BUF_SIZE     64
#define INET_RAW_PORT         9090
#define INET_BACKLOG          16
#define UNIX_SOCKET_PATH      "/tmp/pcd_t31.sock"
#define UNIX_BACKLOG          8
#define WORKER_PROGRESS_START 10
#define WORKER_PROGRESS_DONE  100
#define HISTORY_ADVANCE_STEP  1
#define HOSTNAME_RESERVE_BYTE 1U
#define MSG_WRITE_RESERVE     1U
#define AUDIO_FORMAT_LEN      64
#define MIN_CLI_ARGS          1
#define MIN_CLI_ARGS_TWO      2
#define MIN_CLI_ARGS_THREE    3
#define MIN_CLI_ARGS_FOUR     4
#define ASYNC_MODE_ON         1
#define PATH_SEP_OFFSET       1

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
