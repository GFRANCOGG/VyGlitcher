#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOGDI
#define NOGDI
#endif
#ifndef NOUSER
#define NOUSER
#endif
#include <windows.h>
#endif

#include "video.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_CAM_DEVICES 12
#define VIDEO_MAX_DIM 640
#define VIDEO_TARGET_FPS 30.0f
#define WIN_PIPE_BUFFER_BYTES (4U * 1024U * 1024U)

#if defined(_WIN32)
typedef struct {
    HANDLE readPipe;
    HANDLE errPipe;
    HANDLE processHandle;
    HANDLE threadHandle;
} WinSubprocess;

static WinSubprocess sVideoProc = { INVALID_HANDLE_VALUE, INVALID_HANDLE_VALUE, NULL, NULL };
static size_t sPartialReadBytes = 0;
#endif

static FILE *sVideoPipe = NULL;
static VideoSourceMode sVideoMode = VIDEO_SOURCE_NONE;
static bool sVideoPaused = false;
static int sVideoW = 0;
static int sVideoH = 0;
static Color *sFrameBuffer = NULL;

static char sCurrentFilePath[1024] = "";
static char sActiveLabel[256] = "Nessun video";

static char sCamNames[MAX_CAM_DEVICES][128];
static int sCamCount = 0;
static int sCurrentCamIndex = 0;

#if defined(_WIN32)
static void ResolveLocalOrPathBinary(const char *exeName, char *outBin, size_t outSize) {
    bool foundLocal = false;
    if (exeName != NULL && outBin != NULL && outSize > 0) {
        const char *appDir = GetApplicationDirectory();
        if (appDir != NULL && appDir[0] != '\0') {
            char candidate[1024];
            size_t dirLen = strlen(appDir);
            char lastChar = appDir[dirLen - 1];
            if (lastChar == '\\' || lastChar == '/') {
                snprintf(candidate, sizeof(candidate), "%s%s", appDir, exeName);
            } else {
                snprintf(candidate, sizeof(candidate), "%s\\%s", appDir, exeName);
            }

            if (FileExists(candidate)) {
                snprintf(outBin, outSize, "\"%s\"", candidate);
                foundLocal = true;
            }
        }
        if (!foundLocal) {
            snprintf(outBin, outSize, "%s", exeName);
        }
    }
}

static void DrainPipeToBuffer(HANDLE hPipe, char *buf, size_t bufSize) {
    if (hPipe != INVALID_HANDLE_VALUE && buf != NULL && bufSize > 1) {
        size_t used = 0;
        bool done = false;
        while (used < bufSize - 1 && !done) {
            DWORD avail = 0;
            if (!PeekNamedPipe(hPipe, NULL, 0, NULL, &avail, NULL)) {
                done = true;
            } else if (avail == 0) {
                DWORD exitCode = 0;
                if (sVideoProc.processHandle != NULL &&
                    GetExitCodeProcess(sVideoProc.processHandle, &exitCode) &&
                    exitCode != STILL_ACTIVE) {
                    done = true;
                } else {
                    done = true;
                }
            } else {
                DWORD toRead = avail;
                if ((size_t)toRead > (bufSize - 1 - used)) {
                    toRead = (DWORD)(bufSize - 1 - used);
                }
                DWORD got = 0;
                if (ReadFile(hPipe, buf + used, toRead, &got, NULL) && got > 0) {
                    used += (size_t)got;
                } else {
                    done = true;
                }
            }
        }
        buf[used] = '\0';
        while (used > 0 && (buf[used - 1] == '\r' || buf[used - 1] == '\n' || buf[used - 1] == ' ')) {
            buf[used - 1] = '\0';
            used--;
        }
    }
}

static void CloseWinProcessInternal(WinSubprocess *proc) {
    sPartialReadBytes = 0;
    if (proc != NULL) {
        if (proc->readPipe != INVALID_HANDLE_VALUE) {
            CloseHandle(proc->readPipe);
            proc->readPipe = INVALID_HANDLE_VALUE;
        }
        if (proc->errPipe != INVALID_HANDLE_VALUE) {
            CloseHandle(proc->errPipe);
            proc->errPipe = INVALID_HANDLE_VALUE;
        }
        if (proc->processHandle != NULL) {
            DWORD exitCode = 0;
            if (!GetExitCodeProcess(proc->processHandle, &exitCode) || exitCode == STILL_ACTIVE) {
                TerminateProcess(proc->processHandle, 0);
                WaitForSingleObject(proc->processHandle, 100);
            }
            CloseHandle(proc->processHandle);
            proc->processHandle = NULL;
        }
        if (proc->threadHandle != NULL) {
            CloseHandle(proc->threadHandle);
            proc->threadHandle = NULL;
        }
    }
}

