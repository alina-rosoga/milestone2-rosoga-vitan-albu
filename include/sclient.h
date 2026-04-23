/**
 * PCD T31 - Antet cu utilitari partajate pentru client
 * 
 * Definițiile comune folosite de clientul SOAP (client.c) și
 * de clientul TCP brut (inetsample2.c).
 */

#ifndef SCLIENT_H
#define SCLIENT_H

#include <stdint.h>
/* pentru tipuri întregi cu lățime fixă */
#include "processing.h"
/* pentru structurile de cerere și răspuns de procesare */

/* API client TCP brut (protocolul inetds2) */

/**
 * Trimite o structură proc_request_t la un server TCP brut inetds și
 * primește răspunsul proc_result_t.
 *
 * @param host    Hostname sau string IP al serverului
 * @param port    Portul serverului
 * @param req     Cererea de trimis
 * @param res     Răspunsul populat la succes
 * @return        0 la succes, -1 la eroare
 */
int raw_client_call(const char*host,
                    int                  port,
                    const proc_request_t*req,
                    proc_result_t*res);

/* Common CLI helpers */

/**
 * Display proc_result_t to stdout in human-readable format.
 * @param res   Result to display
 */
void print_proc_result(const proc_result_t*res);

#endif /* SCLIENT_H */