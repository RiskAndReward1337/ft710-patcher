/* DISPLAY V01-08 audio codec task, independent of the MAIN CAT interface.
   The position advances in play_advance only when the DSP accepts audio.
   The elapsed playback counter (+0x40) advances even when it does not. */
enum { VoiceWaitTicks = 100, VoiceStallUs = 1500000 };
static volatile unsigned voice_failed;
static volatile unsigned voice_drained;
static unsigned voice_guarded;
/* The command can already be on the wire when the user cancels. Keep
   the bounded waits attached to that request, even if the GUI goes idle
   before the codec task begins. The first wait consumes the token. */
static volatile unsigned voice_launch_pending;
static volatile uint32_t voice_launch_at;
static uint32_t voice_position, voice_progress_at;
static unsigned voice_warning, voice_bad_slot;
static uint32_t voice_warning_at;

static uint32_t voice_us(void)
{
    /* Stock OSTM tick increments this word by 10000 every 10 ms. */
    return *(volatile const uint32_t *)0x20800408;
}

static void voice_warn(unsigned slot, unsigned warning)
{
    voice_bad_slot = slot;
    voice_warning = warning;
    voice_warning_at = voice_us();
    voice_dirty = 1;
}

/* The three intercepted waits all pass TMO_FEVR (-1) as the fifth
   argument. Their return values are unused. Restore the caller's stack
   before taking the existing playback cleanup path on failure. */
__asm__(".pushsection .text.voice_wait,\"ax\"\n"
        ".global voice_wait_entry\n"
        "voice_wait_entry:\n"
        "push {r4,lr}\n"
        "sub sp, sp, #8\n"
        "str ip, [sp]\n"
        "bl voice_wait\n"
        "add sp, sp, #8\n"
        "pop {r4,lr}\n"
        "cmp r0, #0\n"
        "bxeq lr\n"
        "ldr pc, 1f\n"
        "1: .word 0x20106bd0\n"
        ".popsection");

int voice_wait(unsigned id, unsigned bits, unsigned mode, void *result, unsigned first)
{
    typedef int (*Wait)(unsigned, unsigned, unsigned, void *, int);
    const Wait wait = (Wait)0x20152988;
    volatile const uint32_t *audio = (void *)0x208000b0;
    if (first) {
        unsigned dispatched = voice_launch_pending && voice_us() - voice_launch_at < 2000000;
        voice_launch_pending = 0;
        voice_guarded = *(volatile const uint8_t *)0x208000b3 == 2 &&
                        (dispatched || voice_phase == VoiceStarting || voice_phase == VoicePlaying);
        voice_position = audio[0x3c / 4];
        voice_progress_at = voice_us();
    }
    if (!voice_guarded) {
        wait(id, bits, mode, result, -1);
        return 0;
    }
    int rc = wait(id, bits, mode, result, VoiceWaitTicks);
    uint32_t now = voice_us();
    uint32_t position = audio[0x3c / 4];
    if (position != voice_position) {
        voice_position = position;
        voice_progress_at = now;
    }
    /* Let the usual stop handler drain a healthy transfer first. If it
       cannot run because the codec is stuck, finish on the error path. */
    uint32_t limit = voice_phase == VoiceIdle ? 150000u : VoiceStallUs;
    if (rc || now - voice_progress_at >= limit) {
        voice_failed = 1;
        return 1;
    }
    if (position && position == audio[0x34 / 4])
        voice_drained = 1;
    return 0;
}

/* Inspect the selected file on every play, including every repeat. Use
   a private read handle and the radio's own header and slot-name check.
   Do not touch the codec's shared file handle or directory workspace. */
static int voice_file_valid(unsigned slot)
{
    static char path[] = "I:\\FT-710\\MESSAGE\\MSG_CH1.wav";
    static uint32_t header[23];
    typedef void *(*Open)(const char *, const char *);
    typedef int (*Size)(void *, uint32_t *);
    typedef unsigned (*Read)(void *, unsigned, unsigned, void *);
    typedef int (*Close)(void *);
    typedef int (*Check)(void *, const char *, unsigned);
    uint32_t size = 0;
    if (slot >= 5 || !((int (*)(void))0x20103ba0)())
        return 0;
    path[sizeof(path)-6] = '1' + slot;
    void *file = ((Open)0x20141abc)(path, "rb");
    if (!file)
        return 0;
    int valid = ((Size)0x2014af64)(file, &size) == 0 && size > sizeof(header) &&
                ((Read)0x20142a58)(header, sizeof(header), 1, file) == 1;
    int close = ((Close)0x20141ff0)(file);
    return valid && !close && !((Check)0x20105158)(header, path+sizeof(path)-12, 2) &&
           header[22] != 0 && header[22] <= size - sizeof(header) &&
           (header[22] & 3) == 0 && header[7] != 0;
}
