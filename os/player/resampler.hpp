#pragma once
// Changes the rate of sound by very little, and by another amount at every call. The clock of a phone and that of
// the chip here never agree, and without this the sound would run empty or pile up after some minutes.
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

class Resampler {
public:
    Resampler() {
        const double pi = std::acos(-1.0);
        for (int p = 0; p <= phases; ++p) {
            double sum = 0;
            for (int k = 0; k < taps; ++k) {
                const double x = k - (taps / 2 - 1) - static_cast<double>(p) / phases, w = x / (taps / 2);
                const double window = std::abs(w) >= 1 ? 0 : bessel(9 * std::sqrt(1 - w * w)) / bessel(9);
                table_[p][k] = static_cast<float>((x == 0 ? 1 : std::sin(pi * x) / (pi * x)) * window);
                sum += table_[p][k];
            }
            for (auto& value : table_[p]) value = static_cast<float>(value / sum);
        }
        clear();
    }
    void clear() {
        // Silence before the first sample, so that it comes out at once.
        waits_.assign((taps / 2 - 1) * 2, 0.0F);
        at_ = 0;
    }
    std::vector<float>& input() { return waits_; }
    // Frames of the input that can still be used.
    double fill() const { return std::max(0.0, static_cast<double>(waits_.size() / 2) - (taps - 1) - at_); }
    // Leaves out the oldest ones.
    void skip(std::size_t frames) { at_ += static_cast<double>(frames); trim(); }
    // Writes up to so many frames, each of them step frames of the input further on. Returns how many.
    int take(float* out, int frames, double step) {
        int done = 0;
        for (; done < frames; ++done) {
            const auto whole = static_cast<std::size_t>(at_);
            if ((whole + taps) * 2 > waits_.size()) break;
            const double place = (at_ - static_cast<double>(whole)) * phases;
            const auto p = static_cast<std::size_t>(place);
            const float mix = static_cast<float>(place - static_cast<double>(p));
            const auto &a = table_[p], &b = table_[p + 1];
            const float* from = waits_.data() + whole * 2;
            float left = 0, right = 0;
            for (int k = 0; k < taps; ++k) {
                const float weight = a[k] + (b[k] - a[k]) * mix;
                left += from[k * 2] * weight;
                right += from[k * 2 + 1] * weight;
            }
            out[done * 2] = left;
            out[done * 2 + 1] = right;
            at_ += step;
        }
        trim();
        return done;
    }

private:
    static constexpr int taps = 64, phases = 256;
    static double bessel(double x) {
        double sum = 1, term = 1;
        for (int i = 1; i < 40; ++i) sum += term *= (x / 2 / i) * (x / 2 / i);
        return sum;
    }
    void trim() {
        const auto gone = std::min(static_cast<std::size_t>(at_), waits_.size() / 2);
        waits_.erase(waits_.begin(), waits_.begin() + static_cast<long>(gone * 2));
        at_ -= static_cast<double>(gone);
    }
    std::array<std::array<float, taps>, phases + 1> table_{};
    std::vector<float> waits_;
    double at_ = 0;
};
