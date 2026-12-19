// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/RateConverter.hpp"
#include "audio/Resampler.hpp"
#include "audio/SynthEngine.hpp"
#include "audio/VoicebankCache.hpp"
#include "audio/Wavtool.hpp"
#include "core/Encoding.hpp"
#include "core/FrqFile.hpp"
#include "core/JapanesePhonemizer.hpp"
#include "core/OtoParser.hpp"
#include "core/PitchCurve.hpp"
#include "core/PrefixMap.hpp"
#include "core/UstParser.hpp"
#include "core/UstWriter.hpp"
#include "core/UtauPitchCodec.hpp"
#include "core/UtauPlugin.hpp"
#include "core/ColorTheme.hpp"
#include "core/Vibrato.hpp"
#include "core/TempFiles.hpp"
#include "core/UstxParser.hpp"
#include "core/WavFile.hpp"
#include "core/Archive.hpp"
#include "core/AutoPitch.hpp"
#include "core/HarmonyGenerator.hpp"

#include <zlib.h>

#include <QFileInfo>
#include <QTemporaryDir>
#include <QTest>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <numeric>
#include <span>
#include <thread>
#include <algorithm>
#include <cmath>
#include <limits>
#include <vector>

namespace {

/// Single-layer waveform analysis helper: renders the project and downmixes the
/// (always stereo) project mix back to mono for sample-accurate assertions.
utau::audio::RenderResult renderMono(const utau::audio::SynthEngine& synth,
                                     const utau::core::Project& proj,
                                     utau::audio::VoicebankCache& cache, int startTick = 0) {
    utau::audio::RenderResult stereo = synth.renderProject(proj, cache, startTick);
    if (stereo.channels != 2) return stereo;
    utau::audio::RenderResult mono;
    mono.sampleRate = stereo.sampleRate;
    mono.channels = 1;
    mono.samples.resize(stereo.samples.size() / 2);
    for (size_t i = 0; i < mono.samples.size(); ++i) {
        mono.samples[i] = 0.5f * (stereo.samples[i * 2] + stereo.samples[i * 2 + 1]);
    }
    return mono;
}

float rmsWindow(const std::vector<float>& samples, size_t startIdx, size_t count) {
    if (startIdx >= samples.size() || count == 0) return 0.0f;
    const size_t endIdx = std::min(samples.size(), startIdx + count);
    double sumSq = 0.0;
    for (size_t i = startIdx; i < endIdx; ++i) {
        const double s = samples[i];
        sumSq += s * s;
    }
    return static_cast<float>(std::sqrt(sumSq / static_cast<double>(endIdx - startIdx)));
}

float minSlidingRms(const std::vector<float>& samples, size_t startIdx, size_t endIdx, size_t winSamples) {
    const size_t clampedEnd = std::min(samples.size(), endIdx);
    if (startIdx >= clampedEnd) return 0.0f;
    const size_t avail = clampedEnd - startIdx;
    const size_t win = std::min(winSamples, avail);
    if (win == 0) return 0.0f;
    float minRms = std::numeric_limits<float>::max();
    const size_t step = std::max<size_t>(1, win / 4);
    for (size_t i = startIdx; i + win <= clampedEnd; i += step) {
        minRms = std::min(minRms, rmsWindow(samples, i, win));
    }
    return (minRms == std::numeric_limits<float>::max()) ? 0.0f : minRms;
}

float maxSampleJumpInWindow(const std::vector<float>& samples, size_t startIdx, size_t endIdx) {
    const size_t clampedEnd = std::min(samples.size(), endIdx);
    if (startIdx + 1 >= clampedEnd) return 0.0f;
    float maxJump = 0.0f;
    for (size_t i = startIdx + 1; i < clampedEnd; ++i) {
        maxJump = std::max(maxJump, std::abs(samples[i] - samples[i - 1]));
    }
    return maxJump;
}

size_t activeEndSample(const std::vector<float>& samples, float threshold = 1e-4f) {
    for (size_t i = samples.size(); i > 0; --i) {
        if (std::abs(samples[i - 1]) > threshold) {
            return i - 1;
        }
    }
    return 0;
}

constexpr size_t msToSamples(double ms, int sr = 44100) {
    return static_cast<size_t>(ms * static_cast<double>(sr) / 1000.0 + 0.5);
}

// Harmonic-rich "voice" (1/h harmonics up to 5 kHz): PSOLA preserves the spectral envelope,
// so it needs harmonics at the target pitch; a pure sine cannot be pitch-shifted that way.
std::vector<float> makeVoice(double f0, double durationSec, float amp, int sr) {
    std::vector<float> out(static_cast<size_t>(durationSec * sr), 0.0f);
    for (int h = 1; h * f0 < 5000.0; ++h)
        for (size_t i = 0; i < out.size(); ++i)
            out[i] += static_cast<float>(std::sin(2.0 * M_PI * h * f0 * i / sr) / h);
    float pk = 0.0f;
    for (float v : out) pk = std::max(pk, std::abs(v));
    for (float& v : out) v *= amp / pk;
    return out;
}

std::vector<float> makeSine(double freqHz, double durationSec, float amp = 0.5f,
                            double phaseRad = 0.0, int sr = 44100) {
    const size_t n = static_cast<size_t>(durationSec * sr + 0.5);
    std::vector<float> out(n);
    constexpr double kTwoPi = 6.28318530717958647692;
    for (size_t i = 0; i < n; ++i) {
        out[i] = amp * static_cast<float>(
            std::sin(kTwoPi * freqHz * static_cast<double>(i) / static_cast<double>(sr) + phaseRad));
    }
    return out;
}

utau::core::Project makeSequenceProject(double tempo, int lengthTicks,
                                        const std::vector<std::pair<std::string, int>>& items) {
    utau::core::Project proj;
    proj.tempo = tempo;
    proj.mode2 = true;
    int tick = 0;
    int id = 1;
    for (const auto& [lyric, midi] : items) {
        utau::core::Note n;
        n.id = id++;
        n.startTick = tick;
        n.lengthTicks = lengthTicks;
        n.noteNum = midi;
        n.lyric = lyric;
        proj.activeTrack().notes.push_back(n);
        tick += lengthTicks;
    }
    return proj;
}

} // namespace

namespace {

// Writes an executable /bin/sh script for the external-tool tests below.
std::string writeScript(const QTemporaryDir& dir, const char* name, const std::string& body) {
    const std::string path = dir.filePath(name).toStdString();
    {
        std::ofstream out(path);
        out << "#!/bin/sh\n" << body;
    }
    std::filesystem::permissions(path, std::filesystem::perms::owner_all);
    return path;
}

// Fails the tool (exit 3) unless the file it was handed sits in a 0700 directory.
constexpr const char* kRequirePrivateDir =
    "d=$(dirname \"$TARGET\"); [ \"$(stat -c %a \"$d\")\" = 700 ] || exit 3\n";

bool privateDirHasPrefix(const std::string& prefix) {
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(utau::core::privateTempDir(), ec)) {
        if (e.path().filename().string().rfind(prefix, 0) == 0) return true;
    }
    return false;
}

} // namespace

namespace {

/// Minimal stored (uncompressed) zip writer for archive tests.
std::string makeZip(const std::vector<std::pair<std::string, std::string>>& files) {
    std::string out, central;
    auto put16 = [](std::string& b, uint16_t v) { b += char(v & 0xFF); b += char(v >> 8); };
    auto put32 = [](std::string& b, uint32_t v) { for (int i = 0; i < 4; ++i) b += char((v >> (8 * i)) & 0xFF); };
    for (const auto& [name, data] : files) {
        const uint32_t crc = crc32(0L, reinterpret_cast<const Bytef*>(data.data()), static_cast<uInt>(data.size()));
        const uint32_t offset = static_cast<uint32_t>(out.size());
        put32(out, 0x04034b50); put16(out, 20); put16(out, 0); put16(out, 0); put16(out, 0); put16(out, 0);
        put32(out, crc); put32(out, uint32_t(data.size())); put32(out, uint32_t(data.size()));
        put16(out, uint16_t(name.size())); put16(out, 0); out += name; out += data;
        put32(central, 0x02014b50); put16(central, 0x031E); put16(central, 20); put16(central, 0); put16(central, 0);
        put16(central, 0); put16(central, 0); put32(central, crc); put32(central, uint32_t(data.size()));
        put32(central, uint32_t(data.size())); put16(central, uint16_t(name.size())); put16(central, 0);
        put16(central, 0); put16(central, 0); put16(central, 0); put32(central, 0100644u << 16); put32(central, offset);
        central += name;
    }
    const uint32_t cdOffset = static_cast<uint32_t>(out.size());
    out += central;
    put32(out, 0x06054b50); put16(out, 0); put16(out, 0); put16(out, uint16_t(files.size()));
    put16(out, uint16_t(files.size())); put32(out, uint32_t(central.size())); put32(out, cdOffset); put16(out, 0);
    return out;
}

} // namespace

class CoreTests : public QObject {
    Q_OBJECT

private slots:
    void testShiftJisConversion() {
        // "あ" in Shift-JIS (0x82, 0xA0) -> UTF-8 "\xE3\x81\x82"
        const std::string sjis = "\x82\xA0";
        const std::string utf8 = utau::core::toUtf8(sjis);
        QCOMPARE(utf8, std::string("\xE3\x81\x82"));
    }

    void testOtoIniParsing() {
        const std::string raw =
            "a.wav=\x82\xA0,10.5,45.0,-120.0,35.0,12.0\n"
            "i.wav=,5,30,-90,20,5\r\n";

        const auto entries = utau::core::parseOtoIni(raw);
        QCOMPARE(entries.size(), size_t(2));

        QCOMPARE(entries[0].wavFile, std::string("a.wav"));
        QCOMPARE(entries[0].alias, std::string("\xE3\x81\x82"));
        QCOMPARE(entries[0].offsetMs, 10.5);
        QCOMPARE(entries[0].consonantMs, 45.0);
        QCOMPARE(entries[0].cutoffMs, -120.0);
        QCOMPARE(entries[0].preutteranceMs, 35.0);
        QCOMPARE(entries[0].overlapMs, 12.0);

        // Empty alias falls back to wav stem
        QCOMPARE(entries[1].wavFile, std::string("i.wav"));
        QCOMPARE(entries[1].alias, std::string("i"));
    }

    void testUstParsingAndWritingRoundTrip() {
        const std::string ust =
            "[#SETTING]\r\n"
            "Tempo=140.00\r\n"
            "ProjectName=TestSong\r\n"
            "Flags=Y0H0\r\n"
            "Mode2=True\r\n"
            "[#0000]\r\n"
            "Length=480\r\n"
            "Lyric=R\r\n"
            "NoteNum=60\r\n"
            "[#0001]\r\n"
            "Length=240\r\n"
            "Lyric=ka\r\n"
            "NoteNum=64\r\n"
            "Intensity=120\r\n"
            "Flags=g-2\r\n"
            "[#TRACKEND]\r\n";

        const auto proj = utau::core::parseUst(ust);
        QCOMPARE(proj.tempo, 140.0);
        QCOMPARE(proj.name, std::string("TestSong"));
        QCOMPARE(proj.globalFlags, std::string("Y0H0"));
        QCOMPARE(proj.mode2, true);
        QCOMPARE(proj.activeTrack().notes.size(), size_t(1));
        QCOMPARE(proj.activeTrack().notes[0].startTick, 480);
        QCOMPARE(proj.activeTrack().notes[0].lengthTicks, 240);
        QCOMPARE(proj.activeTrack().notes[0].lyric, std::string("ka"));
        QCOMPARE(proj.activeTrack().notes[0].noteNum, 64);
        QCOMPARE(proj.activeTrack().notes[0].intensity, 120);
        QCOMPARE(proj.activeTrack().notes[0].flags, std::string("g-2"));

        const std::string serialized = utau::core::serializeUst(proj);
        const auto roundTrip = utau::core::parseUst(serialized);
        QCOMPARE(roundTrip.tempo, proj.tempo);
        QCOMPARE(roundTrip.name, proj.name);
        QCOMPARE(roundTrip.activeTrack().notes.size(), size_t(1));
        QCOMPARE(roundTrip.activeTrack().notes[0].startTick, 480);
        QCOMPARE(roundTrip.activeTrack().notes[0].lengthTicks, 240);
        QCOMPARE(roundTrip.activeTrack().notes[0].lyric, std::string("ka"));
        QCOMPARE(roundTrip.activeTrack().notes[0].noteNum, 64);
    }

    void testWavRoundTrip() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::string wavPath = (dir.path() + "/tone.wav").toStdString();

        std::vector<float> samples(4410, 0.0f);
        for (size_t i = 0; i < samples.size(); ++i) {
            samples[i] = 0.5f * std::sin(2.0f * 3.1415926f * 440.0f * static_cast<float>(i) / 44100.0f);
        }

        QVERIFY(utau::core::saveWavFile16(wavPath, 44100, samples));

