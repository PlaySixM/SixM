#pragma once
// Synthetic audio for headless voice tests: the "microphone" is a sine tone (or silence), and the
// "speakers" analyse what they are given (level and the strength of chosen tones, by Goertzel).
// Time comes from pump(now): it captures and renders exactly the samples for the elapsed time,
// so two clients and a server on one machine exchange real Opus audio without any device.
#include "client/voice/audio.hpp"

#include <cmath>
#include <mutex>
#include <vector>

namespace sixm::voice {

class MockAudio final : public AudioBackend {
  public:
    struct Analysis {
        double seconds{};           ///< audio rendered so far
        double rms{};               ///< of everything rendered
        double loudSeconds{};       ///< time with a 20 ms block above -40 dBFS
        std::vector<double> toneRms;  ///< RMS of each listened tone (Goertzel over 20 ms blocks)
        double peak{};
        double pan{};               ///< mean (R - L) / (R + L) over loud blocks
    };
    /// `toneHz` 0: a silent microphone. `listen`: tones the analyser measures.
    explicit MockAudio(double toneHz = 0, float amplitude = 0.3f, std::vector<double> listen = {})
        : toneHz_(toneHz), amplitude_(amplitude), listen_(std::move(listen)) {
        toneSum_.assign(listen_.size(), 0.0);
    }
    std::string name() const override { return "mock"; }
    std::vector<AudioDevice> inputs() override { return {{"mock-in", "Synthetic tone", true}}; }
    std::vector<AudioDevice> outputs() override { return {{"mock-out", "Analyser", true}}; }
    bool start(const std::string &, const std::string &, Capture capture, Render render) override {
        capture_ = std::move(capture);
        render_ = std::move(render);
        begun_ = false;
        done_ = 0;
        return true;
    }
    void stop() override {
        capture_ = {};
        render_ = {};
    }
    bool hasInput() const override { return static_cast<bool>(capture_); }
    /// The tone can change while running (tests: speak, pause, speak again).
    void setTone(double hz) { toneHz_ = hz; }

    void pump(Id now) override {
        if (!begun_) {  // the first pump sets time zero
            begun_ = true;
            started_ = now;
            return;
        }
        const Id due = (now - started_) * sampleRate / 1000;
        while (done_ + frameSamples <= due) {
            block();
            done_ += frameSamples;
        }
    }

    Analysis analysis() const {
        std::lock_guard lock(mutex_);
        Analysis a;
        a.seconds = static_cast<double>(rendered_) / sampleRate;
        a.rms = rendered_ ? std::sqrt(sumSquares_ / static_cast<double>(rendered_)) : 0;
        a.loudSeconds = loudBlocks_ * 0.02;
        a.peak = peak_;
        a.pan = loudBlocks_ ? panSum_ / static_cast<double>(loudBlocks_) : 0;
        for (size_t i = 0; i < listen_.size(); ++i) a.toneRms.push_back(blocks_ ? std::sqrt(toneSum_[i] / static_cast<double>(blocks_)) : 0);
        return a;
    }

  private:
    void block() {
        constexpr double twoPi = 6.283185307179586;
        float mic[frameSamples];
        for (int i = 0; i < frameSamples; ++i) {
            mic[i] = toneHz_ > 0 ? amplitude_ * static_cast<float>(std::sin(phase_)) : 0.f;
            phase_ = std::fmod(phase_ + twoPi * toneHz_ / sampleRate, twoPi);
        }
        if (capture_) capture_(mic, frameSamples);
        float out[frameSamples * 2] = {};
        if (render_) render_(out, frameSamples);
        std::lock_guard lock(mutex_);
        double sq = 0, left = 0, right = 0;
        for (int i = 0; i < frameSamples; ++i) {
            const double m = 0.5 * (out[2 * i] + out[2 * i + 1]);
            sq += m * m;
            left += std::abs(out[2 * i]);
            right += std::abs(out[2 * i + 1]);
            peak_ = std::max(peak_, static_cast<double>(std::max(std::abs(out[2 * i]), std::abs(out[2 * i + 1]))));
        }
        sumSquares_ += sq;
        rendered_ += frameSamples;
        if (std::sqrt(sq / frameSamples) > 0.01) {
            ++loudBlocks_;
            panSum_ += (right - left) / (right + left);
        }
        // Goertzel: the amplitude of each listened tone in this block (mono mix).
        for (size_t t = 0; t < listen_.size(); ++t) {
            const double w = twoPi * listen_[t] / sampleRate, c = 2 * std::cos(w);
            double s1 = 0, s2 = 0;
            for (int i = 0; i < frameSamples; ++i) {
                const double s0 = 0.5 * (out[2 * i] + out[2 * i + 1]) + c * s1 - s2;
                s2 = s1;
                s1 = s0;
            }
            const double power = s1 * s1 + s2 * s2 - c * s1 * s2;
            const double amplitude = 2 * std::sqrt(std::max(0.0, power)) / frameSamples;
            toneSum_[t] += amplitude * amplitude / 2;  // as RMS of a sine
        }
        ++blocks_;
    }
    double toneHz_;
    float amplitude_;
    std::vector<double> listen_;
    Capture capture_;
    Render render_;
    bool begun_{};
    Id started_{}, done_{};
    double phase_{};
    mutable std::mutex mutex_;
    double sumSquares_{}, peak_{}, panSum_{};
    Id rendered_{}, loudBlocks_{}, blocks_{};
    std::vector<double> toneSum_;
};

}  // namespace sixm::voice