static bool SpawnHiddenProcessPipe(char *commandLine, bool mergeStderr, WinSubprocess *outProc) {
    bool ok = false;
    if (commandLine != NULL && outProc != NULL) {
        outProc->readPipe = INVALID_HANDLE_VALUE;
        outProc->errPipe = INVALID_HANDLE_VALUE;
        outProc->processHandle = NULL;
        outProc->threadHandle = NULL;

        SECURITY_ATTRIBUTES sa;
        memset(&sa, 0, sizeof(sa));
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        sa.lpSecurityDescriptor = NULL;

        HANDLE hRead = INVALID_HANDLE_VALUE;
        HANDLE hWrite = INVALID_HANDLE_VALUE;
        HANDLE hErrRead = INVALID_HANDLE_VALUE;
        HANDLE hErrWrite = INVALID_HANDLE_VALUE;

        bool pipesOk = CreatePipe(&hRead, &hWrite, &sa, WIN_PIPE_BUFFER_BYTES);
        if (pipesOk && !mergeStderr) {
            pipesOk = CreatePipe(&hErrRead, &hErrWrite, &sa, 4096U);
        }

        if (pipesOk) {
            bool inheritOk = SetHandleInformation(hRead, HANDLE_FLAG_INHERIT, 0);
            if (inheritOk && !mergeStderr && hErrRead != INVALID_HANDLE_VALUE) {
                inheritOk = SetHandleInformation(hErrRead, HANDLE_FLAG_INHERIT, 0);
            }

            if (inheritOk) {
                STARTUPINFOA si;
                PROCESS_INFORMATION pi;
                memset(&si, 0, sizeof(si));
                memset(&pi, 0, sizeof(pi));

                si.cb = sizeof(si);
                si.dwFlags = STARTF_USESTDHANDLES;
                si.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
                si.hStdOutput = hWrite;
                si.hStdError = mergeStderr ? hWrite : hErrWrite;

                BOOL created = CreateProcessA(
                    NULL,
                    commandLine,
                    NULL,
                    NULL,
                    TRUE,
                    CREATE_NO_WINDOW,
                    NULL,
                    NULL,
                    &si,
                    &pi
                );

                if (created) {
                    outProc->readPipe = hRead;
                    outProc->errPipe = mergeStderr ? INVALID_HANDLE_VALUE : hErrRead;
                    outProc->processHandle = pi.hProcess;
                    outProc->threadHandle = pi.hThread;
                    hRead = INVALID_HANDLE_VALUE;
                    hErrRead = INVALID_HANDLE_VALUE;
                    ok = true;
                }
            }
        }

        if (hWrite != INVALID_HANDLE_VALUE) { CloseHandle(hWrite); }
        if (hErrWrite != INVALID_HANDLE_VALUE) { CloseHandle(hErrWrite); }
        if (hRead != INVALID_HANDLE_VALUE) { CloseHandle(hRead); }
        if (hErrRead != INVALID_HANDLE_VALUE) { CloseHandle(hErrRead); }
    }
    return ok;
}

static bool TryReadFrameFromWinPipe(HANDLE hPipe, void *dst, size_t expectedBytes, bool *outPipeBroken) {
    bool gotFrame = false;
    if (outPipeBroken != NULL) {
        *outPipeBroken = false;
    }

    if (hPipe != INVALID_HANDLE_VALUE && dst != NULL && expectedBytes > 0) {
        unsigned char *out = (unsigned char *)dst;
        bool readFailed = false;
        bool keepDraining = true;

        while (sPartialReadBytes < expectedBytes && !readFailed && keepDraining) {
            DWORD avail = 0;
            if (!PeekNamedPipe(hPipe, NULL, 0, NULL, &avail, NULL)) {
                DWORD err = GetLastError();
                if (err != ERROR_BROKEN_PIPE) {
                    readFailed = true;
                }
                keepDraining = false;
            } else if (avail == 0) {
                keepDraining = false;
            } else {
                size_t needed = expectedBytes - sPartialReadBytes;
                DWORD toRead = avail;
                if ((size_t)toRead > needed) {
                    toRead = (DWORD)needed;
                }

                DWORD got = 0;
                if (!ReadFile(hPipe, out + sPartialReadBytes, toRead, &got, NULL)) {
                    readFailed = true;
                    keepDraining = false;
                } else if (got == 0) {
                    keepDraining = false;
                } else {
                    sPartialReadBytes += (size_t)got;
                }
            }
        }

        if (sPartialReadBytes == expectedBytes && !readFailed) {
            sPartialReadBytes = 0;
            gotFrame = true;
        } else if (readFailed && outPipeBroken != NULL) {
            *outPipeBroken = true;
        } else if (!readFailed) {
            DWORD exitCode = 0;
            if (sVideoProc.processHandle != NULL &&
                GetExitCodeProcess(sVideoProc.processHandle, &exitCode) &&
                exitCode != STILL_ACTIVE) {
                DWORD finalAvail = 0;
                if (!PeekNamedPipe(hPipe, NULL, 0, NULL, &finalAvail, NULL) || finalAvail == 0) {
                    if (outPipeBroken != NULL) {
                        *outPipeBroken = true;
                    }
                }
            }
        }
    }

    return gotFrame;
}
#endif

