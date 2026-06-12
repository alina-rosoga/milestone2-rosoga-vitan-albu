/**
 * @file inotifyds.h
 * @brief PCD T31 - Modul INotify pentru monitorizarea directoarelor input/ si output/
 *
 * Implementeaza un fir dedicat care foloseste mecanismul Linux inotify
 * pentru a monitoriza evenimentele de sistem de fisiere:
 *   - IN_CREATE      : fisier nou creat
 *   - IN_CLOSE_WRITE : fisier inchis dupa scriere (upload complet)
 *   - IN_DELETE       : fisier sters
 *   - IN_MOVED_TO    : fisier mutat in directorul monitorizat
 *
 * Scopuri:
 *   - Notificare la finalizarea uploadului (IN_CLOSE_WRITE pe input/)
 *   - Notificare la crearea rezultatului procesarii (IN_CLOSE_WRITE pe output/)
 *   - Logare completa a tuturor evenimentelor de fisiere
 *
 * Integrare cu job queue:
 *   - Cand un fisier nou apare in output/ cu prefixul "spec_", se cauta
 *     in job queue un job care produce acel fisier si se marcheaza progresul.
 */

#ifndef INOTIFYDS_H
#define INOTIFYDS_H

#include "jobqueue.h"

/**
 * Callback apelat la fiecare eveniment inotify detectat.
 * Poate fi NULL daca nu se doreste procesare suplimentara.
 */
typedef void (*inotify_event_cb)(const char *dir, const char *filename,
                                  uint32_t mask, void *user_data);

/**
 * Configuratia modulului inotify.
 */
typedef struct {
    const char      *input_dir;     /**< calea catre directorul input/ */
    const char      *output_dir;    /**< calea catre directorul output/ */
    job_queue_t     *job_queue;     /**< pointer catre coada de job-uri (poate fi NULL) */
    inotify_event_cb callback;      /**< callback optional pentru notificari */
    void            *callback_data; /**< date utilizator pentru callback */
    volatile int    *shutdown_flag;  /**< pointer catre flag-ul de shutdown global */
} inotify_config_t;

/**
 * Porneste firul de monitorizare inotify.
 * Firul ruleaza in fundal si monitorizeza ambele directoare.
 *
 * @param config  Configuratia modulului (nu se elibereaza intern)
 * @param out_tid Primeste ID-ul firului creat (pentru join ulterior)
 * @return 0 la succes, -1 la eroare
 */
int inotify_start(const inotify_config_t *config, pthread_t *out_tid);

/**
 * Opreste firul de monitorizare inotify (asteapta terminarea).
 *
 * @param tid ID-ul firului returnat de inotify_start()
 */
void inotify_stop(pthread_t tid);

#endif /* INOTIFYDS_H */
