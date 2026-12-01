/* Deterministic coarse-wakeup regression for the paced macOS/Windows loop.
 * No SDL device exists: short host sleeps may take 8 ms, but the synthetic
 * guest clock must still consume 256-frame blocks at 48 kHz. */
#include "host_services.h"
#include <assert.h>
#include <stdio.h>
#include <string.h>
typedef uint64_t u64;
#define CELL_AUDIO_BLOCK_SAMPLES 256
#define CELL_AUDIO_SAMPLE_RATE 48000
#define TB_AUDIO_PACED 1
static int s_mix_thread_running = 1;
static u64 virtual_now;
static unsigned observed;
static float s_mix_buffer[512];
static unsigned sleep_quantum = 8000;
static u64 fake_now(void) { return virtual_now; }
static void fake_sleep(unsigned us) {
    virtual_now += (u64)(us > sleep_quantum ? us : sleep_quantum) * 1000;
    if (virtual_now >= 2000000000ull) s_mix_thread_running = 0;
}
#define tb_host_now fake_now
#define tb_host_sleep_us fake_sleep
static int audio_backend_room(void) { return -1; }
static void audio_backend_wait(void) { assert(!"No device must never wait on a backend"); }
static void audio_backend_submit(const float* data, unsigned frames) { (void)data; (void)frames; }
static unsigned audio_backend_queued_samples(void) { return 0; }
static void audio_mix_one_block(void) { ++observed; }
static void audio_dump_mix(void) {}
static void audio_notify_event_queues(void) {}
static float audio_mix_peak(void) { return 0; }
#include "sdk_overrides/audio_clock.inc"
int main(void) {
    for (unsigned quantum = 1000; quantum <= 16000; quantum *= 2) {
        sleep_quantum = quantum;
        observed = 0; virtual_now = 0; s_mix_thread_running = 1;
        audio_mix_thread_func(NULL);
        double expected = virtual_now * 48000.0 / (256.0 * 1e9);
        double difference = observed - expected;
        printf("sleep_quantum=%u blocks=%u expected=%.2f\n", quantum, observed, expected);
        assert(difference > -4 && difference < 4);
    }
    return 0;
}
