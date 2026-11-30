// The device tests of the voice library (mkwmp_voice.h, MKWMP_VOICE_TEST_API): the microphone's peak and the chime in
// the engine itself, headless (no device), and the exports of the library that was built (argv[1]): present, and
// quiet while no test runs. Links the engine objects as voice_engine_test does (mkwmp_voice.cpp is left out).
#include "mkwmp_voice.h"
#include "voice_audio.h"
#include "voice_audio_testing.h"

#ifdef _WIN32
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <vector>

namespace audio = fi::audio;

static int failures;
#define CHECK(c) do { if (!(c)) { std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); failures++; } } while (0)

namespace fi {
void Log(const char *, ...) {}
} // namespace fi

static void Headless() {
    CHECK(audio::testing::StartHeadless([](const uint8_t *, size_t, uint8_t, uint16_t, uint32_t) {}));
    audio::MicPeak(); // forget what an earlier start left
    // 300 ms of a 440 Hz tone at half scale, then 300 ms of silence
    std::vector<float> tone(14400), silence(14400, 0.0f);
    for (size_t i = 0; i < tone.size(); i++) tone[i] = 0.5f * std::sin(2.0f * 3.14159265f * 440.0f * static_cast<float>(i) / 48000.0f);
    audio::testing::ProcessCapture(tone.data(), tone.size(), 48000, 1);
    const float loud = audio::MicPeak();
    CHECK(loud > 0.05f && loud <= 1.0f);
    CHECK(audio::MicPeak() == 0.0f); // reading resets it
    audio::testing::ProcessCapture(silence.data(), silence.size(), 48000, 1); // the filters ring out
    audio::MicPeak();
    audio::testing::ProcessCapture(silence.data(), silence.size(), 48000, 1);
    CHECK(audio::MicPeak() < 0.01f);
    // a louder input reads louder
    audio::SetMicGain(0.25f);
    audio::testing::ProcessCapture(tone.data(), tone.size(), 48000, 1);
    const float soft = audio::MicPeak();
    CHECK(soft < loud);
    audio::SetMicGain(1.0f);

    // the chime: heard in the mix, ends by itself, and a gain of 0 is silent
    std::vector<float> mix(2 * 4800);
    audio::testing::PullMixStereo(mix.data(), 4800);
    double energy = 0;
    for (float v : mix) energy += static_cast<double>(v) * v;
    CHECK(energy == 0.0 && !audio::ChimePlaying());
    audio::PlayChime(1.0f);
    CHECK(audio::ChimePlaying());
    energy = 0;
    for (int block = 0; block < 6; block++) { // 0.6 s > the chime's 0.5 s
        audio::testing::PullMixStereo(mix.data(), 4800);
        for (float v : mix) energy += static_cast<double>(v) * v;
    }
    CHECK(energy > 1.0 && !audio::ChimePlaying());
    audio::PlayChime(0.0f);
    audio::testing::PullMixStereo(mix.data(), 4800);
    energy = 0;
    for (float v : mix) energy += static_cast<double>(v) * v;
    CHECK(energy == 0.0);
    audio::Stop();
}

static void Library(const char *path) {
#ifdef _WIN32
    void *lib = LoadLibraryA(path);
#define SYM(name) reinterpret_cast<void *>(GetProcAddress(static_cast<HMODULE>(lib), name))
#else
    void *lib = dlopen(path, RTLD_NOW | RTLD_LOCAL);
#define SYM(name) dlsym(lib, name)
#endif
    CHECK(lib != nullptr);
    if (!lib) return;
    auto api = reinterpret_cast<int (*)(void)>(SYM("mkwmp_voice_test_api"));
    auto mic = reinterpret_cast<int (*)(int, int, const char *, const char *, int, int)>(SYM("mkwmp_voice_test_mic"));
    auto level = reinterpret_cast<int (*)(void)>(SYM("mkwmp_voice_test_level"));
    auto status = reinterpret_cast<int (*)(void)>(SYM("mkwmp_voice_test_status"));
    auto stop = reinterpret_cast<void (*)(void)>(SYM("mkwmp_voice_test_stop"));
    auto abi = reinterpret_cast<int (*)(void)>(SYM("mkwmp_voice_abi"));
    auto devices = reinterpret_cast<int (*)(char *, int)>(SYM("mkwmp_voice_devices_json"));
    CHECK(api && mic && level && status && stop && abi && devices);
    if (!(api && mic && level && status && stop && abi && devices)) return;
    CHECK(api() == MKWMP_VOICE_TEST_API);
    CHECK(abi() == MKWMP_VOICE_ABI); // the old ABI number is untouched: an older probe still loads this library
    CHECK(level() == 0);
    CHECK(status() == 0);
    CHECK(mic(0, 0, "", "", 100, 100) == 1); // off is always done
    stop();
    CHECK(status() == 0);
    static char json[16384];
    const int n = devices(json, sizeof json); // a machine with no sound server gives the empty lists; never -1
    CHECK(n > 0);
#undef SYM
}

int main(int argc, char **argv) {
    Headless();
    if (argc > 1) Library(argv[1]);
    if (failures) {
        std::printf("voice_devtest: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("voice_devtest: ok\n");
    return 0;
}
