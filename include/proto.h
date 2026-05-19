/**
 * @file proto.h
 * @brief PCD T31 - gSOAP service interface definition (Milestone 2)
 *
 * Acest fisier este intrarea pentru soapcpp2 si genereaza:
 *   soapH.h, soapC.c, soapServer.c, soapClient.c, proto.nsmap, *.wsdl, *.xsd
 *
 * Serviciu: ServiciulVideoSpectrograma
 *
 * Operatiile sunt impartite in 3 grupe:
 *
 *   A. Operatii REMOTE (IN) - complexe, cu transfer de fisiere:
 *      - uploadFile         (client -> server, transfer fisier intrare)
 *      - downloadFile       (server -> client, transfer fisier iesire)
 *      - analyzeAudio       (submit job de spectrograma, sincron sau async)
 *      - extractVideoFrame  (extrage cadru video la timestamp)
 *      - getAudioMetadata   (metadate audio: sample rate, durata, canale)
 *      - convertAudio       (conversie format audio)
 *      - getJobStatus       (poll job asincron)
 *      - cancelJob          (cancel job pending)
 *
 *   B. Operatii ADMIN (UX) - intretinere, fara transfer de fisiere:
 *      - pingServer         (health check)
 *      - getServerStatus    (uptime, jobs, memorie)
 *      - listServerFiles    (listare fisiere de pe server)
 *      - deleteServerFile   (sterge fisier de pe server)
 *      - getServerConfig    (intoarce configuratia curenta)
 *      - setLogLevel        (modifica nivelul de log)
 *      - getQueueStats      (statistici coada job-uri)
 *      - clearOutputDir     (sterge toate output-urile)
 *
 * Compilare bindings:
 *   soapcpp2 -c -S -Iinclude include/proto.h -d src/ -n include/
 */

//gsoap ns service name: ServiciulVideoSpectrograma
//gsoap ns service style: document
//gsoap ns service encoding: literal
//gsoap ns service location: http://localhost:8080/soap
//gsoap ns schema namespace: urn:ServiciulVideoSpectrograma

/* ========================================================== */
/*  Tipuri partajate                                          */
/* ========================================================== */

/** Container binar pentru transfer de fisiere (gSOAP intern base64). */
typedef struct xsd__base64Binary {
    unsigned char *__ptr;
    int            __size;
}                                              xsd__base64Binary;

/** Pereche cheie/valoare folosita pentru liste de fisiere etc. */
struct ns__FileEntry {
    char *name;       /**< nume fisier (basename) */
    long  size;       /**< marime in bytes */
    long  mtime;      /**< epoch unix al ultimei modificari */
};

/* ========================================================== */
/*  A. OPERATII REMOTE (IN) - cu transfer fisiere             */
/* ========================================================== */

/* ---- uploadFile (client -> server) ------------------------ */

struct ns__UploadFileRequest {
    char              *filename;     /**< nume sugerat pe server (basename) */
    char              *targetDir;    /**< "input" sau "output" (default: "input") */
    xsd__base64Binary  payload;      /**< continut binar al fisierului */
};

struct ns__UploadFileResponse {
    int   statusCode;
    char *statusMessage;
    char *savedPath;                 /**< path absolut pe server */
    long  bytesWritten;
};

/* ---- downloadFile (server -> client) ---------------------- */

struct ns__DownloadFileRequest {
    char *filename;                  /**< basename in input/ sau output/ */
    char *sourceDir;                 /**< "input" sau "output" (default: "output") */
};

struct ns__DownloadFileResponse {
    int                statusCode;
    char              *statusMessage;
    xsd__base64Binary  payload;
    long               bytesSent;
};

/* ---- analyzeAudio (job de spectrograma) ------------------- */

