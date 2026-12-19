// Copyright (c) 2026 VictorSviartkliff <victortakko@proton.me>
// SPDX-License-Identifier: GPL-3.0-or-later
#include "audio/SynthEngine.hpp"
#include "core/UtauPitchCodec.hpp"
#include "core/WavFile.hpp"

#include <atomic>
#include <cmath>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <numbers>
#include <optional>
#include <unistd.h>

using namespace utau;
using namespace utau::audio;
namespace fs = std::filesystem;

namespace {

void check(bool pass, const char* label) {
    if (pass) return;
    std::cerr << "Render test failed: " << label << '\n';
    std::exit(1);
}

/// Cheap, deterministic voice. Counts its calls to expose duplicated or missing renders.
class ToneResampler final : public IResampler {
public:
    explicit ToneResampler(bool parallel, float gain = 0.2f) : m_parallel(parallel), m_gain(gain) {}
    std::string name() const override { return "tone"; }
    bool supportsParallel() const override { return m_parallel; }
    std::vector<float> resample(const ResampleRequest& req) const override {
        ++calls;
        if (cancelOnCall) cancelOnCall->store(true);
        std::vector<float> out(static_cast<size_t>(std::ceil(req.durationMs * req.outSampleRate / 1000.0)));
        const double freq = 440.0 * std::exp2((req.targetNoteNum - 69) / 12.0);
        for (size_t i = 0; i < out.size(); ++i) {
            out[i] = m_gain * static_cast<float>(std::sin(2 * std::numbers::pi * freq * i / req.outSampleRate));
        }
        return out;
    }
    mutable std::atomic<int> calls{0};
    std::atomic<bool>* cancelOnCall = nullptr;

private:
    bool m_parallel;
    float m_gain;
};

struct Bank {
    fs::path dir;
    VoicebankCache cache;
    Bank() {
        auto name = (fs::temp_directory_path() / "render-tests-XXXXXX").string();
        check(::mkdtemp(name.data()) != nullptr, "temporary folder");
        dir = name;
        std::vector<float> wav(44100);
        for (size_t i = 0; i < wav.size(); ++i) wav[i] = 0.3f * static_cast<float>(std::sin(i * 0.03));
        check(core::saveWavFile16((dir / "a.wav").string(), 44100, wav), "sample");
        std::ofstream(dir / "oto.ini") << "a.wav=a,50,100,-800,80,40\na.wav=short,50,100,-800,80,10\na.wav=none,50,100,-800,80,0\n";
        core::Voicebank vb;
        check(cache.loadDirectory(dir.string(), vb) && !cache.isEmpty(), "voicebank");
    }
    ~Bank() { std::error_code ec; fs::remove_all(dir, ec); }
};

core::Track track(int count, int firstPitch) {
    core::Track t;
    for (int i = 0; i < count; ++i) {
        core::Note n;
        n.id = i + 1;
        n.startTick = 240 * i;
        n.lengthTicks = 240;
        n.noteNum = firstPitch + i % 7;
        t.notes.push_back(n);
    }
    return t;
}

core::Project project(std::vector<core::Track> tracks) {
    core::Project p;
    p.tracks = std::move(tracks);
    return p;
}

void cacheAndQueue() {
    const auto wav = std::make_shared<const core::WavData>();
    const auto reloaded = std::make_shared<const core::WavData>();
    ToneResampler voice(true);
    detail::NoteCache cache;
    ResampleRequest req;
    req.wav = wav;
    req.durationMs = 100;
    {
        detail::NoteRenderQueue queue(voice, cache, 8, nullptr);
        for (size_t i = 0; i < 4; ++i) queue.prepare(i, req, 0);
        for (size_t i = 0; i < 4; ++i) check(queue.take(i, 0).audio->size() == 4410, "queued audio");
        check(voice.calls == 1, "identical requests in the window share one render");
        queue.render(req);
        check(voice.calls == 1, "cache hit");
        auto changed = req;
        changed.velocity = 101;
        queue.render(changed);
        check(voice.calls == 2, "a changed parameter is a miss");
        changed = req;
        changed.wav = reloaded;
        queue.render(changed);
        check(voice.calls == 3, "a reloaded recording is a miss");
        // Work left in the queue must not block or outlive its destruction.
        for (int i = 0; i < 50; ++i) {
            changed.intensity = i;
            queue.prepare(10 + i, changed, 0);
        }
    }
    check(cache.bytes() > 0, "cache accounting");
    cache.setLimit(1);
    check(cache.bytes() == 0, "eviction");
}

void singerSearch() {
    auto name = (fs::temp_directory_path() / "singer-tests-XXXXXX").string();
    check(::mkdtemp(name.data()) != nullptr, "temporary folder");
    const fs::path root = name;
    const auto touch = [&](const char* file) {
        fs::create_directories((root / file).parent_path());
        std::ofstream(root / file) << "x";
    };
    touch("diffs/character.txt"); // DiffSinger: a singer without oto.ini
    touch("diffs/dsconfig.yaml");
    check(findUtauSingers(name).empty() && !isUtauVoicebank(name), "other engines are not listed");
    touch("cv/OTO.INI");
    touch("multipitch/C4/oto.ini"); // no character.txt: one bank, not two
    touch("multipitch/F4/oto.ini");
    touch("full/character.txt");
    touch("full/A3/oto.ini");
    touch("pack/one/character.txt"); // a folder that only groups singers
    touch("pack/one/oto.ini");
    touch("pack/two/character.txt");
    touch("pack/two/dsconfig.yaml");
    std::vector<std::string> expected;
    for (const char* d : {"cv", "full", "multipitch", "pack/one"}) expected.push_back((root / d).string());
    check(findUtauSingers(name) == expected, "UTAU singers found");
    check(findUtauSingers((root / "cv").string()) == std::vector{(root / "cv").string()}, "a singer chosen as the folder");
    check(findUtauSingers((root / "missing").string()).empty(), "missing folder");
    std::error_code ec;
    fs::remove_all(root, ec);
}

void parallelAndStreaming(Bank& bank) {
    const auto p = project({track(60, 60)});
    SynthEngine serial, parallel;
    const auto a = std::make_shared<ToneResampler>(false), b = std::make_shared<ToneResampler>(true);
    serial.setResampler(a);
    parallel.setResampler(b);
    const auto expected = serial.renderProject(p, bank.cache, 0);
    check(expected.samples == parallel.renderProject(p, bank.cache, 0).samples, "parallel equals serial");
    check(a->calls == b->calls, "parallel lookahead predicts every request");
    const int calls = b->calls;
    check(expected.samples == parallel.renderProject(p, bank.cache, 0).samples && b->calls == calls, "cached render");

    std::atomic<bool> cancel{false};
    std::vector<float> streamed;
    const auto collect = [&](std::vector<float>&& chunk) { streamed.insert(streamed.end(), chunk.begin(), chunk.end()); };
    check(parallel.renderProjectStreaming(p, bank.cache, 0, cancel, collect), "streaming finished");
    check(streamed == expected.samples, "streaming equals offline");

    // Playback started in the middle, inside a note.
    check(!serial.renderProject(p, bank.cache, 240 * 30 + 100).samples.empty(), "seek");

    for (bool threads : {false, true}) {
        SynthEngine engine;
        const auto voice = std::make_shared<ToneResampler>(threads);
        voice->cancelOnCall = &cancel;
        engine.setResampler(voice);
        cancel = false;
        check(!engine.renderProjectStreaming(p, bank.cache, 0, cancel, collect), "cancelled render reports it");
        check(voice->calls < 20, "cancelling stops the pending notes");
    }
}

void crossfadeFromOto(Bank& bank) {
    const auto crossfadeMs = [&](const SynthEngine& engine, const char* lyric, std::optional<double> own = {}) {
        auto t = track(2, 60);
        t.notes[1].lyric = lyric;
        t.notes[1].voiceOverlapOverrideMs = own;
        const auto timings = engine.computeNoteTimings(project({t}), t.notes, bank.cache);
        check(timings.size() == 2, "two items");
        return timings[1].crossfadeInSec * 1000.0;
    };
    const auto is = [](double a, double b) { return std::abs(a - b) < 1e-6; };
    SynthEngine engine;
    check(is(crossfadeMs(engine, "a"), 40) && is(crossfadeMs(engine, "short"), 10), "overlap of the oto.ini by default");
    check(is(crossfadeMs(engine, "none"), 5), "anti-click join without overlap");
    check(is(crossfadeMs(engine, "short", 25), 25), "the note's own overlap wins");
    engine.setMinCrossfadeMs(30);
    check(is(crossfadeMs(engine, "a"), 40) && is(crossfadeMs(engine, "short"), 30), "optional minimum");
}

void layerMix(Bank& bank) {
    // Three loud layers exceed full scale: the sum may be limited only once, at the end.
    auto x = track(8, 60), y = track(8, 64), z = track(8, 67);
    y.pan = -0.5;
    SynthEngine engine;
    engine.setResampler(std::make_shared<ToneResampler>(true, 0.7f));
    const auto one = engine.renderProject(project({x, y, z}), bank.cache, 0);
    const auto two = engine.renderProject(project({z, x, y}), bank.cache, 0);
    check(one.samples.size() == two.samples.size() && !one.samples.empty(), "mix length");
    float peak = 0;
    for (size_t i = 0; i < one.samples.size(); ++i) {
        check(std::abs(one.samples[i] - two.samples[i]) < 1e-5f, "layer order does not change the sound");
        peak = std::max(peak, std::abs(one.samples[i]));
    }
    check(peak > 0.9f && peak <= 0.98f, "final limit");
}

// This executable re-entered as a classic resampler: checks the 13 arguments of the CLI.
int mockResampler(char** argv) {
    const auto bend = core::decodeUtauPitchBend(argv[13]);
    // At 150 BPM five ticks last 4.1667 ms, so 100 ms need 24 points.
    if (std::string(argv[12]) != "!150" || bend.size() != 24 || bend.front() != 0) return 1;
    for (size_t i = 0; i < bend.size(); ++i) {
        if (std::abs(bend[i] - i * 25.0 / 6.0) > 1.0) return 1;
    }
    return core::saveWavFile16(argv[2], 44100, std::vector<float>(4410, 0.25f)) ? 0 : 1;
}

void externalProtocol(const char* self) {
    ResampleRequest req;
    req.wavPath = "unused.wav";
    req.durationMs = 100;
    req.tempo = 150;
    for (int i = 0; i <= 20; ++i) req.pitchCurveCents.push_back(5 * i); // 1 cent per ms, 5 ms steps
    const auto out = ExternalResampler(self).resample(req);
    check(out.size() == 4410 && std::abs(out[0] - 0.25f) < 1e-3f, "external resampler clock");
    check(core::encodeUtauPitchBend({0, 0, 0, 1}) == "AA#2#AB", "repeat count excludes the first point");
}

} // namespace

int main(int argc, char** argv) {
    if (argc == 14) return mockResampler(argv);
    cacheAndQueue();
    singerSearch();
    Bank bank;
    parallelAndStreaming(bank);
    crossfadeFromOto(bank);
    layerMix(bank);
    externalProtocol(argv[0]);
}
