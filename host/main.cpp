// leon360 test host: the game core as a big-endian 32-bit PowerPC Linux program, run under qemu-ppc.
//
//   qemu-ppc leon360_host [--data DIR] [--frames N]
//
// No picture (RE4_GX_DUMP=DIR dumps the GX chunks, CubeEvil4's core_api.cpp).
// Sound goes to a WAV when L360_AUDIO_OUT names one. Pads come from RE4_PAD_SCRIPT (CubeEvil4's pad.cpp).
// The log goes to stderr and to L360_LOG when set. It checks the big-endian path of the game before the console.
#include "leon360_modules.h"
#include "re4_core.h"
#include "re4_runtime.h"

#include <pthread.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <ucontext.h>
#include <unistd.h>

extern "C" void re4_vi_vsync(long long ns);
extern "C" void re4_add_frame_hook(void (*hook)(unsigned));

static long long monoNs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long) ts.tv_sec * 1000000000LL + ts.tv_nsec;
}

static void sleepUntil(long long ns)
{
    timespec ts = {(time_t) (ns / 1000000000LL), (long) (ns % 1000000000LL)};
    clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, 0);
}

static void* displayThread(void*)
{
    const double period = 1e9 * 1001.0 / 60000.0;  // 59.94 Hz
    const long long t0 = monoNs();
    for (long long k = 1;; k++) {
        const long long at = t0 + (long long) (k * period);
        sleepUntil(at);
        re4_vi_vsync(at);
    }
    return 0;
}

static FILE* gWav;
static unsigned gWavFrames;

static void wavHeader()
{
    const unsigned bytes = gWavFrames * 4, riff = 36 + bytes, fmt = 16, rate = 32000, byteRate = 128000;
    const unsigned short pcm = 1, channels = 2, align = 4, bits = 16;
    // little-endian fields, written byte by byte (the host is big-endian)
    auto le32 = [](unsigned v) { for (int i = 0; i < 4; i++) fputc((v >> (8 * i)) & 0xFF, gWav); };
    auto le16 = [](unsigned v) { for (int i = 0; i < 2; i++) fputc((v >> (8 * i)) & 0xFF, gWav); };
    fseek(gWav, 0, SEEK_SET);
    fwrite("RIFF", 1, 4, gWav);
    le32(riff);
    fwrite("WAVEfmt ", 1, 8, gWav);
    le32(fmt);
    le16(pcm);
    le16(channels);
    le32(rate);
    le32(byteRate);
    le16(align);
    le16(bits);
    fwrite("data", 1, 4, gWav);
    le32(bytes);
    fseek(gWav, 0, SEEK_END);
    fflush(gWav);
}

static void* audioThread(void*)
{
    enum { kFrames = 256 };
    static short pcm[kFrames * 2];
    static unsigned char le[kFrames * 4];
    const double period = kFrames * 1e9 / 32000.0;
    const long long t0 = monoNs();
    for (long long k = 1;; k++) {
        sleepUntil(t0 + (long long) (k * period));
        re4_audio_read(pcm, kFrames);
        for (int i = 0; i < kFrames * 2; i++) {
            le[2 * i] = (unsigned char) (pcm[i] & 0xFF);
            le[2 * i + 1] = (unsigned char) ((unsigned short) pcm[i] >> 8);
        }
        fwrite(le, sizeof le, 1, gWav);
        gWavFrames += kFrames;
        if (k % 1250 == 0) {
            wavHeader();
        }
    }
    return 0;
}

static void crashHandler(int sig, siginfo_t* si, void* context)
{
    ucontext_t* uc = (ucontext_t*) context;
    unsigned long nip = 0, lr = 0, r1 = 0;
#if defined(__powerpc__)
    nip = uc->uc_mcontext.uc_regs->gregs[32];
    lr = uc->uc_mcontext.uc_regs->gregs[36];
    r1 = uc->uc_mcontext.uc_regs->gregs[1];
#endif
    char text[200];
    int n = snprintf(text, sizeof(text), "leon360 host: signal %d at address %p, nip 0x%08lx lr 0x%08lx r1 0x%08lx\n",
                     sig, si->si_addr, nip, lr, r1);
    write(2, text, n);
    re4_log("leon360 host: signal %d at address %p, nip 0x%08lx lr 0x%08lx r1 0x%08lx", sig, si->si_addr, nip, lr,
            r1);
    _exit(128 + sig);
}

static unsigned gStopFrame;

static void frameHook(unsigned frame)
{
    if (gStopFrame && frame >= gStopFrame) {
        re4_log("leon360 host: %u frames, stopping", frame);
        if (gWav) {
            wavHeader();
        }
        _exit(0);
    }
}

int main(int argc, char** argv)
{
    const char* data = "data";
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--data") == 0 && i + 1 < argc) {
            data = argv[++i];
        } else if (strcmp(argv[i], "--frames") == 0 && i + 1 < argc) {
            gStopFrame = (unsigned) strtoul(argv[++i], 0, 10);
        }
    }
    if (const char* log = getenv("L360_LOG")) {
        re4_log_file(log);
    }
    re4_set_data_dir(data);
    struct sigaction crash;
    memset(&crash, 0, sizeof(crash));
    crash.sa_sigaction = crashHandler;
    crash.sa_flags = SA_SIGINFO;
    sigaction(SIGSEGV, &crash, 0);
    sigaction(SIGBUS, &crash, 0);
    sigaction(SIGILL, &crash, 0);
    sigaction(SIGFPE, &crash, 0);
    sigaction(SIGABRT, &crash, 0);
    l360_modules_init();
    re4_add_frame_hook(frameHook);
    pthread_t t;
    pthread_create(&t, 0, displayThread, 0);
    if (const char* out = getenv("L360_AUDIO_OUT")) {
        if ((gWav = fopen(out, "wb")) != 0) {
            static const char header[44] = {0};
            fwrite(header, 1, sizeof header, gWav);
            pthread_create(&t, 0, audioThread, 0);
        }
    }
    re4_log("leon360 host: starting re4_game_main (data %s)", data);
    int ret = re4_os_run(re4_game_main);
    re4_log("leon360 host: re4_game_main returned %d", ret);
    _exit(ret);
}