static void ClosePipeInternal(void) {
#if defined(_WIN32)
    CloseWinProcessInternal(&sVideoProc);
#endif
    if (sVideoPipe != NULL) {
#if defined(_WIN32)
        _pclose(sVideoPipe);
#else
        pclose(sVideoPipe);
#endif
        sVideoPipe = NULL;
    }
}

static bool ProbeVideoDimensions(const char *filePath, int *outW, int *outH) {
    int w = 0;
    int h = 0;
    bool ok = false;

#if defined(_WIN32)
    char ffprobeBin[1060];
    ResolveLocalOrPathBinary("ffprobe.exe", ffprobeBin, sizeof(ffprobeBin));

    char cmd[2700];
    snprintf(
        cmd,
        sizeof(cmd),
        "%s -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0:s=x \"%s\"",
        ffprobeBin,
        filePath
    );

    WinSubprocess proc;
    if (SpawnHiddenProcessPipe(cmd, false, &proc)) {
        char buf[128];
        size_t used = 0;
        bool doneReading = false;
        while (used < sizeof(buf) - 1 && !doneReading) {
            DWORD got = 0;
            if (ReadFile(proc.readPipe, buf + used, (DWORD)(sizeof(buf) - 1 - used), &got, NULL) && got > 0) {
                used += (size_t)got;
            } else {
                doneReading = true;
            }
        }
        buf[used] = '\0';
        if (used > 0 && sscanf(buf, "%dx%d", &w, &h) == 2 && w > 16 && h > 16) {
            ok = true;
        }
        CloseWinProcessInternal(&proc);
    }
#else
    char cmd[1600];
    snprintf(
        cmd,
        sizeof(cmd),
        "ffprobe -v error -select_streams v:0 -show_entries stream=width,height -of csv=p=0:s=x \"%s\" 2>/dev/null",
        filePath
    );
    FILE *p = popen(cmd, "r");
    if (p != NULL) {
        ok = (fscanf(p, "%dx%d", &w, &h) == 2 && w > 16 && h > 16);
        pclose(p);
    }
#endif

    if (!ok) {
        w = 640;
        h = 360;
    }

    if (w > VIDEO_MAX_DIM || h > VIDEO_MAX_DIM) {
        float aspect = (float)w / (float)h;
        if (w >= h) {
            w = VIDEO_MAX_DIM;
            h = (int)((float)VIDEO_MAX_DIM / aspect);
        } else {
            h = VIDEO_MAX_DIM;
            w = (int)((float)VIDEO_MAX_DIM * aspect);
        }
    }

    w &= ~1;
    h &= ~1;
    if (w < 32) { w = 32; }
    if (h < 32) { h = 32; }

    *outW = w;
    *outH = h;
    return true;
}