struct ns__AnalyzeAudioRequest {
    char *inputFilename;        /**< basename in input/ pe server */
    int   targetSampleRate;     /**< 0 = default 22050 */
    int   nMels;                /**< 0 = default 128 */
    int   nFft;                 /**< 0 = default 2048 */
    int   hopLength;            /**< 0 = default 512 */
    int   async;                /**< 1 = submit la coada si returneaza jobId imediat */
};

struct ns__AnalyzeAudioResponse {
    int    statusCode;          /**< 0=OK, 1=queued, -1=err */
    char  *statusMessage;
    char  *jobId;               /**< populat daca async==1 */
    char  *resultFilename;      /**< basename in output/ (la sincron) */
    int    sampleRate;
    double durationSeconds;
    int    nMels;
    int    nFrames;
};

/* ---- extractVideoFrame ------------------------------------ */

struct ns__ExtractFrameRequest {
    char  *videoFilename;       /**< basename in input/ */
    double timestampSeconds;
    char  *outputImageName;     /**< basename rezultat (PNG) */
};

struct ns__ExtractFrameResponse {
    int   statusCode;
    char *statusMessage;
    char *resultFilename;
    int   frameWidth;
    int   frameHeight;
};

/* ---- getAudioMetadata ------------------------------------- */

struct ns__GetAudioMetadataRequest {
    char *filename;             /**< basename in input/ */
};

struct ns__GetAudioMetadataResponse {
    int    statusCode;
    char  *statusMessage;
    int    sampleRate;
    int    channels;
    int    bitsPerSample;
    long   numSamples;
    double durationSeconds;
    char  *format;              /**< e.g. "WAV PCM 16-bit" */
};

/* ---- convertAudio (re-encode / resample) ------------------ */

struct ns__ConvertAudioRequest {
    char *inputFilename;        /**< basename in input/ */
    char *outputFilename;       /**< basename in output/ */
    int   targetSampleRate;     /**< 0 = pastreaza nativ */
    int   targetChannels;       /**< 0 = mono(1), altfel 1 sau 2 */
};

struct ns__ConvertAudioResponse {
    int    statusCode;
    char  *statusMessage;
    char  *resultFilename;
    int    sampleRate;
    int    channels;
    long   numSamples;
};

/* ---- getJobStatus ----------------------------------------- */

struct ns__JobStatusRequest {
    char *jobId;
};

struct ns__JobStatusResponse {
    int   statusCode;           /**< 0=done, 1=running, 2=queued, 3=cancelled, -1=err */
    char *statusMessage;
    char *resultFilename;       /**< populat cand statusCode == 0 */
    int   progressPercent;      /**< 0..100, best-effort */
};

/* ---- cancelJob -------------------------------------------- */

struct ns__CancelJobRequest {
    char *jobId;
};

struct ns__CancelJobResponse {
    int   statusCode;
    char *statusMessage;
};

/* ========================================================== */
/*  B. OPERATII ADMIN (UX) - intretinere, fara fisiere         */
/* ========================================================== */

/* ---- pingServer (health) ---------------------------------- */

struct ns__PingRequest {
    char *clientTag;            /**< informativ */
};

struct ns__PingResponse {
    int   statusCode;
    char *statusMessage;
    char *serverVersion;
    long  serverEpoch;          /**< timpul curent al serverului */
};

/* ---- getServerStatus -------------------------------------- */

struct ns__ServerStatusRequest {
    int   verbose;
};

struct ns__ServerStatusResponse {
    int    statusCode;
    char  *statusMessage;
    long   uptimeSeconds;
    int    activeWorkers;
    int    queuedJobs;
    int    completedJobs;
    int    failedJobs;
    long   memoryKB;            /**< rezident set size, best-effort */
    char  *hostname;
};

/* ---- listServerFiles -------------------------------------- */

struct ns__ListFilesRequest {
    char *dir;                  /**< "input" sau "output" */
};

struct __ns__ListFilesArrayOfEntries {
    int                    __size;
    struct ns__FileEntry  *__ptr;
};

