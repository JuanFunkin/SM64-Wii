/* Audio Wii (AESND): PCM estereo s16 a 32 kHz con buffer circular. */
#include <gccore.h>
#include <aesndlib.h>
#include <malloc.h>
#include <string.h>
#include "../audio/audio_api.h"

#define RING_SAMPLES 32768
#define DMA_SAMPLES 1024
#define TARGET_BUFFER 8192

static int16_t ring[RING_SAMPLES * 2] __attribute__((aligned(32)));
static volatile uint32_t rd, wr;
static AESNDPB *voice;
static uint8_t *dma[2];
static int cur;
static volatile uint32_t stat_under, stat_drop;

static uint32_t fill(void) {
    return wr - rd;
}

static void voice_cb(AESNDPB *pb, uint32_t state) {
    uint32_t avail, take;
    uint32_t irq;
    int16_t *out;

    if (state != VOICE_STATE_STREAM) return;
    out = (int16_t *) dma[cur];

    /* El callback consume lo disponible y rellena solo el resto con silencio.
       Asi una falta temporal de muestras no congela el cursor del anillo. */
    irq = IRQ_Disable();
    avail = wr - rd;
    take = avail > DMA_SAMPLES ? DMA_SAMPLES : avail;
    IRQ_Restore(irq);

    if (take != 0) {
        for (uint32_t i = 0; i < take; i++) {
            uint32_t p = (rd + i) % RING_SAMPLES;
            out[i * 2] = ring[p * 2];
            out[i * 2 + 1] = ring[p * 2 + 1];
        }
    }
    if (take < DMA_SAMPLES) {
        memset(out + take * 2, 0, (DMA_SAMPLES - take) * 4);
        stat_under++;
    }

    irq = IRQ_Disable();
    rd += take;
    IRQ_Restore(irq);

    DCFlushRange(out, DMA_SAMPLES * 4);
    AESND_SetVoiceBuffer(pb, out, DMA_SAMPLES * 4);
    cur ^= 1;
}

static bool wii_audio_init(void) {
    rd = wr = 0;
    stat_under = stat_drop = 0;
    cur = 0;
    AESND_Init();
    dma[0] = memalign(32, DMA_SAMPLES * 4);
    dma[1] = memalign(32, DMA_SAMPLES * 4);
    if (!dma[0] || !dma[1]) return false;
    memset(dma[0], 0, DMA_SAMPLES * 4);
    memset(dma[1], 0, DMA_SAMPLES * 4);
    DCFlushRange(dma[0], DMA_SAMPLES * 4);
    DCFlushRange(dma[1], DMA_SAMPLES * 4);
    voice = AESND_AllocateVoice(voice_cb);
    if (!voice) return false;
    AESND_SetVoiceFormat(voice, VOICE_STEREO16);
    AESND_SetVoiceFrequency(voice, 32000);
    AESND_SetVoiceVolume(voice, 255, 255);
    AESND_SetVoiceStream(voice, true);
    AESND_SetVoiceBuffer(voice, dma[0], DMA_SAMPLES * 4);
    AESND_SetVoiceStop(voice, false);
    AESND_Pause(false);
    cur = 1;
    return true;
}

static int wii_audio_buffered(void) { return (int) fill(); }
static int wii_audio_desired(void) { return TARGET_BUFFER; }
int wii_audio_fill(void) { return (int) fill(); }
void wii_audio_stats(unsigned *under, unsigned *drop) {
    if (under) *under = stat_under;
    if (drop) *drop = stat_drop;
}

static void wii_audio_play(const uint8_t *buf, size_t len) {
    const int16_t *s = (const int16_t *) buf;
    size_t n = len / 4;
    uint32_t irq;

    if (!buf || n == 0) return;
    if (n > RING_SAMPLES) {
        s += (n - RING_SAMPLES) * 2;
        n = RING_SAMPLES;
        stat_drop++;
    }

    /* Si el productor se adelanta, descarta las muestras mas antiguas para
       conservar audio reciente y evitar que el buffer se quede bloqueado. */
    irq = IRQ_Disable();
    uint32_t used = wr - rd;
    if (used + n > RING_SAMPLES) {
        uint32_t discard = used + (uint32_t)n - RING_SAMPLES;
        rd += discard;
        stat_drop++;
    }
    IRQ_Restore(irq);

    for (size_t i = 0; i < n; i++) {
        uint32_t p = (wr + (uint32_t)i) % RING_SAMPLES;
        ring[p * 2] = s[i * 2];
        ring[p * 2 + 1] = s[i * 2 + 1];
    }
    irq = IRQ_Disable();
    wr += (uint32_t)n;
    IRQ_Restore(irq);
}

struct AudioAPI audio_wii = { wii_audio_init, wii_audio_buffered, wii_audio_desired, wii_audio_play };