static void EnumerateCameraDevices(void) {
    sCamCount = 0;
#if defined(_WIN32)
    char ffmpegBin[1060];
    ResolveLocalOrPathBinary("ffmpeg.exe", ffmpegBin, sizeof(ffmpegBin));

    char cmd[1200];
    snprintf(cmd, sizeof(cmd), "%s -list_devices true -f dshow -i dummy", ffmpegBin);

    WinSubprocess proc;
    if (SpawnHiddenProcessPipe(cmd, true, &proc)) {
        char accum[8192];
        size_t used = 0;
        bool doneReading = false;
        while (used < sizeof(accum) - 1 && !doneReading) {
            DWORD got = 0;
            if (ReadFile(proc.readPipe, accum + used, (DWORD)(sizeof(accum) - 1 - used), &got, NULL) && got > 0) {
                used += (size_t)got;
            } else {
                doneReading = true;
            }
        }
        accum[used] = '\0';
        CloseWinProcessInternal(&proc);

        char *lineStart = accum;
        while (*lineStart != '\0' && sCamCount < MAX_CAM_DEVICES) {
            char *lineEnd = strchr(lineStart, '\n');
            if (lineEnd != NULL) {
                *lineEnd = '\0';
            }

            if (strstr(lineStart, "(video)") != NULL) {
                char *q1 = strchr(lineStart, '"');
                if (q1 != NULL) {
                    char *q2 = strchr(q1 + 1, '"');
                    if (q2 != NULL && q2 > q1 + 1) {
                        size_t len = (size_t)(q2 - (q1 + 1));
                        if (len >= sizeof(sCamNames[0])) {
                            len = sizeof(sCamNames[0]) - 1;
                        }
                        memcpy(sCamNames[sCamCount], q1 + 1, len);
                        sCamNames[sCamCount][len] = '\0';
                        sCamCount++;
                    }
                }
            }

            if (lineEnd != NULL) {
                lineStart = lineEnd + 1;
            } else {
                lineStart += strlen(lineStart);
            }
        }
    }
#else
    for (int i = 0; i < 4; i++) {
        char dev[32];
        snprintf(dev, sizeof(dev), "/dev/video%d", i);
        if (FileExists(dev)) {
            snprintf(sCamNames[sCamCount], sizeof(sCamNames[0]), "%s", dev);
            sCamCount++;
        }
    }
#endif
}

void video_init(void) {
#if defined(_WIN32)
    sVideoProc.readPipe = INVALID_HANDLE_VALUE;
    sVideoProc.errPipe = INVALID_HANDLE_VALUE;
    sVideoProc.processHandle = NULL;
    sVideoProc.threadHandle = NULL;
    sPartialReadBytes = 0;
#endif
    sVideoPipe = NULL;
    sVideoMode = VIDEO_SOURCE_NONE;
    sVideoPaused = false;
    sVideoW = 0;
    sVideoH = 0;
}

void video_stop(void) {
#if defined(_WIN32)
    char errText[160] = "";
    if (sVideoProc.errPipe != INVALID_HANDLE_VALUE) {
        DrainPipeToBuffer(sVideoProc.errPipe, errText, sizeof(errText));
    }
#endif
    ClosePipeInternal();
    sVideoMode = VIDEO_SOURCE_NONE;
    sVideoPaused = false;
#if defined(_WIN32)
    if (errText[0] != '\0') {
        snprintf(sActiveLabel, sizeof(sActiveLabel), "Stop: %.220s", errText);
    } else {
        snprintf(sActiveLabel, sizeof(sActiveLabel), "Nessun video");
    }
#else
    snprintf(sActiveLabel, sizeof(sActiveLabel), "Nessun video");
#endif
}

void video_close(void) {
    video_stop();
    if (sFrameBuffer != NULL) {
        free(sFrameBuffer);
        sFrameBuffer = NULL;
    }
}

bool video_open_file(const char *filePath) {
    bool opened = false;
    if (filePath != NULL && FileExists(filePath)) {
        int w = 0;
        int h = 0;
        ProbeVideoDimensions(filePath, &w, &h);

        ClosePipeInternal();

        size_t bytes = (size_t)w * (size_t)h * sizeof(Color);
        Color *newBuf = (Color *)realloc(sFrameBuffer, bytes);
        if (newBuf != NULL) {
            sFrameBuffer = newBuf;
            memset(sFrameBuffer, 0, bytes);

            bool pipeReady = false;
#if defined(_WIN32)
            char ffmpegBin[1060];
            ResolveLocalOrPathBinary("ffmpeg.exe", ffmpegBin, sizeof(ffmpegBin));

            char cmd[2900];
            snprintf(
                cmd,
                sizeof(cmd),
                "%s -loglevel error -stream_loop -1 -i \"%s\" -vf scale=%d:%d -r 30 -f rawvideo -pix_fmt rgba -",
                ffmpegBin,
                filePath,
                w,
                h
            );
            pipeReady = SpawnHiddenProcessPipe(cmd, false, &sVideoProc);
#else
            char cmd[1800];
            snprintf(
                cmd,
                sizeof(cmd),
                "ffmpeg -loglevel error -stream_loop -1 -i \"%s\" -vf scale=%d:%d -r 30 -f rawvideo -pix_fmt rgba -",
                filePath,
                w,
                h
            );
            sVideoPipe = popen(cmd, "r");
            pipeReady = (sVideoPipe != NULL);
#endif

            if (pipeReady) {
                sVideoW = w;
                sVideoH = h;
                sVideoMode = VIDEO_SOURCE_FILE;
                sVideoPaused = false;
                snprintf(sCurrentFilePath, sizeof(sCurrentFilePath), "%s", filePath);
                snprintf(sActiveLabel, sizeof(sActiveLabel), "Video: %s", GetFileName(filePath));
                opened = true;
            }
        }
    }
    return opened;
}