        utau::core::WavData loaded;
        QVERIFY(utau::core::loadWavFile(wavPath, loaded));
        QCOMPARE(loaded.sampleRate, 44100);
        QCOMPARE(loaded.samples.size(), samples.size());
        for (size_t i = 0; i < samples.size(); ++i) {
            QVERIFY(std::abs(loaded.samples[i] - samples[i]) < 0.001f);
        }
    }

    void testSynthEngineFallbackAndOtoPsola() {
        utau::core::Project proj;
        proj.tempo = 120.0;
        utau::core::Note n1;
        n1.id = 1;
        n1.startTick = 0;
        n1.lengthTicks = 240;
        n1.noteNum = 60;
        n1.lyric = "a";
        proj.activeTrack().notes.push_back(n1);

        utau::audio::VoicebankCache cache;
        utau::audio::SynthEngine synth;
        const auto res = renderMono(synth, proj, cache);
        QCOMPARE(res.sampleRate, 44100);
        QVERIFY(res.samples.size() > 10000);

        float peak = 0.0f;
        for (float s : res.samples) {
            QVERIFY(s >= -1.0f && s <= 1.0f);
            peak = std::max(peak, std::abs(s));
        }
        QVERIFY(peak > 0.01f);

        // Now test PSOLA with a synthetic 220 Hz voice sample
        utau::core::WavData wav;
        wav.sampleRate = 44100;
        wav.samples = makeVoice(220.0, 0.5, 0.4f, 44100);
        utau::core::OtoEntry oto;
        oto.wavFile = "a.wav";
        oto.alias = "a";
        oto.offsetMs = 20.0;
        oto.consonantMs = 40.0;
        oto.cutoffMs = -300.0;
        oto.preutteranceMs = 20.0;
        oto.overlapMs = 10.0;

        const auto psolaRes = synth.renderOtoPreview(oto, wav, 69, 400.0);
        QVERIFY(psolaRes.samples.size() > 8000);
        float psolaPeak = 0.0f;
        for (float s : psolaRes.samples) {
            QVERIFY(s >= -1.0f && s <= 1.0f);
            psolaPeak = std::max(psolaPeak, std::abs(s));
        }
        QVERIFY(psolaPeak > 0.01f);
    }

    void testClassicEnginesFollowPitchAndLength() {
        // A steady 220 Hz voice-like source at several rates; every engine must land on the note asked.
        const auto voice = [](int rate) {
            auto wav = std::make_shared<utau::core::WavData>();
            wav->sampleRate = rate;
            wav->samples.resize(static_cast<size_t>(rate * 1.2));
            for (size_t i = 0; i < wav->samples.size(); ++i) {
                const double t = static_cast<double>(i) / rate;
                double v = 0.0;
                for (int h = 1; h <= 20; ++h) v += std::sin(2.0 * M_PI * 220.0 * h * t) / h;
                wav->samples[i] = static_cast<float>(0.25 * v);
            }
            return wav;
        };
        const auto pitchOf = [](const std::vector<float>& y, size_t from, int rate) {
            const size_t n = 4096;
            double best = -1.0;
            int bestLag = 0;
            for (int lag = rate / 800; lag < rate / 100; ++lag) {
                double ab = 0.0, aa = 0.0, bb = 0.0;
                for (size_t i = from; i < from + n; ++i) {
                    ab += y[i] * y[i + lag];
                    aa += y[i] * y[i];
                    bb += y[i + lag] * y[i + lag];
                }
                const double r = ab / std::sqrt(aa * bb + 1e-30);
                if (r > best + 0.01) { best = r; bestLag = lag; }
            }
            return static_cast<double>(rate) / bestLag;
        };

        const utau::audio::W4uResampler w4u;
        const utau::audio::MacresResampler macres;
        for (const utau::audio::IResampler* engine : std::initializer_list<const utau::audio::IResampler*>{&w4u, &macres}) {
            for (int rate : {22050, 44100, 48000, 96000}) {
                utau::audio::ResampleRequest req;
                req.wav = voice(rate);
                req.oto.offsetMs = 100.0;
                req.oto.consonantMs = 80.0;
                req.oto.cutoffMs = -700.0;
                req.targetNoteNum = 60;
                req.durationMs = 900.0;
                req.pitchCurveCents.assign(181, 0);
                for (size_t i = 90; i < req.pitchCurveCents.size(); ++i) req.pitchCurveCents[i] = 1200;
                const auto y = engine->resample(req);
                const QByteArray what = QByteArray::fromStdString(engine->name() + " @ " + std::to_string(rate));
                QVERIFY2(y.size() == 39690, what);
                QVERIFY2(std::all_of(y.begin(), y.end(), [](float v) { return std::isfinite(v); }), what);
                QVERIFY2(std::abs(pitchOf(y, 8000, 44100) - 261.6) < 4.0, what);
                QVERIFY2(std::abs(pitchOf(y, 28000, 44100) - 523.3) < 8.0, what);
                // Sung to the end: no hole where the last pulses would be.
                double tail = 0.0, middle = 0.0;
                for (size_t i = 0; i < 400; ++i) {
                    tail += std::abs(y[y.size() - 1 - i]);
                    middle += std::abs(y[28000 + i]);
                }
                QVERIFY2(tail > middle * 0.4, what);
            }
        }
    }

    void testClassicEnginesFlagsAndOddInput() {
        auto wav = std::make_shared<utau::core::WavData>();
        std::string error;
        QVERIFY(utau::core::loadWavFile("/home/saturno/utau-rt/cantores/demo_vb/a.wav", *wav, &error));
        utau::audio::ResampleRequest base;
        base.wav = wav;
        base.oto.consonantMs = 50.0;
        base.durationMs = 400.0;
        const utau::audio::W4uResampler w4u;
        const utau::audio::MacresResampler macres;

        const auto differs = [&](const utau::audio::IResampler& engine, const std::string& flags) {
            auto req = base;
            const auto plain = engine.resample(req);
            req.flags = flags;
            return engine.resample(req) != plain;
        };
        for (const char* flags : {"g20", "g-20", "t5", "P20"}) QVERIFY2(differs(w4u, flags), flags);
        for (const char* flags : {"g20", "g-20", "t5", "B90", "O50", "W300", "W-1"}) QVERIFY2(differs(macres, flags), flags);
        base.durationMs = 2000.0; // longer than the vowel: looped by default, stretched with e
        QVERIFY(differs(macres, "e"));
        base.durationMs = 400.0;
        QVERIFY(!differs(macres, "MB90")); // a Moresampler flag, not B

        // Silence, clicks of audio, impossible oto values and very short notes must not break anything.
        for (const utau::audio::IResampler* engine : std::initializer_list<const utau::audio::IResampler*>{&w4u, &macres}) {
            for (size_t length : {size_t(0), size_t(64), size_t(500), size_t(3000), size_t(44100)}) {
                for (float level : {0.0f, 0.3f}) {
                    auto req = base;
                    auto odd = std::make_shared<utau::core::WavData>();
                    odd->samples.assign(length, level);
                    req.wav = odd;
                    for (double cutoff : {-1.0, 0.0, 99999.0}) {
                        req.oto.cutoffMs = cutoff;
                        req.oto.offsetMs = cutoff == 0.0 ? 5000.0 : 0.0;
                        for (double duration : {1.0, 12.0, 700.0}) {
                            req.durationMs = duration;
                            const auto y = engine->resample(req);
                            QVERIFY(std::all_of(y.begin(), y.end(), [](float v) { return std::isfinite(v); }));
                        }
                    }
                }
            }
        }
    }

    void testClassicEnginesAreThreadSafe() {
        const std::string dir = "/home/saturno/utau-rt/cantores/demo_vb/";
        std::vector<utau::audio::ResampleRequest> requests;
        for (const char* file : {"a.wav", "e.wav"}) {
            auto wav = std::make_shared<utau::core::WavData>();
            std::string error;
            QVERIFY(utau::core::loadWavFile(dir + file, *wav, &error));
            for (int note : {57, 62, 67}) {
                utau::audio::ResampleRequest req;
                req.wav = wav;
                req.targetNoteNum = note;
                req.durationMs = 350.0;
                req.flags = "B80";
                requests.push_back(req);
            }
        }
        const auto check = [&](auto makeEngine) {
            const auto alone = makeEngine();
            std::vector<std::vector<float>> expected;
            for (const auto& req : requests) expected.push_back(alone->resample(req));
            const auto shared = makeEngine(); // nothing analyzed yet
            std::vector<std::vector<float>> got(requests.size());
            std::vector<std::thread> threads;
            for (size_t i = 0; i < requests.size(); ++i) {
                threads.emplace_back([&, i] { got[i] = shared->resample(requests[i]); });
            }
            for (auto& t : threads) t.join();
            return got == expected;
        };
        QVERIFY(check([] { return std::make_unique<utau::audio::W4uResampler>(); }));
        QVERIFY(check([] { return std::make_unique<utau::audio::MacresResampler>(); }));
    }

    void testRateConversionKeepsHighsWithoutAliasing() {
        const auto tone = [](double hz, int rate) {
            std::vector<float> x(static_cast<size_t>(rate));
            for (size_t i = 0; i < x.size(); ++i) x[i] = static_cast<float>(0.5 * std::sin(2.0 * M_PI * hz * i / rate));
            return x;
        };
        const auto rms = [](const std::vector<float>& x) {
            double sum = 0.0;
            for (size_t i = x.size() / 4; i < x.size() * 3 / 4; ++i) sum += x[i] * x[i];
            return std::sqrt(sum / (x.size() / 2.0));
        };
        const auto high = utau::audio::convertRate(std::span<const float>(tone(15000.0, 48000)), 48000, 44100);
        QCOMPARE(high.size(), size_t(44100));
        QVERIFY(std::abs(rms(high) - 0.35355) < 0.004);
        // Time-aligned with an ideal conversion, not just the right level.
        const auto ideal = tone(15000.0, 44100);
        double worst = 0.0;
        for (size_t i = 10000; i < 30000; ++i) worst = std::max(worst, double(std::abs(high[i] - ideal[i])));
        QVERIFY(worst < 0.005);
        // 30 kHz does not exist at 44.1 kHz: it has to vanish instead of folding down to 14.1 kHz.
        const auto gone = utau::audio::convertRate(std::span<const float>(tone(30000.0, 96000)), 96000, 44100);
        QVERIFY(rms(gone) < 0.0005);
    }

    void testStretchLimitDelegatesToTainah() {
        // A real recorded vowel (demo voicebank) asked to fill 1.5 s is a ~2.7x stretch, well past a
        // 1.2x ceiling. A synthetic sine is not used: Tainah cannot analyse it, so both paths would
        // fall back to PSOLA and the comparison would prove nothing.
        utau::core::WavData wav;
        std::string wavErr;
        QVERIFY(utau::core::loadWavFile("/home/saturno/utau-rt/cantores/demo_vb/a.wav", wav, &wavErr));
        utau::core::OtoEntry oto;
        oto.wavFile = "a.wav";
        oto.alias = "a";
        oto.offsetMs = 15.0;
        oto.consonantMs = 45.0;
        oto.cutoffMs = -480.0;
        oto.preutteranceMs = 20.0;
        oto.overlapMs = 10.0;

        utau::audio::ResampleRequest req;
        req.wav = std::make_shared<utau::core::WavData>(wav);
        req.frq = std::make_shared<utau::core::FrqData>(utau::core::generateFrq(wav));
        req.oto = oto;
        req.targetNoteNum = 69;
        req.durationMs = 1500.0;
        req.outSampleRate = 44100;

        utau::audio::TainahResampler tainah;
        const std::vector<float> reference = tainah.resample(req);
        QVERIFY(reference.size() > 10000);

        utau::audio::BuiltinResampler psola;
        req.maxStretch = 1.2;
        const std::vector<float> limited = psola.resample(req);
        // One whole-vector comparison: a QCOMPARE per sample is too slow for ~66k samples.
        QVERIFY(limited == reference);

        // Without a ceiling the PSOLA path is used, so the output differs from Tainah.
        req.maxStretch = 0.0;
        const std::vector<float> unlimited = psola.resample(req);
        QVERIFY(unlimited != reference);
    }

    void testMinCrossfadeKnobChangesOverlap() {
        // The automatic crossfade between adjacent notes must follow the minimum-crossfade setting.
        const std::string viictorDir = "/home/saturno/utau-rt/cantores/VIICTOR -basic- STUDIO";
        utau::core::Voicebank vb;
        utau::audio::VoicebankCache cache;
        QVERIFY(cache.loadDirectory(viictorDir, vb));

        utau::core::Project proj;
        proj.tempo = 120.0;
        utau::core::Note a;
        a.id = 1; a.startTick = 0; a.lengthTicks = 960; a.noteNum = 60; a.lyric = "- あ";
        utau::core::Note b;
        b.id = 2; b.startTick = 960; b.lengthTicks = 960; b.noteNum = 62; b.lyric = "- い";
        proj.activeTrack().notes = {a, b};

        auto crossfadeFor = [&](double minMs) {
            utau::audio::SynthEngine synth;
            synth.setMinCrossfadeMs(minMs);
            const auto timings = synth.computeNoteTimings(proj, proj.activeTrack().notes, cache);
            if (timings.size() != 2) return -1.0;
            return timings[1].crossfadeInSec;
        };
        const double low = crossfadeFor(5.0);
        const double high = crossfadeFor(90.0);
        QVERIFY(low >= 0.0 && high >= 0.0);
        QVERIFY2(high > low + 1e-6,
                 qPrintable(QString("crossfade low %1 s, high %2 s").arg(low).arg(high)));
    }

    void testVibratoVolumeLinkFollowsOpenUtau() {
        // OpenUtau: volLink 100% gives gain 1.2..0.2 over the vibrato; 0% leaves volume unchanged.
        utau::core::Note n;
        n.vibratoLengthPct = 100.0;
        n.vibratoPeriodMs = 200.0;
        n.vibratoDepthCents = 40.0;
        n.vbrFadeInPct = 0.0;
        n.vbrFadeOutPct = 0.0;
        const double dur = 1.0;
        double lo = 9.0, hi = -9.0;
        for (int i = 1; i < 1000; ++i) {
            const double g = utau::core::evaluateVibrato(n, i * 0.001, dur).gain;
            lo = std::min(lo, g);
            hi = std::max(hi, g);
        }
        n.vibratoVolLinkPct = 100.0;
        lo = 9.0; hi = -9.0;
        for (int i = 1; i < 1000; ++i) {
            const double g = utau::core::evaluateVibrato(n, i * 0.001, dur).gain;
            lo = std::min(lo, g);
            hi = std::max(hi, g);
        }
        QVERIFY2(lo > 0.19 && lo < 0.25, qPrintable(QString("min gain %1").arg(lo)));
        QVERIFY2(hi > 1.15 && hi < 1.21, qPrintable(QString("max gain %1").arg(hi)));

        // Outside the vibrato span (before the note's tail) nothing changes.
        n.vibratoLengthPct = 20.0;
        const auto before = utau::core::evaluateVibrato(n, 0.1, dur);
        QCOMPARE(before.pitchCents, 0.0);
        QCOMPARE(before.gain, 1.0);

        // Volume link 0 keeps the volume untouched even with pitch vibrato on.
        n.vibratoVolLinkPct = 0.0;
        n.vibratoLengthPct = 100.0;
        for (int i = 1; i < 100; ++i) {
            QCOMPARE(utau::core::evaluateVibrato(n, i * 0.01, dur).gain, 1.0);
        }
    }

    void testUstxImportMapsNotesAndVibrato() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::string path = dir.filePath("sample.ustx").toStdString();
        {
            std::ofstream out(path);
            out << "name: Sample\n"
                   "tempos:\n- position: 0\n  bpm: 150\n"
                   // Key spelling as OpenUtau writes it (snake_case, flow-style vibrato).
                   "tracks:\n- track_name: Lead\n- track_name: Harmony\n"
                   "voice_parts:\n"
                   "- name: P\n  track_no: 1\n  position: 960\n  notes:\n"
                   "  - position: 0\n    duration: 480\n    tone: 62\n    lyric: ka\n"
                   "    pitch:\n      data:\n      - {x: -25, y: 0, shape: io}\n      - {x: 25, y: 0, shape: io}\n"
                   "    vibrato: {length: 50, period: 175, depth: 30, in: 10, out: 20, shift: 5, drift: -10, vol_link: 40}\n"
                   "    tuning: 0\n"
                   "  - position: 480\n    duration: 480\n    tone: 64\n    lyric: a\n"
                   "    pitch:\n      data:\n      - {x: -25, y: -50, shape: io}\n      - {x: 25, y: 0, shape: io}\n";
        }
        utau::core::UstxImportResult result;
        std::string error;
        QVERIFY2(utau::core::loadUstxFile(path, result, error), error.c_str());
        QCOMPARE(result.project.name, std::string("Sample"));
        QCOMPARE(result.project.tempo, 150.0);
        QCOMPARE(result.project.tracks.size(), size_t(2));
        QCOMPARE(result.project.tracks[1].name, std::string("Harmony"));
        QVERIFY(result.project.tracks[0].notes.empty());
        const auto& notes = result.project.tracks[1].notes; // track_no: 1
        QCOMPARE(notes.size(), size_t(2));
        // Part position is added to each note position.
        QCOMPARE(notes[0].startTick, 960);
        QCOMPARE(notes[1].startTick, 1440);
        QCOMPARE(notes[0].noteNum, 62);
        QCOMPARE(notes[0].lyric, std::string("ka"));
        QCOMPARE(notes[0].vibratoLengthPct, 50.0);
        QCOMPARE(notes[0].vibratoPeriodMs, 175.0);
        QCOMPARE(notes[0].vibratoDepthCents, 30.0);
        QCOMPARE(notes[0].vbrFadeInPct, 10.0);
        QCOMPARE(notes[0].vbrFadeOutPct, 20.0);
        QCOMPARE(notes[0].vbrPhasePct, 5.0);
        QCOMPARE(notes[0].vbrPitchOffsetPct, -10.0);
        QCOMPARE(notes[0].vibratoVolLinkPct, 40.0);
        // Pitch points become Mode2 points: PBS = first point, then widths and 10-cent offsets.
        QCOMPARE(notes[0].pbsTimeMs, -25.0);
        QCOMPARE(notes[0].pbsPitchSemis, 0.0); // first note: nothing to snap to
        QCOMPARE(notes[0].pitchPoints.size(), size_t(1));
        QCOMPARE(notes[0].pitchPoints[0].widthMs, 50.0);
        QCOMPARE(notes[0].pitchPoints[0].pitchOffsetSemis, 0.0);
        QVERIFY(notes[0].pitchPoints[0].curveType == utau::core::PitchCurveType::S);
        // snap_first recomputes the stored -50: it starts from the previous note (62 - 64 = -2).
        QCOMPARE(notes[1].pbsPitchSemis, -2.0);
        // Pitch is imported, so it is not listed as lost.
        for (const auto& w : result.warnings) QVERIFY(w.find("Pitch") == std::string::npos);

        const std::string bad = dir.filePath("bad.ustx").toStdString();
        {
            std::ofstream out(bad);
            out << "this: is: not: [valid yaml";
        }
        utau::core::UstxImportResult badResult;
        QVERIFY(!utau::core::loadUstxFile(bad, badResult, error));
        QVERIFY(!error.empty());
    }

    void testVibratoVolumeLinkChangesRenderedAudio() {
        // Same note, same voice: only the volume link differs. The envelope must ripple with it.
        const std::string vbDir = "/home/saturno/utau-rt/cantores/demo_vb";
        utau::core::Voicebank vb;
        utau::audio::VoicebankCache cache;
        QVERIFY(cache.loadDirectory(vbDir, vb));

        auto renderWith = [&](double volLink) {
            utau::core::Project proj;
            proj.tempo = 120.0;
            utau::core::Note n;
            n.id = 1; n.startTick = 0; n.lengthTicks = 1920; n.noteNum = 64; n.lyric = "a";
            n.vibratoLengthPct = 100.0;
            n.vibratoPeriodMs = 200.0;
            n.vibratoDepthCents = 40.0;
            n.vbrFadeInPct = 0.0;
            n.vbrFadeOutPct = 0.0;
            n.vibratoVolLinkPct = volLink;
            proj.activeTrack().notes = {n};
            utau::audio::SynthEngine synth;
            return renderMono(synth, proj, cache);
        };
        // Envelope ripple: spread of the peak over 50 ms windows, relative to the mean.
        auto ripple = [](const utau::audio::RenderResult& r) {
            const size_t win = static_cast<size_t>(r.sampleRate / 20);
            std::vector<double> peaks;
            for (size_t i = win * 4; i + win < r.samples.size() - win * 4; i += win) {
                float p = 0.0f;
                for (size_t k = i; k < i + win; ++k) p = std::max(p, std::abs(r.samples[k]));
                peaks.push_back(p);
            }
            if (peaks.size() < 4) return 0.0;
            const double mean = std::accumulate(peaks.begin(), peaks.end(), 0.0) / double(peaks.size());
            double var = 0.0;
            for (double p : peaks) var += (p - mean) * (p - mean);
            return std::sqrt(var / double(peaks.size())) / std::max(1e-9, mean);
        };
        const double flat = ripple(renderWith(0.0));
        const double linked = ripple(renderWith(100.0));
        QVERIFY2(linked > flat + 0.05,
                 qPrintable(QString("ripple flat %1 linked %2").arg(flat).arg(linked)));
    }

    void testPrivateTempFilesAreOwnerOnly() {
        // Files exchanged with resamplers, wavtools and plugins must not be predictable or
        // reachable by other users: one 0700 directory per process, unique names inside it.
        const auto dir = utau::core::privateTempDir();
        QVERIFY(!dir.empty());
        QVERIFY(std::filesystem::is_directory(dir));
        const auto perms = std::filesystem::status(dir).permissions();
        QVERIFY((perms & std::filesystem::perms::all) == std::filesystem::perms::owner_all);
        QVERIFY(utau::core::privateTempDir() == dir); // stable for the process

        const auto a = utau::core::uniqueTempPath("resamp_", ".wav");
        const auto b = utau::core::uniqueTempPath("resamp_", ".wav");
        QVERIFY(a != b);
        QVERIFY(a.parent_path() == dir);
        QVERIFY(a.extension() == ".wav");
    }

    void testExternalResamplerUsesPrivateTempFile() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // UTAU resampler CLI: <in.wav> <out.wav> ...; this one just copies its input.
        const std::string script = writeScript(dir, "resampler.sh",
            std::string("TARGET=\"$2\"\n") + kRequirePrivateDir + "cp \"$1\" \"$2\"\n");
        const std::string wav = "/home/saturno/utau-rt/cantores/demo_vb/a.wav";
        utau::core::WavData ref;
        QVERIFY(utau::core::loadWavFile(wav, ref));

        utau::audio::ResampleRequest req;
        req.wavPath = wav;
        req.targetNoteNum = 60;
        req.durationMs = 500.0;
        req.tempo = 120.0;
        const auto out = utau::audio::ExternalResampler(script).resample(req);
        QCOMPARE(out.size(), ref.samples.size()); // the tool ran and its output was read back
        QVERIFY(!privateDirHasPrefix("resamp_")); // and its scratch file was removed
    }

    void testExternalWavtoolUsesPrivateTempFiles() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::string marker = dir.filePath("ran").toStdString();
        // UTAU wavtool CLI: <out.wav> <in.wav> ...; this one passes the input through.
        const std::string script = writeScript(dir, "wavtool.sh",
            std::string("TARGET=\"$1\"\n") + kRequirePrivateDir +
            "TARGET=\"$2\"\n" + kRequirePrivateDir + "cp \"$2\" \"$1\" && touch \"" + marker + "\"\n");

        utau::audio::WavtoolSegment seg;
        seg.audio.resize(4410);
        for (size_t i = 0; i < seg.audio.size(); ++i) seg.audio[i] = 0.5f * std::sin(0.06f * float(i));
        seg.durationSec = 0.1;
        std::vector<float> mix;
        size_t prevEnd = 0;
        utau::audio::ExternalWavtool(script).appendSegment(mix, prevEnd, 44100, seg);
        QVERIFY(std::filesystem::exists(marker));
        QVERIFY(!mix.empty());
        QVERIFY(!privateDirHasPrefix("wt_"));
    }

    void testPluginRunsOnPrivateExchangeFile() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        // The plugin edits the exchange .ust in place, as UTAU plugins do.
        const std::string script = writeScript(dir, "plugin.sh",
            std::string("TARGET=\"$1\"\n") + kRequirePrivateDir + "sed -i 's/^Lyric=a/Lyric=ka/' \"$1\"\n");

        utau::core::Project proj;
        utau::core::Note n;
        n.id = 1; n.startTick = 0; n.lengthTicks = 480; n.noteNum = 60; n.lyric = "a";
        std::vector<utau::core::Note> notes{n};
        const std::vector<size_t> targets{0};
        const auto exchange = utau::core::uniqueTempPath("plugin_", ".ust");
        QVERIFY(!exchange.empty());
        std::string err;
        QVERIFY2(utau::core::writePluginTempUst(exchange.string(), proj, notes, targets, "", dir.path().toStdString(),
                                                "1.2", &err), err.c_str());
        utau::core::UtauPluginInfo plugin;
        plugin.name = "test";
        plugin.execute = script;
        plugin.pluginDir = dir.path().toStdString();
        QVERIFY2(utau::core::executeUtauPlugin(plugin, exchange.string(), &err), err.c_str());
        QVERIFY2(utau::core::applyPluginTempUst(exchange.string(), notes, targets, &err), err.c_str());
        QCOMPARE(notes[0].lyric, std::string("ka"));
        std::error_code ec;
        std::filesystem::remove(exchange, ec);
    }

    void testColorThemeReadsUtauFormats() {
        using namespace utau::core;
        // VB literals are blue-green-red: &HFFC000 is UTAU's light blue note color.
        QCOMPARE(*parseVbColor("&HFFC000"), 0x00C0FFu);
        QCOMPARE(formatVbColor(0x00C0FF), std::string("&HFFC000"));
        QCOMPARE(*parseVbColor("&hff"), 0xFF0000u); // short literal: just red
        QVERIFY(!parseVbColor("FFC000").has_value());
        QVERIFY(!parseVbColor("&HXYZ").has_value());

        // A UTAU Colours theme list (CRLF, one section per theme).
        const std::string list = "[My Theme]\r\nCOLOR_NOTE_NOR=&H0000FF\r\nCOLOR_BACK=&H000000\r\n"
                                 "TransformTitle=Hello\r\nUNKNOWN=1\r\n[Empty]\r\n";
        const auto themes = parseColorThemeList(list);
        QCOMPARE(themes.size(), size_t(1)); // a section without colors is skipped
        QCOMPARE(themes[0].name, std::string("My Theme"));
        QCOMPARE(themes[0].color("COLOR_NOTE_NOR"), 0xFF0000u);
        QCOMPARE(themes[0].color("COLOR_PIANO2"), 0x404040u); // missing keys use UTAU's standard
        QCOMPARE(themes[0].transformTitle, std::string("Hello"));
        // Round trip through our writer.
        const auto again = parseColorThemeList(writeColorThemeList(themes));
        QCOMPARE(again.size(), size_t(1));
        QCOMPARE(again[0].color("COLOR_NOTE_NOR"), 0xFF0000u);
        QCOMPARE(again[0].transformTitle, std::string("Hello"));

        // Applying to setting.ini replaces COLOR_ keys, keeps the rest, appends what is missing.
        const std::string ini = "Tool1Path=./wavtool.exe\r\nCOLOR_NOTE_NOR=&HFFC000\r\nMode2PBS=-40\r\n";
        const std::string out = applyColorThemeToSettingIni(ini, themes[0]);
        QVERIFY(out.find("Tool1Path=./wavtool.exe\r\n") == 0);
        QVERIFY(out.find("COLOR_NOTE_NOR=&H0000FF\r\n") != std::string::npos);
        QVERIFY(out.find("Mode2PBS=-40\r\n") != std::string::npos);
        QVERIFY(out.find("COLOR_PIANO1=&HFFFFFF") != std::string::npos);
        QVERIFY(out.find("TransformTitle=Hello") != std::string::npos);
        QCOMPARE(colorThemeFromSettingIni(out, "x").color("COLOR_NOTE_NOR"), 0xFF0000u);

        // Built-ins: UTAU-RT first (default), a dark one with the dark interface on.
        const auto builtins = builtinColorThemes();
        QCOMPARE(builtins.front().name, std::string("UTAU-RT"));
        QVERIFY(std::any_of(builtins.begin(), builtins.end(), [](const ColorTheme& t) { return t.darkInterface; }));
    }

    void testVibratoCentsOnProjectTimeline() {
        // Shared by the synth and the piano roll: timeline seconds in, vibrato cents out.
        utau::core::Note n;
        n.startTick = 480;   // one beat = 0.5 s at 120 BPM
        n.lengthTicks = 480; // 0.5 s
        n.vibratoLengthPct = 100.0;
        n.vibratoPeriodMs = 100.0;
        n.vibratoDepthCents = 50.0;
        n.vbrFadeInPct = 0.0;
        n.vbrFadeOutPct = 0.0;
        // A quarter period into the vibrato the sine peaks at full depth.
        QVERIFY(std::abs(utau::core::vibratoCentsAtTime(n, 0.5 + 0.025, 120.0) - 50.0) < 1e-6);
        QVERIFY(std::abs(utau::core::vibratoCentsAtTime(n, 0.5 + 0.075, 120.0) + 50.0) < 1e-6);
        // Before the note there is no vibrato.
        QCOMPARE(utau::core::vibratoCentsAtTime(n, 0.4, 120.0), 0.0);
        // A note-level tempo override moves the note on the timeline.
        n.tempoOverride = 60.0; // now starts at 1.0 s
        QCOMPARE(utau::core::vibratoCentsAtTime(n, 0.5 + 0.025, 60.0), 0.0);
        QVERIFY(std::abs(utau::core::vibratoCentsAtTime(n, 1.0 + 0.025, 60.0) - 50.0) < 1e-6);
    }

    void testEngineKnobsAreClamped() {
        utau::audio::SynthEngine synth;
        synth.setMaxPsolaStretch(-1.0);
        QCOMPARE(synth.maxPsolaStretch(), 0.0);
        synth.setMaxPsolaStretch(2.0);
        QCOMPARE(synth.maxPsolaStretch(), 2.0);
        synth.setMinCrossfadeMs(1.0);
        QCOMPARE(synth.minCrossfadeMs(), 5.0);
        synth.setMinCrossfadeMs(45.0);
        QCOMPARE(synth.minCrossfadeMs(), 45.0);
    }

    void testFrqRejectsOverflowingFrameCount() {
        // 0x0FFFFFFF frames * 16 bytes wraps int32 to a small value; the loader must still reject it.
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::string path = dir.filePath("hostile.frq").toStdString();
        std::vector<char> bytes(40, 0);
        std::memcpy(bytes.data(), "FREQ0003", 8);
        const int32_t sampling = 5;
        const int32_t frames = 0x0FFFFFFF;
        std::memcpy(bytes.data() + 8, &sampling, sizeof(sampling));
        std::memcpy(bytes.data() + 36, &frames, sizeof(frames));
        {
            std::ofstream out(path, std::ios::binary);
            out.write(bytes.data(), static_cast<std::streamsize>(bytes.size()));
        }
        utau::core::FrqData data;
        QVERIFY(!utau::core::loadFrqFile(path, data));
        QVERIFY(data.f0.empty());
    }

    void testVoicebankWavPathsStayInsideFolder() {
        // The file exists one level above the voicebank root: an oto.ini must not be able to reach it.
        const std::string vbDir = "/home/saturno/utau-rt/cantores/demo_vb";
        const std::string outside = "../VIICTOR -basic- STUDIO/Voices/a_a_i_a_u.wav";
        utau::core::Voicebank vb;
        utau::audio::VoicebankCache cache;
        QVERIFY(cache.loadDirectory(vbDir, vb));
        QVERIFY(cache.getWav(outside) == nullptr);
        QVERIFY(cache.getWav("/home/saturno/utau-rt/cantores/VIICTOR_LEXUS/F4/oto.ini") == nullptr);
        QVERIFY(cache.getWav("a.wav") != nullptr); // normal voicebank files still load
    }

    void testPitchCurveFlagsAndOtoSave() {
        const auto flags = utau::core::parseFlags("g-10B25", "BRE60");
        QCOMPARE(flags.gender, -10.0);
        QCOMPARE(flags.breathiness, 60.0);

        // Numeric flag get/set round-trip
        std::string f = "g-10B25";
        f = utau::core::setFlagValue(f, 'T', 45);
        QCOMPARE(utau::core::getFlagValue(f, 'T'), 45.0);
        QCOMPARE(utau::core::getFlagValue(f, 'g'), -10.0);
        f = utau::core::setFlagValue(f, 'g', 0);
        QCOMPARE(utau::core::getFlagValue(f, 'g', 0.0), 0.0);

        utau::core::Note n1;
        n1.id = 1;
        n1.startTick = 0;
        n1.lengthTicks = 480;
        n1.noteNum = 60;
        utau::core::Note n2;
        n2.id = 2;
        n2.startTick = 480;
        n2.lengthTicks = 480;
        n2.noteNum = 72;
        n2.portamentoMs = 100.0;
        n2.vibratoLengthPct = 50.0;

        const std::vector<utau::core::Note> notes{n1, n2};
        // At exact boundary (0.5s at 120 BPM), Mode2 portamento is halfway between 60 and 72 (~66)
        const double midPitch = utau::core::evaluatePitchAtTime(notes, 1, 0.5, 120.0, true);
        QVERIFY(midPitch > 64.0 && midPitch < 68.0);

        // Round-trip oto.ini serialization
        std::vector<utau::core::OtoEntry> entries{
            {"ka.wav", "ka", 12.5, 45.0, -110.0, 30.0, 10.0}
        };
        const std::string serialized = utau::core::serializeOtoIni(entries);
        const auto reparsed = utau::core::parseOtoIni(serialized);
        QCOMPARE(reparsed.size(), size_t(1));
        QCOMPARE(reparsed[0].alias, std::string("ka"));
        QCOMPARE(reparsed[0].offsetMs, 12.5);
        QCOMPARE(reparsed[0].cutoffMs, -110.0);
    }

    void testFullUstMode2EnvelopeAndPrefixMap() {
        const std::string ust =
            "[#SETTING]\r\n"
            "Tempo=120.00\r\n"
            "Mode2=True\r\n"
            "[#0000]\r\n"
            "Length=480\r\n"
            "Lyric=a\r\n"
            "NoteNum=60\r\n"
            "STP=12.5\r\n"
            "PBS=-30;-100\r\n"
            "PBW=60,40\r\n"
            "PBY=20,0\r\n"
            "PBM=s,r\n"
            "VBR=50,160,40,20,20,0,0,0\r\n"
            "Envelope=0,10,30,0,100,90,0,%,0,15,100\r\n"
            "PBStart=0\r\n"
            "PitchBend=0,50,100\r\n"
            "[#TRACKEND]\r\n";

        const auto proj = utau::core::parseUst(ust);
        QCOMPARE(proj.activeTrack().notes.size(), size_t(1));
        const auto& n = proj.activeTrack().notes[0];
        QCOMPARE(n.stpMs, 12.5);
        QCOMPARE(n.pbsTimeMs, -30.0);
        QCOMPARE(n.pbsPitchSemis, -10.0);
        QCOMPARE(n.pitchPoints.size(), size_t(2));
        QCOMPARE(n.pitchPoints[0].widthMs, 60.0);
        QCOMPARE(n.pitchPoints[0].pitchOffsetSemis, 2.0);
        QVERIFY(n.pitchPoints[0].curveType == utau::core::PitchCurveType::Linear);
        QVERIFY(n.pitchPoints[1].curveType == utau::core::PitchCurveType::R);
        QCOMPARE(n.vibratoLengthPct, 50.0);
        QCOMPARE(n.envelope.p2, 10.0);
        QCOMPARE(n.envelope.v3, 90.0);
        QCOMPARE(n.pitchBend.size(), size_t(3));

        // Round-trip
        const auto reparsed = utau::core::parseUst(utau::core::serializeUst(proj));
        QCOMPARE(reparsed.activeTrack().notes.size(), size_t(1));
        QCOMPARE(reparsed.activeTrack().notes[0].pitchPoints.size(), size_t(2));
        QCOMPARE(reparsed.activeTrack().notes[0].stpMs, 12.5);

        // Envelope evaluation
        QVERIFY(utau::core::evaluateEnvelopeAtTime(n.envelope, 0.010, 0.5) > 0.9);

        // PrefixMap
        utau::core::PrefixMap pm;
        pm.parse("C4\t\t_C4\nA#3\tpre_\t_A#3\n");
        QCOMPARE(utau::core::PrefixMap::noteNameToMidi("C4"), 60);
        QCOMPARE(utau::core::PrefixMap::noteNameToMidi("A#3"), 58);
        QCOMPARE(pm.apply("ka", 60), std::string("ka_C4"));
        QCOMPARE(pm.apply("ka", 58), std::string("pre_ka_A#3"));
        QCOMPARE(pm.apply("ka", 61), std::string("ka"));
    }

    void testFrqCodecAndVcvResolution() {
        // 1. FrqFile generation & round-trip on 220 Hz sine wave
        utau::core::WavData wav;
        wav.sampleRate = 44100;
        wav.samples.resize(8820);
        for (size_t i = 0; i < wav.samples.size(); ++i) {
            wav.samples[i] = 0.5f * std::sin(2.0f * 3.1415926f * 220.0f * static_cast<float>(i) / 44100.0f);
        }
        const auto frq = utau::core::generateFrq(wav);
        QVERIFY(frq.averageF0 > 210.0 && frq.averageF0 < 230.0);

        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const std::string frqPath = (dir.path() + "/a_wav.frq").toStdString();
        QVERIFY(utau::core::saveFrqFile(frqPath, frq));
        utau::core::FrqData loadedFrq;
        QVERIFY(utau::core::loadFrqFile(frqPath, loadedFrq));
        QCOMPARE(loadedFrq.f0.size(), frq.f0.size());
        QVERIFY(std::abs(loadedFrq.averageF0 - frq.averageF0) < 0.01);

        // 2. UtauPitchCodec Base64 + #count# RLE round-trip
        const std::vector<int> cents = {0, 0, 0, 120, -250, -250, 50};
        const std::string encoded = utau::core::encodeUtauPitchBend(cents);
        QVERIFY(encoded.find("#3#") != std::string::npos);
        const auto decoded = utau::core::decodeUtauPitchBend(encoded);
        QCOMPARE(decoded, cents);
        QCOMPARE(utau::core::midiToUtauNoteName(60), std::string("C4"));
        QCOMPARE(utau::core::midiToUtauNoteName(58), std::string("A#3"));

        // 3. VCV / phrase-start alias resolution in VoicebankCache
        utau::core::Voicebank vb;
        vb.entries = {
            {"_a.wav", "- a", 10, 30, -100, 20, 5},
            {"a_ka.wav", "a ka", 15, 45, -120, 35, 15},
            {"ka.wav", "ka", 10, 40, -100, 25, 10}
        };
        utau::audio::VoicebankCache cache;
        cache.setVoicebank(vb);

        const auto* startHit = cache.findOto("a", 60, "");
        QVERIFY(startHit != nullptr);
        QCOMPARE(startHit->alias, std::string("- a"));

        const auto* vcvHit = cache.findOto("ka", 60, "a");
        QVERIFY(vcvHit != nullptr);
        QCOMPARE(vcvHit->alias, std::string("a ka"));

        // 4. BuiltinWavtool crossfade & envelope stitching
        utau::audio::BuiltinWavtool wt;
        std::vector<float> mix(4410, 0.0f);
        size_t prevEnd = 0;
        utau::audio::WavtoolSegment s1;
        s1.audio.assign(2205, 0.5f);
        s1.startSample = 0;
        s1.durationSec = 0.05;
        s1.overlapSec = 0.01;
        wt.appendSegment(mix, prevEnd, 44100, s1);
        QCOMPARE(prevEnd, size_t(2205));

        utau::audio::WavtoolSegment s2;
        s2.audio.assign(2205, -0.5f);
        s2.startSample = 1764; // overlaps by 441 samples (10ms)
        s2.durationSec = 0.05;
        s2.overlapSec = 0.01;
        wt.appendSegment(mix, prevEnd, 44100, s2);
        QVERIFY(prevEnd >= 3700 && prevEnd <= 3969);
    }

    void testDemoVoicebankEndToEnd() {
        const std::string vbDir = "/home/saturno/utau-rt/cantores/demo_vb";
        const std::string ustPath = "/home/saturno/utau-rt/cantores/demo_song.ust";
        QVERIFY(QFileInfo::exists(QString::fromStdString(vbDir + "/oto.ini")));
        QVERIFY(QFileInfo::exists(QString::fromStdString(ustPath)));

        utau::core::Voicebank vb;
        utau::audio::VoicebankCache cache;
        QVERIFY(cache.loadDirectory(vbDir, vb));
        QCOMPARE(vb.name, std::string("UTAU-RT Demo CV"));
        QCOMPARE(vb.entries.size(), size_t(10));

        const auto proj = utau::core::loadUstFile(ustPath);
        QCOMPARE(proj.activeTrack().notes.size(), size_t(5));

        utau::audio::SynthEngine synth;
        const auto rendered = renderMono(synth, proj, cache);
        QCOMPARE(rendered.sampleRate, 44100);
        QVERIFY(rendered.samples.size() > 44100 * 2);

        float peak = 0.0f;
        for (float s : rendered.samples) {
            QVERIFY(s >= -1.0f && s <= 1.0f);
            peak = std::max(peak, std::abs(s));
        }
        QVERIFY(peak > 0.05f);

        // Also verify VIICTOR -basic- STUDIO (UTF-16LE character.txt + Voices/oto.ini + .frq)
        const std::string viictorDir = "/home/saturno/utau-rt/cantores/VIICTOR -basic- STUDIO";
        if (QFileInfo::exists(QString::fromStdString(viictorDir + "/character.txt"))) {
            utau::core::Voicebank vvb;
            utau::audio::VoicebankCache vcache;
            QVERIFY(vcache.loadDirectory(viictorDir, vvb));
            QCOMPARE(vvb.name, std::string("VIICTOR -basic- STUDIO"));
            QCOMPARE(vvb.author, std::string("Veltos-P"));
            QCOMPARE(vvb.imagePath, std::string("image.bmp"));
            QVERIFY(vvb.entries.size() > 50);

            utau::core::Project vproj;
            vproj.tempo = 120.0;
            utau::core::Note vn;
            vn.id = 1;
            vn.startTick = 0;
            vn.lengthTicks = 480;
            vn.noteNum = 60;
            vn.lyric = "a \xE3\x81\x82"; // "a あ"
            vproj.activeTrack().notes.push_back(vn);

            const auto vres = renderMono(synth, vproj, vcache);
            QVERIFY(vres.samples.size() > 20000);
            float vpeak = 0.0f;
            for (float s : vres.samples) {
                QVERIFY(s >= -1.0f && s <= 1.0f);
                vpeak = std::max(vpeak, std::abs(s));
            }
            QVERIFY(vpeak > 0.01f);

            // Verify render cache returns identical samples on second render
            const auto vresCached = renderMono(synth, vproj, vcache);
            QCOMPARE(vresCached.samples, vres.samples);

            // Verify Harvest F0 mode also renders cleanly
            synth.setF0Method(1);
            synth.clearCache();
            const auto vresHarvest = renderMono(synth, vproj, vcache);
            QCOMPARE(vresHarvest.samples.size(), vres.samples.size());
        }

        // Verify UTF-16LE BOM decoding
        const std::string utf16le("\xFF\xFE" "n\0a\0m\0e\0=\0V\0I\0I\0", 18);
        QCOMPARE(utau::core::toUtf8(utf16le), std::string("name=VII"));
    }

    void testJapaneseRomajiPhonemizerAndCrossfade() {
        QCOMPARE(utau::core::romajiToHiragana("ka"), std::string("\xE3\x81\x8B"));   // か
        QCOMPARE(utau::core::romajiToHiragana("shi"), std::string("\xE3\x81\x97"));  // し
        QCOMPARE(utau::core::romajiToHiragana("tsu"), std::string("\xE3\x81\xA4"));  // つ
        QCOMPARE(utau::core::romajiToHiragana("kya"), std::string("\xE3\x81\x8D\xE3\x82\x83")); // きゃ

        // Romaji input resolving against a Hiragana VCV voicebank
        utau::core::Voicebank vb;
        vb.entries = {
            {"a.wav", "- \xE3\x81\x82", 10, 40, -100, 20, 10},                 // "- あ"
            {"ka.wav", "a \xE3\x81\x8B", 10, 40, -100, 20, 10},                // "a か"
            {"shi.wav", "a \xE3\x81\x97", 10, 40, -100, 20, 10}                // "a し"
        };
        utau::audio::VoicebankCache cache;
        cache.setVoicebank(vb);

        const auto* h1 = cache.findOto("a", 60, "");
        QVERIFY(h1 != nullptr);
        QCOMPARE(h1->alias, std::string("- \xE3\x81\x82"));

        const auto* h2 = cache.findOto("ka", 60, "a");
        QVERIFY(h2 != nullptr);
        QCOMPARE(h2->alias, std::string("a \xE3\x81\x8B"));

        const auto* h3 = cache.findOto("shi", 60, "ka");
        QVERIFY(h3 != nullptr);
        QCOMPARE(h3->alias, std::string("a \xE3\x81\x97"));

        // Verify phase-aligned crossfade continuity between two identical 220 Hz sine segments
        std::vector<float> sine(2205);
        for (size_t i = 0; i < sine.size(); ++i) {
            sine[i] = 0.5f * std::sin(2.0f * 3.1415926f * 220.0f * static_cast<float>(i) / 44100.0f);
        }
        utau::audio::BuiltinWavtool wt;
        std::vector<float> mix;
        size_t prevEnd = 0;
        utau::audio::WavtoolSegment s1{sine, 0, 0.05, 0.015, 0.0, 220.0, utau::core::Envelope{}};
        utau::audio::WavtoolSegment s2{sine, 1543, 0.05, 0.015, 0.0, 220.0, utau::core::Envelope{}};
        wt.appendSegment(mix, prevEnd, 44100, s1);
        wt.appendSegment(mix, prevEnd, 44100, s2);
        QVERIFY(mix.size() > 3000);
        // Check no sudden sample-to-sample jump/click at the crossfade region
        float maxStep = 0.0f;
        for (size_t i = 1543; i < 2200; ++i) {
            maxStep = std::max(maxStep, std::abs(mix[i] - mix[i - 1]));
        }
        QVERIFY(maxStep < 0.05f);
    }

    void testMultitrackLayersRendering() {
        utau::core::Project proj;
        proj.tempo = 120.0;

        utau::core::Track lead;
        lead.id = 1;
        lead.name = "Lead";
        lead.notes.push_back({1, 0, 480, 60, "a", 100, 0, 100, {}});

        utau::core::Track harmony;
        harmony.id = 2;
        harmony.name = "Harmony";
        harmony.notes.push_back({2, 0, 480, 64, "a", 100, 0, 100, {}});

        proj.tracks = {lead, harmony};

        utau::audio::VoicebankCache cache;
        utau::audio::SynthEngine synth;

        const auto both = synth.renderProject(proj, cache);
        QVERIFY(both.samples.size() > 20000);

        // Solo lead only -> must differ from both
        proj.tracks[0].solo = true;
        const auto soloLead = synth.renderProject(proj, cache);
        QCOMPARE(soloLead.channels, 2);
        QCOMPARE(soloLead.samples.size(), both.samples.size());
        QVERIFY(soloLead.samples != both.samples);

        // Hard left pan on solo lead -> right channel must be silent, left non-silent
        proj.tracks[0].pan = -1.0;
        proj.tracks[0].volume = 1.2;
        const auto panLeft = synth.renderProject(proj, cache);
        double maxL = 0.0, maxR = 0.0;
        for (size_t i = 0; i + 1 < panLeft.samples.size(); i += 2) {
            maxL = std::max(maxL, static_cast<double>(std::abs(panLeft.samples[i])));
            maxR = std::max(maxR, static_cast<double>(std::abs(panLeft.samples[i + 1])));
        }
        QVERIFY(maxL > 0.05);
        QVERIFY(maxR < 1e-6);

        // Mute all -> empty/silent
        proj.tracks[0].solo = false;
        proj.tracks[0].muted = true;
        proj.tracks[1].muted = true;
        const auto mutedRes = synth.renderProject(proj, cache);
        QVERIFY(mutedRes.samples.empty());
    }

    void testWavtoolPhaseAlignmentAndEnergyPreservation() {
        constexpr int kSr = 44100;
        constexpr double kTwoPi = 6.28318530717958647692;
        utau::audio::BuiltinWavtool wt;

        // 1. Phase-shift sweep (0, 90, 180, 270 deg) on 220 Hz sine wave
        for (int deg : {0, 90, 180, 270}) {
            const double phase = static_cast<double>(deg) / 360.0 * kTwoPi;
            std::vector<float> mix;
            size_t prevEnd = 0;

            utau::audio::WavtoolSegment s1;
            s1.audio = makeSine(220.0, 0.100, 0.5f, 0.0, kSr);
            s1.startSample = 0;
            s1.durationSec = 0.100;
            s1.overlapSec = 0.0;
            s1.targetF0Hz = 220.0;
            s1.fadeOutTail = false;

            utau::audio::WavtoolSegment s2;
            s2.audio = makeSine(220.0, 0.100, 0.5f, phase, kSr);
            s2.startSample = msToSamples(50.0, kSr);
            s2.durationSec = 0.100;
            s2.overlapSec = 0.020;
            s2.targetF0Hz = 220.0;
            s2.fadeOutTail = true;

            wt.appendSegment(mix, prevEnd, kSr, s1);
            wt.appendSegment(mix, prevEnd, kSr, s2);

            const float preRms = rmsWindow(mix, msToSamples(35.0, kSr), msToSamples(10.0, kSr));
            const size_t xfadeStart = msToSamples(50.0, kSr);
            const size_t xfadeEnd = msToSamples(70.0, kSr);
            const float maxJump = maxSampleJumpInWindow(mix, xfadeStart - 10, prevEnd);
            const float minRms = minSlidingRms(mix, xfadeStart, xfadeEnd, msToSamples(10.0, kSr));

            QVERIFY2(maxJump < 0.03f, qPrintable(QString("deg=%1 maxJump=%2").arg(deg).arg(maxJump)));
            QVERIFY2(minRms >= 0.85f * preRms,
                     qPrintable(QString("deg=%1 minRms=%2 preRms=%3").arg(deg).arg(minRms).arg(preRms)));
        }

        // 2. Uncorrelated crossfade energy (220 Hz + 330 Hz)
        {
            std::vector<float> mix;
            size_t prevEnd = 0;
            utau::audio::WavtoolSegment s1;
            s1.audio = makeSine(220.0, 0.100, 0.5f, 0.0, kSr);
            s1.startSample = 0;
            s1.durationSec = 0.100;
            s1.overlapSec = 0.0;
            s1.targetF0Hz = 220.0;
            s1.fadeOutTail = false;

            utau::audio::WavtoolSegment s2;
            s2.audio = makeSine(330.0, 0.100, 0.5f, 0.0, kSr);
            s2.startSample = msToSamples(50.0, kSr);
            s2.durationSec = 0.100;
            s2.overlapSec = 0.025;
            s2.targetF0Hz = 330.0;
            s2.fadeOutTail = true;

            wt.appendSegment(mix, prevEnd, kSr, s1);
            wt.appendSegment(mix, prevEnd, kSr, s2);

            const float preRms = rmsWindow(mix, msToSamples(35.0, kSr), msToSamples(10.0, kSr));
            const float postRms = rmsWindow(mix, msToSamples(85.0, kSr), msToSamples(10.0, kSr));
            const float minXfadeRms = minSlidingRms(mix, msToSamples(50.0, kSr),
                                                    msToSamples(75.0, kSr), msToSamples(10.0, kSr));
            QVERIFY(minXfadeRms >= 0.80f * std::min(preRms, postRms));
        }

        // 3. Un-trimmed previous segment overwrite (no double-addition or jump at 65ms)
        {
            std::vector<float> mix;
            size_t prevEnd = 0;
            utau::audio::WavtoolSegment s1;
            s1.audio = makeSine(220.0, 0.100, 0.5f, 0.0, kSr);
            s1.startSample = 0;
            s1.durationSec = 0.100;
            s1.overlapSec = 0.0;
            s1.targetF0Hz = 220.0;
            s1.fadeOutTail = true;

            utau::audio::WavtoolSegment s2;
            s2.audio = makeSine(220.0, 0.100, 0.5f, 0.0, kSr);
            s2.startSample = msToSamples(50.0, kSr);
            s2.durationSec = 0.100;
            s2.overlapSec = 0.015;
            s2.targetF0Hz = 220.0;
            s2.fadeOutTail = true;

            wt.appendSegment(mix, prevEnd, kSr, s1);
            wt.appendSegment(mix, prevEnd, kSr, s2);

            const size_t wStart = msToSamples(45.0, kSr);
            const size_t wEnd = msToSamples(85.0, kSr);
            QVERIFY(maxSampleJumpInWindow(mix, wStart, wEnd) < 0.03f);
            float peak = 0.0f;
            for (size_t i = wStart; i < wEnd; ++i) {
                peak = std::max(peak, std::abs(mix[i]));
            }
            QVERIFY(peak <= 0.60f);
        }

        // 4. targetSamples and fadeOutTail contract even with headSkip > 0
        {
            std::vector<float> mix;
            size_t prevEnd = 0;
            utau::audio::WavtoolSegment s1;
            s1.audio = makeSine(220.0, 0.100, 0.5f, 0.0, kSr);
            s1.startSample = 0;
            s1.durationSec = 0.100;
            s1.overlapSec = 0.0;
            s1.targetF0Hz = 220.0;
            s1.fadeOutTail = false;

            const size_t targetLen = msToSamples(50.0, kSr);
            utau::audio::WavtoolSegment s2;
            s2.audio = makeSine(220.0, 0.100, 0.5f, kTwoPi * 0.25, kSr);
            s2.startSample = msToSamples(50.0, kSr);
            s2.durationSec = 0.050;
            s2.overlapSec = 0.020;
            s2.targetF0Hz = 220.0;
            s2.targetSamples = targetLen;
            s2.fadeOutTail = true;

            wt.appendSegment(mix, prevEnd, kSr, s1);
            wt.appendSegment(mix, prevEnd, kSr, s2);

            QCOMPARE(prevEnd, s2.startSample + targetLen);
            QVERIFY(std::abs(mix[prevEnd - 1]) < 0.02f);

            // fadeOutTail = false leaves end unfaded on a cosine wave ending at peak
            std::vector<float> rawMix;
            size_t rawEnd = 0;
            utau::audio::WavtoolSegment rawSeg;
            rawSeg.audio = makeSine(220.0, 0.050, 0.5f, kTwoPi * 0.25, kSr);
            rawSeg.startSample = 0;
            rawSeg.durationSec = 0.050;
            rawSeg.overlapSec = 0.0;
            rawSeg.fadeOutTail = false;
            wt.appendSegment(rawMix, rawEnd, kSr, rawSeg);
            QVERIFY(std::abs(rawMix[rawEnd - 1]) > 0.30f);
        }
    }

    void testDemoVbTransitionsAndNoTruncation() {
        const std::string vbDir = "/home/saturno/utau-rt/cantores/demo_vb";
        const std::string ustPath = "/home/saturno/utau-rt/cantores/demo_song.ust";
        QVERIFY(QFileInfo::exists(QString::fromStdString(vbDir + "/oto.ini")));
        QVERIFY(QFileInfo::exists(QString::fromStdString(ustPath)));

        utau::core::Voicebank vb;
        utau::audio::VoicebankCache cache;
        QVERIFY(cache.loadDirectory(vbDir, vb));
        utau::audio::SynthEngine synth;

        // Case A: demo_song.ust (ka -> ki -> ku -> ke -> ko)
        {
            const auto proj = utau::core::loadUstFile(ustPath);
            const auto res = renderMono(synth, proj, cache);
            QCOMPARE(res.sampleRate, 44100);

            const size_t endIdx = activeEndSample(res.samples);
            QVERIFY(endIdx >= msToSamples(2950.0));
            QVERIFY(std::abs(res.samples[endIdx]) < 0.02f);

            for (double centerMs : {470.0, 970.0, 1470.0, 1970.0}) {
                // Crossfade window + exact crossfade-end boundary (avoiding +1ms..+10ms /k/ burst inside ki/ku/ke/ko)
                const size_t wStart = msToSamples(centerMs - 10.0);
                const size_t wEnd = msToSamples(centerMs + 0.5);
                const float jump = maxSampleJumpInWindow(res.samples, wStart, wEnd);
                QVERIFY2(jump < 0.12f,
                         qPrintable(QString("demo_song center=%1ms jump=%2").arg(centerMs).arg(jump)));

                // Verify no double-addition energy spike in [xfadeEnd, nominalEnd]
                const size_t preStart = msToSamples(centerMs - 55.0);
                const size_t postStart = msToSamples(centerMs + 40.0);
                const float preRms = rmsWindow(res.samples, preStart, msToSamples(30.0));
                const float postRms = rmsWindow(res.samples, postStart, msToSamples(30.0));
                const float tailRms = rmsWindow(res.samples, msToSamples(centerMs), msToSamples(30.0));
                QVERIFY2(tailRms <= 1.35f * std::max(preRms, postRms),
                         qPrintable(QString("demo_song center=%1ms tailRms=%2 pre=%3 post=%4")
                                        .arg(centerMs).arg(tailRms).arg(preRms).arg(postRms)));
            }
        }

        // Case B: Sustained vowel transition a -> i -> u -> e -> o + pitch jump C4 -> G4 -> C4
        {
            const auto proj = makeSequenceProject(120.0, 480, {
                {"a", 60}, {"i", 67}, {"u", 60}, {"e", 67}, {"o", 60}
            });
            const auto res = renderMono(synth, proj, cache);
            QVERIFY(activeEndSample(res.samples) >= msToSamples(2450.0));

            for (int k = 1; k <= 4; ++k) {
                const double xfadeStartMs = k * 500.0 - 20.0;
                const double nominalEndMs = k * 500.0;
                const float jump = maxSampleJumpInWindow(
                    res.samples, msToSamples(xfadeStartMs - 5.0), msToSamples(nominalEndMs + 5.0));
                QVERIFY2(jump < 0.12f, qPrintable(QString("vowel k=%1 jump=%2").arg(k).arg(jump)));

                const float preRms = rmsWindow(res.samples, msToSamples(xfadeStartMs - 30.0), msToSamples(25.0));
                const float postRms = rmsWindow(res.samples, msToSamples(nominalEndMs + 10.0), msToSamples(25.0));
                const float minXfadeRms = minSlidingRms(
                    res.samples, msToSamples(xfadeStartMs), msToSamples(xfadeStartMs + 10.0), msToSamples(5.0));
                QVERIFY2(minXfadeRms >= 0.40f * std::min(preRms, postRms),
                         qPrintable(QString("vowel k=%1 minXfade=%2 pre=%3 post=%4")
                                        .arg(k).arg(minXfadeRms).arg(preRms).arg(postRms)));
            }
        }

        // Case C: overlap > preutterance truncation check (pre=10ms, ovl=45ms)
        {
            auto proj = makeSequenceProject(120.0, 480, {{"a", 60}, {"i", 60}});
            proj.activeTrack().notes[1].preUtteranceOverrideMs = 10.0;
            proj.activeTrack().notes[1].voiceOverlapOverrideMs = 45.0;

            const auto res = renderMono(synth, proj, cache);
            QVERIFY(activeEndSample(res.samples) >= msToSamples(980.0));
            // Note 1 must sustain past 500ms through the full 45ms crossfade (535ms)
            QVERIFY(rmsWindow(res.samples, msToSamples(500.0), msToSamples(35.0)) > 0.02f);
            QVERIFY(rmsWindow(res.samples, msToSamples(850.0), msToSamples(100.0)) > 0.02f);
            const float jump = maxSampleJumpInWindow(res.samples, msToSamples(490.0), msToSamples(545.0));
            QVERIFY2(jump < 0.10f, qPrintable(QString("ovl>pre jump=%1").arg(jump)));
        }
    }

    void testViictorVcvAndConsonantTransitions() {
        const std::string viictorDir = "/home/saturno/utau-rt/cantores/VIICTOR -basic- STUDIO";
        QVERIFY(QFileInfo::exists(QString::fromStdString(viictorDir + "/character.txt")));

        utau::core::Voicebank vb;
        utau::audio::VoicebankCache cache;
        QVERIFY(cache.loadDirectory(viictorDir, vb));
        utau::audio::SynthEngine synth;

        // Case A: teste.ust (- あ -> a い -> i あ -> a う -> u ん)
        {
            const std::string testePath = "/home/saturno/utau-rt/teste.ust";
            QVERIFY(QFileInfo::exists(QString::fromStdString(testePath)));
            const auto proj = utau::core::loadUstFile(testePath);
            const auto res = renderMono(synth, proj, cache);

            QVERIFY(activeEndSample(res.samples) >= msToSamples(2450.0));
            struct Win { double xStartMs; double xEndMs; };
            const std::vector<Win> windows = {
                {250.0, 369.0}, {750.0, 870.0}, {1250.0, 1366.0}, {1870.0, 1941.0}
            };
            for (size_t idx = 0; idx < windows.size(); ++idx) {
                const auto& w = windows[idx];
                const float jump = maxSampleJumpInWindow(
                    res.samples, msToSamples(w.xStartMs - 10.0), msToSamples(w.xEndMs + 10.0));
                QVERIFY2(jump < 0.15f,
                         qPrintable(QString("teste.ust win=%1 jump=%2").arg(idx).arg(jump)));

                const float preRms = rmsWindow(res.samples, msToSamples(w.xStartMs - 40.0), msToSamples(30.0));
                const float postRms = rmsWindow(res.samples, msToSamples(w.xEndMs + 20.0), msToSamples(30.0));
                const float minXfadeRms = minSlidingRms(
                    res.samples, msToSamples(w.xStartMs), msToSamples(w.xEndMs), msToSamples(15.0));
                QVERIFY2(minXfadeRms >= 0.35f * std::min(preRms, postRms),
                         qPrintable(QString("teste.ust win=%1 minXfade=%2 pre=%3 post=%4")
                                        .arg(idx).arg(minXfadeRms).arg(preRms).arg(postRms)));
            }
        }

        // Case B: project.ust (mixed VCV + CV: R, - あ, a い, i あ, e, o)
        {
            const std::string projPath = "/home/saturno/utau-rt/project.ust";
            QVERIFY(QFileInfo::exists(QString::fromStdString(projPath)));
            const auto proj = utau::core::loadUstFile(projPath);
            const auto res = renderMono(synth, proj, cache);

            QVERIFY(activeEndSample(res.samples) >= msToSamples(2950.0));
            for (const auto& [sMs, eMs] : std::vector<std::pair<double, double>>{
                     {745.0, 765.0}, {859.0, 879.0}, {1240.0, 1380.0}, {1750.0, 2010.0}, {2250.0, 2510.0}}) {
                const float jump = maxSampleJumpInWindow(res.samples, msToSamples(sMs), msToSamples(eMs));
                QVERIFY2(jump < 0.15f,
                         qPrintable(QString("project.ust [%1,%2] jump=%3").arg(sMs).arg(eMs).arg(jump)));
            }
        }

        // Case C: Short-note VCV triggering stpExtraMs (240 ticks = 250ms per note)
        {
            const auto proj = makeSequenceProject(120.0, 240, {
                {"- あ", 60}, {"a い", 62}, {"i あ", 64}, {"a う", 65}
            });
            const auto res = renderMono(synth, proj, cache);
            QVERIFY(activeEndSample(res.samples) >= msToSamples(950.0));

            for (int k = 0; k < 4; ++k) {
                const float noteRms = rmsWindow(res.samples, msToSamples(k * 250.0 + 40.0), msToSamples(150.0));
                QVERIFY2(noteRms > 0.02f, qPrintable(QString("short VCV note=%1 rms=%2").arg(k).arg(noteRms)));
            }
            for (const auto& [sMs, eMs] : std::vector<std::pair<double, double>>{
                     {120.0, 130.0}, {179.0, 190.0},
                     {370.0, 380.0}, {429.0, 441.0},
                     {620.0, 630.0}, {677.0, 688.0}}) {
                const float jump = maxSampleJumpInWindow(res.samples, msToSamples(sMs), msToSamples(eMs));
                QVERIFY2(jump < 0.15f,
                         qPrintable(QString("short VCV [%1,%2] jump=%3").arg(sMs).arg(eMs).arg(jump)));
            }
        }

        // Case D: Plosive zero-overlap & negative-overlap CV transitions
        for (const auto& seq : std::vector<std::vector<std::pair<std::string, int>>>{
                 {{"a", 60}, {"pa", 62}, {"pe", 64}, {"pi", 65}},
                 {{"a", 60}, {"ra", 62}, {"re", 64}, {"ri", 65}}}) {
            const auto proj = makeSequenceProject(120.0, 480, seq);
            const auto res = renderMono(synth, proj, cache);
            QVERIFY(activeEndSample(res.samples) >= msToSamples(1950.0));
            for (int k = 0; k < 4; ++k) {
                const float noteRms = rmsWindow(res.samples, msToSamples(k * 500.0 + 50.0), msToSamples(300.0));
                QVERIFY2(noteRms > 0.02f,
                         qPrintable(QString("CV seq=%1 note=%2 rms=%3")
                                        .arg(QString::fromStdString(seq[1].first)).arg(k).arg(noteRms)));
            }
            for (int k = 1; k < 4; ++k) {
                const double boundaryMs = k * 500.0;
                const float jump = maxSampleJumpInWindow(
                    res.samples, msToSamples(boundaryMs - 150.0), msToSamples(boundaryMs + 40.0));
                QVERIFY2(jump < 0.15f,
                         qPrintable(QString("CV seq=%1 boundary=%2 jump=%3")
                                        .arg(QString::fromStdString(seq[1].first)).arg(k).arg(jump)));
            }
        }
    }

    void testPsolaShiftsPitchButKeepsFormants() {
        // Voice-like source: 150 Hz glottal pulses through a single 900 Hz formant resonator.
        const int sr = 44100;
        auto src = std::make_shared<utau::core::WavData>();
        src->sampleRate = sr;
        src->samples.assign(static_cast<size_t>(0.6 * sr), 0.0f);
        {
            const double fc = 900.0, bw = 120.0;
            const double r = std::exp(-M_PI * bw / sr), th = 2.0 * M_PI * fc / sr;
            const double a1 = 2.0 * r * std::cos(th), a2 = -r * r;
            double y1 = 0.0, y2 = 0.0;
            const int period = sr / 150;
            for (size_t i = 0; i < src->samples.size(); ++i) {
                const double e = (i % period == 0) ? 1.0 : 0.0;
                const double y = e + a1 * y1 + a2 * y2;
                y2 = y1; y1 = y;
                src->samples[i] = static_cast<float>(y);
            }
            float pk = 0.0f;
            for (float v : src->samples) pk = std::max(pk, std::abs(v));
            for (float& v : src->samples) v *= 0.5f / pk;
        }
        auto frq = std::make_shared<utau::core::FrqData>(utau::core::generateFrq(*src));

        utau::core::OtoEntry oto;
        oto.wavFile = "a.wav"; oto.alias = "a";
        oto.offsetMs = 20.0; oto.consonantMs = 40.0; oto.cutoffMs = -500.0;

        // Amplitude of a frequency in [from, to) samples (Goertzel).
        auto amplitudeAt = [&](const std::vector<float>& x, double hz, size_t from, size_t to) {
            const double w = 2.0 * M_PI * hz / sr, c = 2.0 * std::cos(w);
            double s1 = 0.0, s2 = 0.0;
            for (size_t i = from; i < to; ++i) {
                const double hann = 0.5 - 0.5 * std::cos(2.0 * M_PI * (i - from) / (to - from));
                const double s0 = x[i] * hann + c * s1 - s2; s2 = s1; s1 = s0;
            }
            return std::sqrt(std::max(0.0, s1 * s1 + s2 * s2 - c * s1 * s2));
        };

        utau::audio::BuiltinResampler psola;
        // MIDI 62 (~294 Hz, +1 oct) and MIDI 38 (~73 Hz, -1 oct) from ~150 Hz.
        for (int note : {62, 38}) {
            utau::audio::ResampleRequest req;
            req.wav = src; req.frq = frq; req.oto = oto;
            req.targetNoteNum = note; req.durationMs = 450.0; req.outSampleRate = sr;
            const auto out = psola.resample(req);
            QCOMPARE(out.size(), size_t(std::llround(0.45 * sr)));
            const size_t a = static_cast<size_t>(0.10 * sr), b = static_cast<size_t>(0.40 * sr);
            const double f0 = 440.0 * std::pow(2.0, (note - 69) / 12.0);

            // Pitch: autocorrelation period of the output must match the target note.
            double bestR = -1.0; int bestLag = 0;
            std::vector<double> rs(sr / 50 + 1, 0.0);
            for (int lag = sr / 600; lag <= sr / 50; ++lag) {
                double num = 0.0, e0 = 0.0, e1 = 0.0;
                for (size_t i = a; i + lag < b; ++i) { num += out[i] * out[i + lag]; e0 += out[i] * out[i]; e1 += out[i + lag] * out[i + lag]; }
                rs[lag] = num / std::sqrt(std::max(1e-12, e0 * e1));
                if (rs[lag] > bestR) { bestR = rs[lag]; bestLag = lag; }
            }
            for (int lag = sr / 600; lag <= sr / 50; ++lag)   // first lag near the maximum avoids sub-octave picks
                if (rs[lag] > 0.9 * bestR && lag > 1 && rs[lag] >= rs[lag - 1] && rs[lag] >= rs[lag + 1]) { bestLag = lag; break; }
            const double measured = double(sr) / bestLag;
            QVERIFY2(std::abs(measured / f0 - 1.0) < 0.03,
                     qPrintable(QString("note %1: expected %2 Hz, measured %3 Hz").arg(note).arg(f0).arg(measured)));

            // Formant: the strongest harmonic must stay near 900 Hz (not move to 1800 or 450 Hz).
            double bestHz = 0.0, bestAmp = -1.0;
            for (int h = 1; h * f0 < 3000.0; ++h) {
                const double amp = amplitudeAt(out, h * f0, a, b);
                if (amp > bestAmp) { bestAmp = amp; bestHz = h * f0; }
            }
            QVERIFY2(std::abs(bestHz - 900.0) < 260.0,
                     qPrintable(QString("note %1: formant peak moved to %2 Hz").arg(note).arg(bestHz)));
        }
    }

    void testPortamentoAndPitchBendAreContinuous() {
        // Automatic portamento: the pitch glides from the previous note, centred on the note start,
        // with no step at the edges of its window (the old version jumped there).
        std::vector<utau::core::Note> notes(2);
        notes[0].id = 1; notes[0].startTick = 0; notes[0].lengthTicks = 480; notes[0].noteNum = 60;
        notes[1].id = 2; notes[1].startTick = 480; notes[1].lengthTicks = 480; notes[1].noteNum = 72;
        notes[1].portamentoMs = 100.0;
        const double secPerMs = 0.001;
        const double noteStartSec = 0.5; // 480 ticks at 120 BPM
        auto pitchAtMs = [&](double ms) {
            return utau::core::evaluatePitchAtTime(notes, 1, noteStartSec + ms * secPerMs, 120.0, true);
        };
        QVERIFY(std::abs(pitchAtMs(-80.0) - 60.0) < 1e-6); // before the window: previous pitch
        QVERIFY(std::abs(pitchAtMs(80.0) - 72.0) < 1e-6);  // after the window: this note's pitch
        QVERIFY(std::abs(pitchAtMs(0.0) - 66.0) < 0.05);   // centre of the glide
        double prev = pitchAtMs(-200.0);
        for (double ms = -199.0; ms <= 200.0; ms += 1.0) {
            const double cur = pitchAtMs(ms);
            QVERIFY(std::abs(cur - prev) < 0.2); // no step anywhere along the curve
            prev = cur;
        }
        double minMs = 0.0, maxMs = 0.0;
        utau::core::pitchCurveExtentMs(notes, 1, 120.0, true, minMs, maxMs);
        QCOMPARE(minMs, -50.0);
        QVERIFY(maxMs >= 500.0 - 1e-6 && maxMs <= 500.0 + 1e-6);

        // Mode1 pitch bend: its extent covers samples that start before the note.
        notes[1].pitchBend = {0.0, 100.0, 200.0};
        notes[1].pbStartMs = -30.0;
        utau::core::pitchCurveExtentMs(notes, 1, 120.0, false, minMs, maxMs);
        QCOMPARE(minMs, -30.0);
        QVERIFY(maxMs >= 500.0 - 1e-6);

        // Mode2 off: no automatic portamento, pitch stays on the note.
        notes[1].pitchBend.clear();
        QVERIFY(std::abs(utau::core::evaluatePitchAtTime(notes, 1, noteStartSec - 0.01, 120.0, false) - 72.0) < 1e-6);
    }

    void testContinuationNotesSustainPreviousPhoneme() {
        // "+" / "-" continue the previous phoneme: no preutterance and no new attack.
        const std::string viictorDir = "/home/saturno/utau-rt/cantores/VIICTOR -basic- STUDIO";
        utau::core::Voicebank vb;
        utau::audio::VoicebankCache cache;
        QVERIFY(cache.loadDirectory(viictorDir, vb));

        utau::core::Project proj;
        proj.tempo = 120.0;
        utau::core::Note a;
        a.id = 1; a.startTick = 0; a.lengthTicks = 960; a.noteNum = 60; a.lyric = "- あ";
        utau::core::Note cont;
        cont.id = 2; cont.startTick = 960; cont.lengthTicks = 960; cont.noteNum = 62; cont.lyric = "+";
        proj.activeTrack().notes = {a, cont};

        utau::audio::SynthEngine synth;
        const auto timings = synth.computeNoteTimings(proj, proj.activeTrack().notes, cache);
        QCOMPARE(timings.size(), size_t(2));
        const auto& first = timings[0];
        const auto& second = timings[1];
        // No consonant attack: the lead-in is only the short crossfade (<= 10 ms), never a full preutterance.
        QVERIFY2(second.preutterSec <= 0.010 + 1e-9,
                 qPrintable(QString("continuation lead-in %1 s").arg(second.preutterSec)));
        QVERIFY(second.actualStartSec < second.nominalStartSec);
        QVERIFY(second.actualStartSec >= first.actualStartSec);
        // Sample-based continuation crossfades into the previous note; the synthetic
        // fallback never does. This is what distinguishes the two.
        QCOMPARE(second.prevNoteId, 1);
        QVERIFY2(second.crossfadeInSec > 0.0,
                 qPrintable(QString("continuation has no crossfade (%1 s)").arg(second.crossfadeInSec)));

        // The continuation must be audible and sustain the vowel (no silent gap at the join).
        const auto res = renderMono(synth, proj, cache).samples;
        const size_t joinSample = msToSamples(1000.0);     // 2 beats at 120 bpm
        const float tailRms = minSlidingRms(res, joinSample + msToSamples(60.0), joinSample + msToSamples(300.0),
                                            msToSamples(20.0));
        QVERIFY2(tailRms > 0.02f, qPrintable(QString("continuation silent, min RMS %1").arg(tailRms)));
    }

    void testResamplerStpAndFallbackPsola() {
        // 1. TainahResampler with stpMs = 0, 100, 200 on VIICTOR "a う"
        const std::string viictorDir = "/home/saturno/utau-rt/cantores/VIICTOR -basic- STUDIO";
        QVERIFY(QFileInfo::exists(QString::fromStdString(viictorDir + "/character.txt")));

        utau::core::Voicebank vb;
        utau::audio::VoicebankCache cache;
        QVERIFY(cache.loadDirectory(viictorDir, vb));

        const auto* oto = cache.findOto("a う", 65, "");
        QVERIFY(oto != nullptr);
        const auto wav = cache.getWav(oto->wavFile);
        QVERIFY(wav != nullptr);
        const auto frq = cache.getFrq(oto->wavFile, *wav);

        utau::audio::TainahResampler tainah;
        for (double stp : {0.0, 100.0, 200.0}) {
            utau::audio::ResampleRequest req;
            req.wavPath = cache.resolveWavPath(oto->wavFile);
            req.wav = wav;
            req.frq = frq;
            req.oto = *oto;
            req.targetNoteNum = 65;
            req.durationMs = 600.0;
            req.stpMs = stp;
            req.outSampleRate = 44100;

            const auto out = tainah.resample(req);
            QCOMPARE(out.size(), size_t(26460));
            float peak = 0.0f;
            for (float s : out) {
                QVERIFY(std::isfinite(s));
                peak = std::max(peak, std::abs(s));
            }
            QVERIFY2(peak > 0.05f, qPrintable(QString("Tainah stp=%1 peak=%2").arg(stp).arg(peak)));
        }

        // 2. BuiltinResampler (TD-PSOLA) pitching +12 and -12 semitones
        auto synthWav = std::make_shared<utau::core::WavData>();
        synthWav->sampleRate = 44100;
        synthWav->samples = makeVoice(220.0, 0.500, 0.4f, 44100);
        auto synthFrq = std::make_shared<utau::core::FrqData>(utau::core::generateFrq(*synthWav));

        utau::core::OtoEntry synthOto;
        synthOto.wavFile = "a.wav";
        synthOto.alias = "a";
        synthOto.offsetMs = 20.0;
        synthOto.consonantMs = 60.0;
        synthOto.cutoffMs = -350.0;
        synthOto.preutteranceMs = 20.0;
        synthOto.overlapMs = 10.0;

        utau::audio::BuiltinResampler psola;
        for (int targetNote : {69, 45}) { // +12 and -12 semitones from 220 Hz (MIDI 57)
            utau::audio::ResampleRequest req;
            req.wav = synthWav;
            req.frq = synthFrq;
            req.oto = synthOto;
            req.targetNoteNum = targetNote;
            req.durationMs = 400.0;
            req.outSampleRate = 44100;

            const auto out = psola.resample(req);
            QVERIFY(out.size() > 15000);
            float peak = 0.0f;
            for (float s : out) {
                QVERIFY(std::isfinite(s));
                peak = std::max(peak, std::abs(s));
            }
            const float minVowelRms = minSlidingRms(
                out, msToSamples(80.0), msToSamples(350.0), msToSamples(15.0));
            const float maxJump = maxSampleJumpInWindow(out, 0, out.size());
            QVERIFY2(peak < 0.95f, qPrintable(QString("PSOLA note=%1 peak=%2").arg(targetNote).arg(peak)));
            QVERIFY2(minVowelRms > 0.05f,
                     qPrintable(QString("PSOLA note=%1 minVowelRms=%2").arg(targetNote).arg(minVowelRms)));
            QVERIFY2(maxJump < 0.25f, qPrintable(QString("PSOLA note=%1 maxJump=%2").arg(targetNote).arg(maxJump)));
        }
    }

    void testLegacyUtauPluginPrefixMapAndCharacterProfile() {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString root = dir.path();

        // 1. Plugin discovery & #SETTING/#PREV/#0000/#NEXT/#INSERT/#DELETE roundtrip
        const QString plugDir = root + "/plugins/my_plug";
        QVERIFY(QDir().mkpath(plugDir));
        {
            QFile pf(plugDir + "/plugin.txt");
            QVERIFY(pf.open(QIODevice::WriteOnly));
            pf.write("name=Test Plugin\nexecute=run.py\nustversion=1.2\n");
        }
        const auto discovered = utau::core::discoverUtauPlugins({(root + "/plugins").toStdString()});
        QCOMPARE(discovered.size(), size_t{1});
        QCOMPARE(discovered[0].name, std::string("Test Plugin"));

        utau::core::Project proj;
        proj.tempo = 135.0;
        std::vector<utau::core::Note> notes = {
            {1, 0, 480, 60, "a", 100, 0, 100, {}},
            {2, 480, 480, 62, "i", 100, 0, 100, {}},
            {3, 960, 480, 64, "u", 100, 0, 100, {}},
            {4, 1440, 480, 65, "e", 100, 0, 100, {}},
        };
        const QString tmpUst = root + "/plugin_tmp.ust";
        QVERIFY(utau::core::writePluginTempUst(
            tmpUst.toStdString(), proj, notes, {1, 2}, root.toStdString(), root.toStdString(), "1.2"));
        {
            QFile rf(tmpUst);
            QVERIFY(rf.open(QIODevice::ReadOnly));
            const QByteArray bytes = rf.readAll();
            QVERIFY(bytes.contains("[#SETTING]"));
            QVERIFY(bytes.contains("[#PREV]"));
            QVERIFY(bytes.contains("[#0000]"));
            QVERIFY(bytes.contains("[#0001]"));
            QVERIFY(bytes.contains("[#NEXT]"));
        }
        // Simulate plugin output: modify #0000 lyric, delete #0001, insert new note
        {
            QFile wf(tmpUst);
            QVERIFY(wf.open(QIODevice::WriteOnly));
            wf.write(
                "[#0000]\nLength=240\nLyric=ka\nNoteNum=67\n"
                "[#0001]\n[#DELETE]\n"
                "[#INSERT]\nLength=240\nLyric=ki\nNoteNum=69\n");
        }
        QVERIFY(utau::core::applyPluginTempUst(tmpUst.toStdString(), notes, {1, 2}));
        QCOMPARE(notes.size(), size_t{4}); // 1 kept + (1 modified + 1 deleted + 1 inserted) + 1 tail
        QCOMPARE(notes[1].lyric, std::string("ka"));
        QCOMPARE(notes[1].noteNum, 67);
        QCOMPARE(notes[2].lyric, std::string("ki"));
        QCOMPARE(notes[2].startTick, 720);
        QCOMPARE(notes[3].startTick, 960);

        // 2. PrefixMap roundtrip + AutoVCV toggle
        utau::core::PrefixMap pm;
        pm.setEntry(60, {"", "_C4"});
        QCOMPARE(utau::core::PrefixMap::midiToNoteName(60), std::string("C4"));
        const QString pmPath = root + "/prefix.map";
        QVERIFY(pm.saveToFile(pmPath.toStdString()));
        utau::core::PrefixMap pm2;
        QVERIFY(pm2.loadFromFile(pmPath.toStdString()));
        QCOMPARE(pm2.apply("a", 60), std::string("a_C4"));

        // 3. character.txt (web + Japanese keys) & readme.txt loading
        const QString vbDir = root + "/vb";
        QVERIFY(QDir().mkpath(vbDir));
        {
            std::vector<float> wav(4410, 0.1f);
            QVERIFY(utau::core::saveWavFile16((vbDir + "/a.wav").toStdString(), 44100, wav));
            QFile oto(vbDir + "/oto.ini");
            QVERIFY(oto.open(QIODevice::WriteOnly));
            oto.write("a.wav=a,10,50,-200,20,10\n");
            QFile ch(vbDir + "/character.txt");
            QVERIFY(ch.open(QIODevice::WriteOnly));
            ch.write("name=TestUTA\nauthor=Tester\nweb=https://example.org\n");
            QFile rm(vbDir + "/readme.txt");
            QVERIFY(rm.open(QIODevice::WriteOnly));
            rm.write("Voicebank readme test.");
        }
        utau::audio::VoicebankCache cache;
        utau::core::Voicebank vb;
        QVERIFY(cache.loadDirectory(vbDir.toStdString(), vb));
        QCOMPARE(vb.name, std::string("TestUTA"));
        QCOMPARE(vb.author, std::string("Tester"));
        QCOMPARE(vb.web, std::string("https://example.org"));
        QCOMPARE(vb.readmeText, std::string("Voicebank readme test."));
        cache.setAutoVcv(false);
        QVERIFY(!cache.autoVcv());
        QVERIFY(cache.findOto("a", 60) != nullptr);
    }

    void testStreamingRenderMatchesBatchAndCancels() {
        utau::core::Project proj;
        proj.tempo = 120.0;
        utau::core::Track tr;
        tr.id = 1;
        tr.name = "Layer 1";
        tr.volume = 0.85;
        tr.pan = -0.25;
        tr.notes = {
            {1, 0, 480, 60, "a", 100, 0, 100, {}},
            {2, 480, 480, 62, "i", 100, 0, 100, {}},
            {3, 960, 480, 64, "u", 100, 0, 100, {}},
        };
        proj.tracks.push_back(tr);

        utau::audio::VoicebankCache cache;
        utau::audio::SynthEngine synth;

        const auto batch = synth.renderProject(proj, cache, 0);
        QCOMPARE(batch.channels, 2);

        std::vector<float> streamed;
        int chunkCount = 0;
        std::atomic<bool> cancel{false};
        QVERIFY(synth.renderProjectStreaming(
            proj, cache, 0, cancel,
            [&](std::vector<float>&& chunk) {
                ++chunkCount;
                streamed.insert(streamed.end(), chunk.begin(), chunk.end());
            }));
        QVERIFY(chunkCount >= 2);
        QCOMPARE(streamed.size(), batch.samples.size());
        for (size_t i = 0; i < streamed.size(); ++i) {
            QVERIFY(std::abs(streamed[i] - batch.samples[i]) < 1e-5f);
        }

        // Pre-cancelled stream should exit early and return false
        cancel.store(true);
        int cancelledChunks = 0;
        QVERIFY(!synth.renderProjectStreaming(
            proj, cache, 0, cancel,
            [&](std::vector<float>&&) { ++cancelledChunks; }));
        QCOMPARE(cancelledChunks, 0);
    }

    void testEnvelopeUtauSemantics() {
        using namespace utau::core;
        // Default "0,5,35,0,100,100,0": 5 ms fade-in, 35 ms fade-out measured from the end
        const Envelope def{};
        const double dur = 0.5;
        QCOMPARE(evaluateEnvelopeAtTime(def, 0.0, dur), 0.0);
        QCOMPARE(evaluateEnvelopeAtTime(def, 0.005, dur), 1.0);
        QCOMPARE(evaluateEnvelopeAtTime(def, 0.250, dur), 1.0);
        QVERIFY(std::abs(evaluateEnvelopeAtTime(def, dur - 0.0175, dur) - 0.5) < 0.02); // mid fade-out
        QCOMPARE(evaluateEnvelopeAtTime(def, dur, dur), 0.0);

        // p4 counts from the end, p3 back from p4, p5 adds a point after p2
        Envelope e;
        e.p1 = 10; e.p2 = 20; e.p5 = 30; e.p3 = 40; e.p4 = 50;
        e.v1 = 50; e.v2 = 100; e.v5 = 80; e.v3 = 60; e.v4 = 20;
        const auto pts = envelopePoints(e, 500.0);
        QCOMPARE(pts[1].timeMs, 10.0);
        QCOMPARE(pts[2].timeMs, 30.0);
        QCOMPARE(pts[3].timeMs, 60.0);
        QCOMPARE(pts[4].timeMs, 410.0);
        QCOMPARE(pts[5].timeMs, 450.0);
        QCOMPARE(pts[3].value, 0.8);
        QVERIFY(std::abs(evaluateEnvelopeAtTime(e, 0.060, dur) - 0.8) < 1e-9);
        QVERIFY(std::abs(evaluateEnvelopeAtTime(e, 0.450, dur) - 0.2) < 1e-9);
    }

    void testCrossfadeTimingsAndExplicitOverlap() {
        const std::string vbDir = "/home/saturno/utau-rt/cantores/demo_vb";
        utau::core::Voicebank vb;
        utau::audio::VoicebankCache cache;
        QVERIFY(cache.loadDirectory(vbDir, vb));
        utau::audio::SynthEngine synth;

        utau::core::Project proj;
        auto& notes = proj.activeTrack().notes;
        const char* lyrics[] = {"a", "ka", "ki", "o"};
        for (int i = 0; i < 4; ++i) {
            utau::core::Note n;
            n.id = i + 1;
            n.startTick = i * 480;
            n.lengthTicks = 480;
            n.noteNum = 60;
            n.lyric = lyrics[i];
            notes.push_back(n);
        }

        auto timings = synth.computeNoteTimings(proj, notes, cache);
        QCOMPARE(timings.size(), size_t(4));
        QCOMPARE(timings[0].prevNoteId, -1);
        for (size_t k = 1; k < timings.size(); ++k) {
            const auto& t = timings[k];
            QCOMPARE(t.prevNoteId, static_cast<int>(k));
            QVERIFY2(t.crossfadeInSec >= 0.005 - 1e-9, qPrintable(QString::number(t.crossfadeInSec)));
            // Crossfade never reaches past the incoming note's grid start
            QVERIFY(t.actualStartSec + t.crossfadeInSec <= t.nominalStartSec + 1e-9);
            // Previous note's audio ends exactly where the crossfade ends
            QVERIFY(std::abs(timings[k - 1].actualEndSec - (t.actualStartSec + t.crossfadeInSec)) < 1e-9);
            // Automatic floor: at least min(30 ms, 80% preutterance) when the oto overlap is short
            QVERIFY(t.crossfadeInSec + 1e-9 >= std::min(0.030, 0.8 * t.preutterSec));
        }

        // Explicit VoiceOverlap is honoured and flagged
        notes[2].voiceOverlapOverrideMs = 12.0;
        timings = synth.computeNoteTimings(proj, notes, cache);
        QVERIFY(timings[2].explicitOverlap);
        QVERIFY(std::abs(timings[2].crossfadeInSec - 0.012) < 1e-6);

        // No volume hole in the middle of a crossfade (double-fade regression): shaping the
        // envelopes over the whole crossfade (as ACPT / Link do) must not dent the transition,
        // since the equal-power crossfade already shapes it.
        const auto& t1 = timings[1];
        const double xfMs = t1.crossfadeInSec * 1000.0;
        const size_t mid = msToSamples((t1.actualStartSec + t1.crossfadeInSec * 0.5) * 1000.0);
        const auto midRmsOf = [&](const utau::core::Project& pr) {
            synth.clearCache();
            const auto r = renderMono(synth, pr, cache);
            return rmsWindow(r.samples, mid - msToSamples(3.0), msToSamples(6.0));
        };
        const float plainMid = midRmsOf(proj);
        notes[1].envelope.p1 = 0.0;
        notes[1].envelope.p2 = xfMs;
        notes[1].envelope.v1 = 0.0;
        notes[0].envelope.p3 = xfMs;
        notes[0].envelope.p4 = 0.0;
        notes[0].envelope.v4 = 0.0;
        const float linkedMid = midRmsOf(proj);
        QVERIFY2(plainMid > 1e-4f, "crossfade region is silent");
        QVERIFY2(linkedMid > 0.85f * plainMid,
                 qPrintable(QString("crossfade mid linked=%1 plain=%2").arg(linkedMid).arg(plainMid)));
    }

    void testRenderProgressReachesTotal() {
        using namespace utau;
        core::Project proj;
        proj.tracks.clear();
        for (int t = 0; t < 2; ++t) {
            core::Track tr;
            tr.id = t + 1;
            for (int i = 0; i < 3; ++i) {
                core::Note n;
                n.id = t * 10 + i + 1;
                n.startTick = i * 480;
                n.lengthTicks = 480;
                n.noteNum = 60 + t * 4;
                n.lyric = "a";
                tr.notes.push_back(n);
            }
            proj.tracks.push_back(tr);
        }
        audio::VoicebankCache cache;
        audio::SynthEngine synth;

        audio::RenderProgress progress;
        QCOMPARE(progress.fraction(), -1.0);
        synth.renderProject(proj, cache, 0, &progress);
        QCOMPARE(progress.total.load(), 6);
        QCOMPARE(progress.done.load(), 6);
        QCOMPARE(progress.fraction(), 1.0);

        // Streaming from the 2nd beat skips notes that already ended
        std::atomic<bool> cancel{false};
        QVERIFY(synth.renderProjectStreaming(proj, cache, 480, cancel,
                                             [](std::vector<float>&&) {}, &progress));
        QCOMPARE(progress.total.load(), 4);
        QCOMPARE(progress.done.load(), 4);
    }

    void testMultitrackUstRoundTrip() {
        using namespace utau::core;
        auto makeNote = [](int id, int start, int len, int num, const char* lyric) {
            Note n;
            n.id = id;
            n.startTick = start;
            n.lengthTicks = len;
            n.noteNum = num;
            n.lyric = lyric;
            return n;
        };

        Project proj;
        proj.name = "Layers";
        proj.tempo = 140.0;
        proj.tracks.clear();

        Track lead;
        lead.id = 1;
        lead.name = "Lead";
        lead.notes = {makeNote(1, 0, 480, 60, "a"), makeNote(2, 960, 240, 62, "ka")};
        lead.pan = -0.25;
        lead.solo = true;

        Track empty;
        empty.id = 2;
        empty.name = "Empty Layer";
        empty.muted = true;

        Track harmony;
        harmony.id = 3;
        harmony.name = "Harmony";
        harmony.globalFlags = "g-3";
        harmony.notes = {makeNote(3, 480, 480, 67, "e")};
        harmony.volume = 0.75;
        harmony.color = "#E05A9F";
        harmony.opacity = 0.55;
        harmony.visible = false;

        proj.tracks = {lead, empty, harmony};
        proj.activeTrackIndex = 2;

        const std::string text = serializeUst(proj);
        QVERIFY(text.find("Tracks=3") != std::string::npos);
        // Track 0 stays classic UTAU: its notes precede the first [#TRACKEND]
        QVERIFY(text.find("[#TRACKEND]") < text.find("[#UTAURT_TRACK]"));

        const Project back = parseUst(text);
        QCOMPARE(back.tracks.size(), size_t(3));
        QCOMPARE(back.activeTrackIndex, 2);
        QCOMPARE(back.tempo, 140.0);

        const Track& l = back.tracks[0];
        QCOMPARE(l.name, std::string("Lead"));
        QCOMPARE(l.notes.size(), size_t(2));
        QCOMPARE(l.notes[1].startTick, 960);
        QCOMPARE(l.notes[1].lyric, std::string("ka"));
        QCOMPARE(l.pan, -0.25);
        QVERIFY(l.solo);

        const Track& e = back.tracks[1];
        QCOMPARE(e.name, std::string("Empty Layer"));
        QVERIFY(e.notes.empty());
        QVERIFY(e.muted);

        const Track& h = back.tracks[2];
        QCOMPARE(h.name, std::string("Harmony"));
        QCOMPARE(h.globalFlags, std::string("g-3"));
        QCOMPARE(h.notes.size(), size_t(1));
        QCOMPARE(h.notes[0].startTick, 480); // tick cursor restarts per layer
        QCOMPARE(h.notes[0].noteNum, 67);
        QCOMPARE(h.volume, 0.75);
        QCOMPARE(h.color, std::string("#E05A9F"));
        QCOMPARE(h.opacity, 0.55);
        QVERIFY(!h.visible);

        // Note ids stay unique across layers
        QVERIFY(l.notes[0].id != h.notes[0].id && l.notes[1].id != h.notes[0].id);

        // A default single-layer project serializes as plain classic UST
        Project single;
        single.activeTrack().notes = {makeNote(1, 0, 480, 60, "a")};
        const std::string classic = serializeUst(single);
        QVERIFY(classic.find("Tracks=1") != std::string::npos);
        QVERIFY(classic.find("UTAURT") == std::string::npos);
        const Project singleBack = parseUst(classic);
        QCOMPARE(singleBack.tracks.size(), size_t(1));
        QCOMPARE(singleBack.activeTrack().notes.size(), size_t(1));

        // An empty project still has exactly one layer
        const Project none = parseUst("");
        QCOMPARE(none.tracks.size(), size_t(1));
    }

    void testArchiveRefusesUnsafePaths() {
        using utau::core::sanitizeArchivePath;
        QVERIFY(sanitizeArchivePath("../x", 0).empty());
        QVERIFY(sanitizeArchivePath("/etc/passwd", 0).empty());
        QVERIFY(sanitizeArchivePath("a/../../b", 0).empty());
        QVERIFY(sanitizeArchivePath("a\\b", 0).empty());
        QVERIFY(sanitizeArchivePath("C:/x", 0).empty());
        QCOMPARE(sanitizeArchivePath("pkg/lib/x.so", 1), std::string("lib/x.so"));
        QCOMPARE(sanitizeArchivePath("./pkg//plugin.txt", 1), std::string("plugin.txt"));
        QVERIFY(sanitizeArchivePath("pkg/", 1).empty());

        QTemporaryDir tmp;
        const std::string root = tmp.path().toStdString();
        std::filesystem::create_directories(root + "/out");
        {
            std::ofstream(root + "/good.zip", std::ios::binary)
                << makeZip({{"pkg/plugin.txt", "name=X\r\n"}, {"install.txt", "readme"}});
            std::string err;
            QVERIFY2(utau::core::extractArchive(root + "/good.zip", root + "/out", err, 1), err.c_str());
            QVERIFY(std::filesystem::exists(root + "/out/plugin.txt"));
            QVERIFY(!std::filesystem::exists(root + "/out/install.txt")); // only stripped away
        }
        {
            std::ofstream(root + "/evil.zip", std::ios::binary) << makeZip({{"../evil.txt", "x"}});
            std::string err;
            QVERIFY(!utau::core::extractArchive(root + "/evil.zip", root + "/out", err));
            QVERIFY(!std::filesystem::exists(root + "/evil.txt"));
        }
    }

    void testHarmonyFollowsKey() {
        namespace h = utau::core::harmony;
        std::vector<utau::core::Note> melody;
        const int scale[] = {60, 62, 64, 65, 67, 69, 71, 72, 67, 64, 60};
        int t = 0, id = 1;
        for (int p : scale) {
            utau::core::Note n;
            n.id = id++; n.startTick = t; n.lengthTicks = 480; n.noteNum = p; n.lyric = "a";
            melody.push_back(n);
            t += 480;
        }
        utau::core::Note rest;
        rest.id = id++; rest.startTick = t; rest.lengthTicks = 480; rest.lyric = "R";
        melody.push_back(rest);

        std::vector<std::pair<int, int>> td;
        for (const auto& n : melody) if (n.lyric != "R") td.push_back({n.noteNum, n.lengthTicks});
        const auto keys = h::detectKeys(td, 1);
        QCOMPARE(keys.size(), size_t(1));
        QCOMPARE(keys[0].keyIndex, 0);
        QVERIFY(!keys[0].minor);

        h::Options o;
        o.numVoices = 2;
        const auto r = h::generate(melody, {}, o);
        QCOMPARE(r.voices.size(), size_t(2));
        const int inScale[] = {0, 2, 4, 5, 7, 9, 11};
        for (size_t v = 0; v < 2; ++v) {
            QCOMPARE(r.voices[v].notes.size(), size_t(11)); // the rest gets no harmony
            for (size_t i = 0; i < r.voices[v].notes.size(); ++i) {
                const int p = r.voices[v].notes[i].noteNum;
                QVERIFY(std::find(std::begin(inScale), std::end(inScale), ((p % 12) + 12) % 12) != std::end(inScale));
                // Default pop ranges: the first voice sits below the melody, the second above.
                if (v == 0) QVERIFY(p < melody[i].noteNum);
                else QVERIFY(p > melody[i].noteNum);
            }
        }
        // Only the selected notes get harmonies.
        const auto partial = h::generate(melody, {1, 2}, o);
        QCOMPARE(partial.voices[0].notes.size(), size_t(2));
    }

    void testAutoPitchLyricsAndBend() {
        namespace ap = utau::core::autopitch;
        QCOMPARE(ap::normalizePhoneme("a か"), std::string("か"));
        QCOMPARE(ap::normalizePhoneme("ka"), std::string("か"));
        QCOMPARE(ap::normalizePhoneme("カ"), std::string("か"));
        QCOMPARE(ap::normalizePhoneme(""), std::string("R"));
        QCOMPARE(ap::classifyPhoneme("あ"), 0);
        QCOMPARE(ap::classifyPhoneme("ん"), 1);
        QCOMPARE(ap::classifyPhoneme("か"), 4);
        QCOMPARE(ap::classifyPhoneme("しゃ"), 3);
        QCOMPARE(ap::classifyPhoneme("ちゃ"), 6);
        QCOMPARE(ap::classifyPhoneme(ap::normalizePhoneme("tsu")), 6);
        QCOMPARE(ap::classifyPhoneme("R"), 9);
        QCOMPARE(ap::classifyPhoneme("br"), 8);

        std::vector<utau::core::Note> notes(2);
        notes[0].id = 1; notes[0].startTick = 0; notes[0].lengthTicks = 480; notes[0].noteNum = 60;
        notes[1].id = 2; notes[1].startTick = 480; notes[1].lengthTicks = 480; notes[1].noteNum = 67;
        ap::Curve c{{0, 480, 960}, {0, -100, 0}};
        QCOMPARE(ap::applyToNotes(notes, c, 120.0, {}), 2);
        // At 120 BPM a tick is ~1.04 ms: the second note's bend starts 40 ms early (Mode2 takeover).
        QCOMPARE(notes[1].pbStartMs, -40.0);
        QVERIFY(std::abs(notes[1].pitchBend[8] - (-100.0)) < 0.5);  // sample at the note start
        QVERIFY(std::abs(notes[0].pitchBend[0]) < 0.5);
        QVERIFY(notes[0].pitchBend.size() > 95);                    // reaches the next note (500 ms)

        // A bend starts exactly at the note's takeover, even off the 5 ms grid.
        notes[1].pitchPoints.clear();
        notes[1].pbsTimeMs = -83.3;
        notes[1].pbsPitchSemis = -7.0;
        notes[1].pitchPoints.push_back({120.0, 0.0, utau::core::PitchCurveType::S});
        ap::Curve flat{{0, 960}, {-150, -150}};
        ap::applyToNotes(notes, flat, 120.0, {});
        QVERIFY(std::abs(notes[1].pbStartMs + 83.3) < 1e-9);
        QVERIFY(maxPitchStep(notes, 0.0, 990.0) < 0.2);
        // Bending only one of the notes still leaves the line unbroken.
        for (int only : {1, 2}) {
            auto part = notes;
            for (auto& n : part) n.pitchBend.clear();
            ap::applyToNotes(part, flat, 120.0, {only});
            QVERIFY2(maxPitchStep(part, 300.0, 700.0) < 0.2, qPrintable(QString::number(maxPitchStep(part, 300.0, 700.0))));
        }
    }

    void testAutoPitchShape() {
        namespace ap = utau::core::autopitch;
        // Two joined notes, a one-beat silence, then a third note. 1 tick = 1.04 ms.
        std::vector<utau::core::Note> notes(3);
        const int starts[] = {0, 960, 2400};
        for (int i = 0; i < 3; ++i) {
            auto& n = notes[static_cast<size_t>(i)];
            n.id = i + 1; n.startTick = starts[i]; n.lengthTicks = 960; n.noteNum = 60 + i;
        }
        const ap::Curve flat{{0, 3360}, {-100, -100}};
        const auto at = [](const ap::Curve& c, int tick) {
            return c.cents[static_cast<size_t>(std::lower_bound(c.ticks.begin(), c.ticks.end(), tick) - c.ticks.begin())];
        };
        // Neutral settings keep the model's curve.
        const ap::Curve real{{0, 60, 435, 480, 535, 960, 3358}, {-206, -120, -12, -66, -17, -98, -30}};
        const auto same = ap::shapeCurve(real, notes, 120.0, {});
        QCOMPARE(at(same, 0), -206);
        QCOMPARE(at(same, 480), -66);
        QCOMPARE(at(same, 960), -98);
        QCOMPARE(same.ticks.back(), 3358);
        // Each control only reaches its own part of the phrase.
        const int probes[] = {20, 480, 960, 1400, 1900, 2420, 2900, 3340};
        const auto kept = [&](double ap::Shape::*on) {
            ap::Shape s;
            s.phraseStart = s.transitions = s.sustain = s.phraseEnd = 0.0;
            s.*on = 1.0;
            const auto c = ap::shapeCurve(flat, notes, 120.0, s);
            std::vector<int> out;
            for (int t : probes) out.push_back(at(c, t));
            return out;
        };
        QCOMPARE(kept(&ap::Shape::phraseStart), (std::vector<int>{-100, 0, 0, 0, 0, -100, 0, 0}));
        QCOMPARE(kept(&ap::Shape::transitions), (std::vector<int>{0, 0, -100, 0, 0, 0, 0, 0}));
        QCOMPARE(kept(&ap::Shape::sustain), (std::vector<int>{0, -100, 0, -100, 0, 0, -100, 0}));
        QCOMPARE(kept(&ap::Shape::phraseEnd), (std::vector<int>{0, 0, 0, 0, -100, 0, 0, -100}));
        // The limit squeezes peaks and hardly touches small movements; smoothing softens corners.
        ap::Shape s;
        s.limitCents = 80.0;
        const auto limited = ap::shapeCurve(real, notes, 120.0, s);
        QVERIFY(*std::min_element(limited.cents.begin(), limited.cents.end()) >= -80);
        QVERIFY(std::abs(at(limited, 435) + 12) <= 1);
        s = {};
        s.smoothMs = 30.0;
        QVERIFY(std::abs(at(ap::shapeCurve(real, notes, 120.0, s), 480)) < 60);
        s = {};
        s.amount = 0.0;
        for (int c : ap::shapeCurve(real, notes, 120.0, s).cents) QCOMPARE(c, 0);
        // Very short notes: zones overlap, and neutral settings still change nothing.
        for (auto& n : notes) n.lengthTicks = 60;
        notes[1].startTick = 60; notes[2].startTick = 120;
        QCOMPARE(at(ap::shapeCurve(flat, notes, 120.0, {}), 60), -100);
        QVERIFY(ap::shapeCurve({}, notes, 120.0, {}).ticks.empty());
    }

    /// Largest change of the sounding pitch between two instants 1 ms apart.
    static double maxPitchStep(const std::vector<utau::core::Note>& notes, double fromMs, double toMs) {
        double worst = 0.0, prev = lineAt(notes, fromMs);
        for (double ms = fromMs + 1.0; ms <= toMs; ms += 1.0) {
            const double cur = lineAt(notes, ms);
            worst = std::max(worst, std::abs(cur - prev));
            prev = cur;
        }
        return worst;
    }

    static double lineAt(const std::vector<utau::core::Note>& notes, double ms) {
        size_t idx = 0;
        while (idx + 1 < notes.size() && notes[idx + 1].startTick * (500.0 / 480.0) <= ms) ++idx;
        return utau::core::pitchLineAtTime(notes, idx, ms / 1000.0, 120.0, true);
    }

    static std::vector<utau::core::Note> threeNotes(bool explicitPoints) {
        std::vector<utau::core::Note> notes(3);
        const int nums[] = {60, 62, 59};
        for (int i = 0; i < 3; ++i) {
            auto& n = notes[static_cast<size_t>(i)];
            n.id = i + 1; n.startTick = i * 480; n.lengthTicks = 480; n.noteNum = nums[i];
            if (explicitPoints && i > 0) utau::core::ensureDefaultMode2Points(n, &notes[static_cast<size_t>(i - 1)]);
        }
        return notes;
    }

    void testPitchJoinsAcrossNotes() {
        using namespace utau::core;
        for (bool explicitPoints : {false, true}) {
            // Only the first note is bent, up to its end; its neighbour picks the pitch up there.
            auto notes = threeNotes(explicitPoints);
            notes[0].pitchBend.assign(110, -180.0);
            QVERIFY(maxPitchStep(notes, 10.0, 1400.0) < 0.2);
            QVERIFY(std::abs(lineAt(notes, 459.0) - 58.2) < 0.05);
            QVERIFY(std::abs(lineAt(notes, 700.0) - 62.0) < 1e-6);
            // Both sides of a junction, and the next note's preutterance, hear the same line.
            for (double ms = 300.0; ms < 600.0; ms += 7.0) {
                QVERIFY(std::abs(pitchLineAtTime(notes, 0, ms / 1000.0, 120.0, true) -
                                 pitchLineAtTime(notes, 1, ms / 1000.0, 120.0, true)) < 1e-9);
            }
            double minMs = 0.0, maxMs = 0.0;
            pitchSpanMs(notes, 0, 120.0, true, minMs, maxMs);
            QVERIFY(std::abs(maxMs - 460.0) < 1e-6);
        }
        // Vibrato running into the junction, and a control point that ends off the note.
        auto notes = threeNotes(true);
        notes[0].vibratoLengthPct = 60.0;
        notes[0].vbrFadeOutPct = 0.0;
        notes[0].vibratoDepthCents = 80.0;
        notes[1].pitchPoints.push_back({200.0, 1.5, PitchCurveType::S});
        QVERIFY(maxPitchStep(notes, 0.0, 1400.0) < 0.2);
        // Without Mode2 nothing is carried over: notes step, as before.
        notes = threeNotes(false);
        notes[0].pitchBend.assign(110, -180.0);
        QVERIFY(std::abs(evaluatePitchAtTime(notes, 1, 0.501, 120.0, false) - 62.0) < 1e-9);
    }

    void testPitchStrokeCrossesNotes() {
        using namespace utau::core;
        const auto target = [](double ms) { return 60.5 + 1.2 * std::sin(ms / 90.0); };
        const auto stroke = [&](std::vector<Note>& notes, double from, double to, double stepMs) {
            PitchStroke s;
            const double dir = to > from ? stepMs : -stepMs;
            double a = from;
            s.draw(notes, a, target(a), a, target(a), 120.0, true, PitchStroke::Value::MidiPitch);
            while (std::abs(to - a) > 1e-9) {
                const double b = std::abs(to - a) < stepMs ? to : a + dir;
                s.draw(notes, a, target(a), b, target(b), 120.0, true, PitchStroke::Value::MidiPitch);
                a = b;
            }
            s.finish(notes, 120.0, true);
        };
        for (bool explicitPoints : {false, true}) {
            for (double stepMs : {1.7, 8.0, 13.0}) {
                // The line is exactly what was drawn, in both directions, over old bends or not.
                for (bool reverse : {false, true}) {
                    for (bool old : {false, true}) {
                        auto notes = threeNotes(explicitPoints);
                        if (old) { notes[0].pitchBend.assign(90, 120.0); notes[1].pitchBend.assign(40, -90.0); }
                        reverse ? stroke(notes, 1300.0, 100.0, stepMs) : stroke(notes, 100.0, 1300.0, stepMs);
                        for (double ms = 110.0; ms <= 1290.0; ms += 1.0) {
                            const double err = std::abs(lineAt(notes, ms) - target(ms));
                            QVERIFY2(err < 0.08, qPrintable(QString("off by %1 at %2 ms (step %3, reverse %4, old %5)")
                                                                .arg(err).arg(ms).arg(stepMs).arg(reverse).arg(old)));
                        }
                    }
                }
                // Strokes that start or stop anywhere around a junction leave no step there.
                for (double edge = 440.0; edge <= 540.0; edge += 0.5) {
                    auto a = threeNotes(explicitPoints);
                    stroke(a, 200.0, edge, stepMs);
                    QVERIFY2(maxPitchStep(a, 330.0, 900.0) < 0.35,
                             qPrintable(QString("stop at %1: step %2").arg(edge).arg(maxPitchStep(a, 330.0, 900.0))));
                    auto b = threeNotes(explicitPoints);
                    stroke(b, edge, 700.0, stepMs);
                    QVERIFY2(maxPitchStep(b, 300.0, 680.0) < 0.35,
                             qPrintable(QString("start at %1: step %2").arg(edge).arg(maxPitchStep(b, 300.0, 680.0))));
                }
            }
        }
        // A project saved with a rounded PBStart keeps the same line.
        auto notes = threeNotes(true);
        stroke(notes, 100.0, 1300.0, 8.0);
        auto rounded = notes;
        for (auto& n : rounded) n.pbStartMs += 0.004;
        for (double ms = 110.0; ms <= 1290.0; ms += 1.0) {
            QVERIFY(std::abs(lineAt(notes, ms) - lineAt(rounded, ms)) < 0.01);
        }
    }
};

QTEST_MAIN(CoreTests)
#include "CoreTests.moc"
