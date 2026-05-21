/**
 * @file processing.h
 * @brief PCD T31 - API procesare DSP / video (Milestone 2)
 */

#ifndef PROCESSING_H
#define PROCESSING_H

#include "server.h"

#ifndef AUDIO_FORMAT_LEN
#define AUDIO_FORMAT_LEN 64
#endif

/* ---- LibrosaC DSP defaults ------------------------------- */
#define DEFAULT_SR          22050
#define DEFAULT_N_FFT       2048
#define DEFAULT_HOP_LENGTH  512
#define DEFAULT_N_MELS      128

/* ---- Cerere de procesare -------------------------------- */
typedef struct {
    char input_path [MAX_PATH_LEN];
    char output_path[MAX_PATH_LEN];
    int  target_sr;
    int  n_fft;
    int  hop_length;
    int  n_mels;
} proc_request_t;

/* ---- Rezultat procesare --------------------------------- */
typedef struct {
    int    status;          /* 0=OK, -1=err */
    char   error_msg[LINE_BUF_SIZE];
    char   output_path[MAX_PATH_LEN];
    int    sample_rate;
    int    n_samples;
    double duration_s;
    int    n_mels;
    int    n_frames;
} proc_result_t;

/* ---- Audio metadata ------------------------------------- */
typedef struct {
    int    sample_rate;
    int    channels;
    int    bits_per_sample;
    long   n_samples;
    double duration_s;
    char   format[AUDIO_FORMAT_LEN];
} audio_meta_t;

/* ---- Cerere conversie audio ----------------------------- */
typedef struct {
    char input_path [MAX_PATH_LEN];
    char output_path[MAX_PATH_LEN];
    int  target_sr;        /* 0 = native */
    int  target_channels;  /* 0 = 1 (mono) */
} convert_request_t;

typedef struct {
    int    status;
    char   error_msg[LINE_BUF_SIZE];
    int    sample_rate;
    int    channels;
    long   n_samples;
} convert_result_t;

/* ---- Cerere extract cadru video ------------------------- */
typedef struct {
    char   video_path [MAX_PATH_LEN];
    char   output_path[MAX_PATH_LEN];
    double timestamp_s;
} frame_request_t;

typedef struct {
    int    status;
    char   error_msg[LINE_BUF_SIZE];
    int    width;
    int    height;
} frame_result_t;

#ifdef __cplusplus
extern "C" {
#endif

/* ---- Spectrograma -------------------------------------- */
int process_spectrogram(const proc_request_t *req, proc_result_t *res);

/* ---- Citeste metadate audio (header WAV / probe ffprobe) */
int read_audio_metadata(const char *path, audio_meta_t *out);

/* ---- Conversie audio (resample + remix canale) ---------- */
int convert_audio(const convert_request_t *req, convert_result_t *res);

/* ---- Extract cadru din video (folosind ffmpeg cmdline) -- */
int extract_video_frame(const frame_request_t *req, frame_result_t *res);

#ifdef __cplusplus
}
#endif

#endif /* PROCESSING_H */