bool video_start_camera(int deviceIndex) {
    bool started = false;
    if (sCamCount == 0) {
        EnumerateCameraDevices();
    }
    if (sCamCount > 0) {
        int idx = deviceIndex;
        if (idx < 0 || idx >= sCamCount) {
            idx = 0;
        }

        int w = 640;
        int h = 360;

        ClosePipeInternal();

        size_t bytes = (size_t)w * (size_t)h * sizeof(Color);
        Color *newBuf = (Color *)realloc(sFrameBuffer, bytes);
        if (newBuf != NULL) {
            sFrameBuffer = newBuf;
            memset(sFrameBuffer, 0, bytes);

            bool pipeReady = false;
#if defined(_WIN32)
            char ffmpegBin[1060];
            ResolveLocalOrPathBinary("ffmpeg.exe", ffmpegBin, sizeof(ffmpegBin));

            char cmd[2100];
            snprintf(
                cmd,
                sizeof(cmd),
                "%s -loglevel error -f dshow -rtbufsize 64M -i video=\"%s\" -vf scale=%d:%d -r 30 -f rawvideo -pix_fmt rgba -",
                ffmpegBin,
                sCamNames[idx],
                w,
                h
            );
            pipeReady = SpawnHiddenProcessPipe(cmd, false, &sVideoProc);
#else
            char cmd[1024];
            snprintf(
                cmd,
                sizeof(cmd),
                "ffmpeg -loglevel error -f v4l2 -i \"%s\" -vf scale=%d:%d -r 30 -f rawvideo -pix_fmt rgba -",
                sCamNames[idx],
                w,
                h
            );
            sVideoPipe = popen(cmd, "r");
            pipeReady = (sVideoPipe != NULL);
#endif

            if (pipeReady) {
                sCurrentCamIndex = idx;
                sVideoW = w;
                sVideoH = h;
                sVideoMode = VIDEO_SOURCE_CAMERA;
                sVideoPaused = false;
                snprintf(sActiveLabel, sizeof(sActiveLabel), "Cam: %s", sCamNames[idx]);
                started = true;
            }
        }
    }
    return started;
}

bool video_cycle_camera(void) {
    bool cycled = false;
    if (sCamCount <= 1) {
        EnumerateCameraDevices();
    }
    if (sCamCount > 0) {
        int next = (sCurrentCamIndex + 1) % sCamCount;
        cycled = video_start_camera(next);
    }
    return cycled;
}

VideoSourceMode video_get_mode(void) {
    return sVideoMode;
}

bool video_is_active(void) {
#if defined(_WIN32)
    return (sVideoMode != VIDEO_SOURCE_NONE && sVideoProc.readPipe != INVALID_HANDLE_VALUE);
#else
    return (sVideoMode != VIDEO_SOURCE_NONE && sVideoPipe != NULL);
#endif
}

void video_toggle_pause(void) {
    if (sVideoMode == VIDEO_SOURCE_FILE) {
        sVideoPaused = !sVideoPaused;
    }
}

bool video_is_paused(void) {
    return sVideoPaused;
}

const char *video_get_active_label(void) {
    return sActiveLabel;
}

bool video_fetch_frame(Color **outPixels, int *outW, int *outH, float dt) {
    (void)dt;
    bool frameReady = false;

    if (video_is_active() && sFrameBuffer != NULL && !sVideoPaused) {
        size_t expectedBytes = (size_t)sVideoW * (size_t)sVideoH * sizeof(Color);
        bool pipeBroken = false;
        bool gotFrame = false;

#if defined(_WIN32)
        gotFrame = TryReadFrameFromWinPipe(sVideoProc.readPipe, sFrameBuffer, expectedBytes, &pipeBroken);
#else
        size_t readBytes = fread(sFrameBuffer, 1, expectedBytes, sVideoPipe);
        if (readBytes == expectedBytes) {
            gotFrame = true;
        } else {
            pipeBroken = true;
        }
#endif

        if (gotFrame) {
            if (outPixels != NULL) { *outPixels = sFrameBuffer; }
            if (outW != NULL) { *outW = sVideoW; }
            if (outH != NULL) { *outH = sVideoH; }
            frameReady = true;
        } else if (pipeBroken) {
            video_stop();
        }
    }

    return frameReady;
}