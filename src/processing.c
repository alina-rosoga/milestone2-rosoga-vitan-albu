/**
 * PCD T31 - Procesare audio și spectrograme folosind LibrosaC
 * 
 * Toată calculul greu se întâmplă în procese copil creați cu fork():
 *   1. Izolează prăbușirile în LibrosaC - nu aduce serverul jos
 *   2. Permite procesarea concurentă a cererilor
 * 
 * Serverul acționează ca un orkestrutor și nu trimite niciodată date brute ale media
 * între client și biblioteca de procesare. În schimb:
 *   - Clientul trimite calea fișierului (sau încarcă pe volum partajat)
 *   - Serverul procesează și returnează doar metadate și căi la rezultate
 * 
 * LibrosaC oferă bindings C echivalente cu librosa din Python:
 *   - librosa_load()          - Decodează audio (mono, resamplet)
 *   - librosa_stft()          - Transformata Fourier în timp scurt
 *   - librosa_amplitude_to_db() - Conversie putere în dB
 *   - librosa_melspectrogram() - Spectrograma pe frecvențe Mel
 *   - librosa_free()          - Eliberează memoria LibrosaC
 */

#include <stdio.h>
/* pentru I/O standard */
#include <stdlib.h>
/* pentru memorie și utilitari */
#include <string.h>
/* pentru funcții cu șiruri */
#include <unistd.h>
/* pentru apeluri sistem POSIX */
#include <errno.h>
/* pentru gestionarea erorilor */
#include <fcntl.h>
/* pentru controlul fișierelor */
#include <sys/types.h>
/* pentru tipuri de date sistem */
#include <sys/stat.h>
/* pentru informații despre fișiere */
#include <sys/wait.h>
/* pentru așteptarea proceselor copil */

/* API public LibrosaC */
#include <librosa/librosa.h>
/* pentru funcțiile de procesare audio */

#include "processing.h"
/* pentru tipurile de cerere și răspuns */
#include "server.h"
/* pentru constantele serverului */

/* Funcții interne de ajutor */

/**
 * Scrie o matrice de float-uri ca date binare brute în descriptorul de fișier.
 * Folosește write() (apel sistem POSIX), nu fwrite().
 */
static int write_float_array(int fd, const float*data, size_t n)
{
    size_t total=n*sizeof(float);
    const char*ptr=(const char *)data;
    while (total > 0) {
        ssize_t written=write(fd, ptr, total);
        if (written < 0) {
            if (errno==EINTR) continue;
            return -1;
        }
        ptr   +=written;
        total -=(size_t)written;
    }
    return 0;
}