struct ns__ListFilesResponse {
    int                                  statusCode;
    char                                *statusMessage;
    struct __ns__ListFilesArrayOfEntries entries;
};

/* ---- deleteServerFile ------------------------------------- */

struct ns__DeleteFileRequest {
    char *filename;             /**< basename */
    char *dir;                  /**< "input" sau "output" */
};

struct ns__DeleteFileResponse {
    int   statusCode;
    char *statusMessage;
};

/* ---- getServerConfig -------------------------------------- */

struct ns__ConfigRequest {
    int dummy;                  /**< gSOAP doesn't like empty structs */
};

struct ns__ConfigResponse {
    int   statusCode;
    char *statusMessage;
    int   port;
    int   maxWorkers;
    int   logLevel;
    char *outputDir;
    char *inputDir;
    char *soapEndpoint;
};

/* ---- setLogLevel ------------------------------------------ */

struct ns__SetLogLevelRequest {
    int newLogLevel;
};

struct ns__SetLogLevelResponse {
    int   statusCode;
    char *statusMessage;
    int   oldLogLevel;
};

/* ---- getQueueStats ---------------------------------------- */

struct ns__QueueStatsRequest {
    int dummy;
};

struct ns__QueueStatsResponse {
    int   statusCode;
    char *statusMessage;
    int   queued;
    int   running;
    int   completed;
    int   failed;
    int   cancelled;
    int   workerThreads;
};

/* ---- clearOutputDir --------------------------------------- */

struct ns__ClearOutputRequest {
    int confirm;                /**< trebuie sa fie 1 ca sa se execute */
};

struct ns__ClearOutputResponse {
    int   statusCode;
    char *statusMessage;
    int   filesDeleted;
    long  bytesFreed;
};

/* ========================================================== */
/*  Declaratii de operatii SOAP                                */
/* ========================================================== */

/* --- REMOTE / IN ------------------------------------------- */
int ns__uploadFile(struct ns__UploadFileRequest    *req,
                   struct ns__UploadFileResponse   *res);

int ns__downloadFile(struct ns__DownloadFileRequest  *req,
                     struct ns__DownloadFileResponse *res);

int ns__analyzeAudio(struct ns__AnalyzeAudioRequest  *req,
                     struct ns__AnalyzeAudioResponse *res);

int ns__extractVideoFrame(struct ns__ExtractFrameRequest  *req,
                          struct ns__ExtractFrameResponse *res);

int ns__getAudioMetadata(struct ns__GetAudioMetadataRequest  *req,
                         struct ns__GetAudioMetadataResponse *res);

int ns__convertAudio(struct ns__ConvertAudioRequest  *req,
                     struct ns__ConvertAudioResponse *res);

int ns__getJobStatus(struct ns__JobStatusRequest  *req,
                     struct ns__JobStatusResponse *res);

int ns__cancelJob(struct ns__CancelJobRequest  *req,
                  struct ns__CancelJobResponse *res);

/* --- ADMIN / UX -------------------------------------------- */
int ns__pingServer(struct ns__PingRequest  *req,
                   struct ns__PingResponse *res);

int ns__getServerStatus(struct ns__ServerStatusRequest  *req,
                        struct ns__ServerStatusResponse *res);

int ns__listServerFiles(struct ns__ListFilesRequest  *req,
                        struct ns__ListFilesResponse *res);

int ns__deleteServerFile(struct ns__DeleteFileRequest  *req,
                         struct ns__DeleteFileResponse *res);

int ns__getServerConfig(struct ns__ConfigRequest  *req,
                        struct ns__ConfigResponse *res);

int ns__setLogLevel(struct ns__SetLogLevelRequest  *req,
                    struct ns__SetLogLevelResponse *res);

int ns__getQueueStats(struct ns__QueueStatsRequest  *req,
                      struct ns__QueueStatsResponse *res);

int ns__clearOutputDir(struct ns__ClearOutputRequest  *req,
                       struct ns__ClearOutputResponse *res);