/* process_spectrogram_worker()                                        */
/* Acesta rulează în interiorul unui proces copil creat cu fork() - orice prăbușire rămâne izolată. */
static int process_spectrogram_worker(const proc_request_t*req,
                                      proc_result_t*res)
{
    /* Step 1 - incarca audio fisier via LibrosaC */
    float*samples=NULL;
    int     n_samples=0;
    int     sample_rate=0;

    int rc=librosa_load(req->input_path,
                          req->target_sr,   /* resample la tinta SR   */
                          1,               /* mono = 1                 */
                          &samples,
                          &n_samples,
                          &sample_rate);
    if (rc!=0 || samples==NULL) {
        snprintf(res->error_msg, sizeof(res->error_msg),
                 "librosa_load failed for: %s", req->input_path);
        return -1;
    }

    res->sample_rate=sample_rate;
    res->n_samples=n_samples;
    res->duration_s=(double)n_samples/sample_rate;

    /* Step 2 - Compute Mel spectrograma */
    float*mel_spec=NULL;
    int     n_mels=0;
    int     n_frames=0;

    rc=librosa_melspectrogram(samples,
                                n_samples,
                                sample_rate,
                                req->n_fft,
                                req->hop_length,
                                req->n_mels,
                                &mel_spec,
                                &n_mels,
                                &n_frames);
    if (rc!=0 || mel_spec==NULL) {
        snprintf(res->error_msg, sizeof(res->error_msg),
                 "librosa_melspectrogram failed");
        librosa_free(samples);
        return -1;
    }

    res->n_mels=n_mels;
    res->n_frames=n_frames;

    /* Step 3 - Convert la dB scale */
    float*mel_db=NULL;
    rc=librosa_amplitude_to_db(mel_spec, n_mels*n_frames, &mel_db);
    if (rc!=0 || mel_db==NULL) {
        snprintf(res->error_msg, sizeof(res->error_msg),
                 "librosa_amplitude_to_db failed");
        librosa_free(mel_spec);
        librosa_free(samples);
        return -1;
    }

    /* Step 4 - scrie brut spectrograma iesire using POSIX scrie() */
    int fd=open(req->output_path,
                  O_WRONLY | O_CREAT | O_TRUNC,
                  S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
    if (fd < 0) {
        perror("[processing] open output");
        librosa_free(mel_db);
        librosa_free(mel_spec);
        librosa_free(samples);
        return -1;
    }

    /* scrie a simple binar antet: [n_mels(int32), n_frames(int32)] */
    int32_t hdr[2]={ (int32_t)n_mels, (int32_t)n_frames };
    if (write(fd, hdr, sizeof(hdr))!=sizeof(hdr)) {
        perror("[processing] write header");
        close(fd);
        librosa_free(mel_db);
        librosa_free(mel_spec);
        librosa_free(samples);
        return -1;
    }

    if (write_float_array(fd, mel_db, (size_t)(n_mels*n_frames))!=0) {
        perror("[processing] write mel data");
        close(fd);
        librosa_free(mel_db);
        librosa_free(mel_spec);
        librosa_free(samples);
        return -1;
    }

    close(fd);

    /* Curatare LibrosaC buffers */
    librosa_free(mel_db);
    librosa_free(mel_spec);
    librosa_free(samples);

    strncpy(res->output_path, req->output_path, MAX_PATH_LEN - 1);
    snprintf(res->error_msg, sizeof(res->error_msg), "OK");
    return 0;
}

/* Public API                                                          */

/**
 * @pe scurt Perform spectrograma procesare in a forked copil proces.
 *        Communicates rezultate back la parinte via a pipe.
 *
 * @param req  intrare parameters (fisier paths, DSP settings)
 * @param res  iesire struct filled by implicitul copil proces
 * @return     0 on succes, -1 on eroare
 */
int process_spectrogram(const proc_request_t*req, proc_result_t*res)
{
    int pipefd[2];
    if (pipe(pipefd)!=0) {
        perror("[processing] pipe");
        return -1;
    }

    pid_t pid=fork();
    if (pid < 0) {
        perror("[processing] fork");
        close(pipefd[0]);
        close(pipefd[1]);
        return -1;
    }

    if (pid==0) {
        /* copil */
        close(pipefd[0]); /* inchide citeste end */

        proc_result_t child_res;
        memset(&child_res, 0, sizeof(child_res));

        int rc=process_spectrogram_worker(req, &child_res);
        child_res.status=rc;

        /* trimite rezultat struct back la parinte via pipe */
        const char*ptr=(const char *)&child_res;
        size_t remaining=sizeof(child_res);
        while (remaining > 0) {
            ssize_t n=write(pipefd[1], ptr, remaining);
            if (n < 0) { perror("[child] write pipe"); break; }
            ptr       +=n;
            remaining -=(size_t)n;
        }
        close(pipefd[1]);
        exit(rc==0 ? EXIT_SUCCESS : EXIT_FAILURE);
    }

    /* parinte */
    close(pipefd[1]); /* inchide scrie end */

    /* citeste rezultat from copil */
    memset(res, 0, sizeof(*res));
    char*ptr=(char *)res;
    size_t remaining=sizeof(*res);
    while (remaining > 0) {
        ssize_t n=read(pipefd[0], ptr, remaining);
        if (n<=0) break;
        ptr       +=n;
        remaining -=(size_t)n;
    }
    close(pipefd[0]);

    int status;
    waitpid(pid, &status, 0);

    return (WIFEXITED(status) && WEXITSTATUS(status)==0) ? 0 : -1;
}