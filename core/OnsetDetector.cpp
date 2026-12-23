// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "OnsetDetector.hpp"

#include <algorithm>
#include <cmath>

namespace groovemind
{

namespace
{
constexpr double kFrameSec = 0.043;
constexpr double kHopSec   = 0.005;
constexpr double kLowestHz = 40.0, kHighestHz = 12000.0;
constexpr double kBandsPerOctave = 8.0;

// Loudness grows with the power of a sound to this exponent, so that a doubling takes about 10 dB.
constexpr float kExponent = 0.30f;
constexpr float kSilence  = 3.2e-8f; // power of -75 dB: hiss, nothing to listen to
const float     kNothing  = std::pow(kSilence, kExponent);
constexpr float kFullScaleDb = -20.0f; // brings a loud chord to 0 dB

// In frames.
constexpr int kLag    = 3;  // what a frame is compared with
constexpr int kAhead  = 5;  // a peak tops as many frames before and after it
constexpr int kSettle = 4;  // the attack is over by then
constexpr int kAround = 24; // the usual ups and downs of the sound are measured over these
constexpr int kApart  = 9;  // no two onsets are closer than that
} // namespace

void OnsetDetector::prepare(double sampleRate)
{
    const double rate = std::clamp(sampleRate, 8000.0, 768000.0);
    decimation_ = std::max(1, static_cast<int>(rate / 44100.0 + 0.01));
    const double inner = rate / decimation_;
    size_ = 256;
    while (size_ * 1.4142 < kFrameSec * inner)
        size_ *= 2;
    hop_   = std::max(1, static_cast<int>(std::lround(kHopSec * inner)));
    early_ = static_cast<int>(std::lround(0.54 * size_)) * decimation_;
    delay_ = early_ + (kAhead + 2 * kApart) * hop_ * decimation_;

    const auto n = static_cast<size_t>(size_);
    window_.resize(n);
    cosine_.resize(n / 2);
    sine_.resize(n / 2);
    reversed_.resize(n);
    ringL_.resize(n);
    ringR_.resize(n);
    re_.resize(n);
    im_.resize(n);
    const double turn = 2.0 * 3.14159265358979323846 / size_;
    for (size_t i = 0; i < n; ++i)
        window_[i] = static_cast<float>((1.0 - std::cos(turn * (static_cast<double>(i) + 0.5))) / size_); // a full sine comes out as 1
    for (size_t i = 0; i < n / 2; ++i)
    {
        cosine_[i] = static_cast<float>(std::cos(turn * static_cast<double>(i)));
        sine_[i]   = static_cast<float>(-std::sin(turn * static_cast<double>(i)));
    }
    int bits = 0;
    while ((1 << bits) < size_)
        ++bits;
    for (int i = 0; i < size_; ++i)
    {
        int r = 0;
        for (int b = 0; b < bits; ++b)
            r |= ((i >> b) & 1) << (bits - 1 - b);
        reversed_[static_cast<size_t>(i)] = r;
    }

    // Bands of an eighth of an octave, but no finer than the bins. The first two bins hold what is
    // too low to be music.
    const double bin = inner / size_;
    int from = std::max(2, static_cast<int>(kLowestHz / bin));
    const int end = std::min(size_ / 2 - 1, static_cast<int>(std::min(kHighestHz, 0.45 * inner) / bin));
    bands_ = 0;
    while (from < end && bands_ < kMaxBands)
    {
        edge_[static_cast<size_t>(bands_++)] = from;
        from = std::max(from + 1, static_cast<int>(std::lround(from * std::pow(2.0, 1.0 / kBandsPerOctave))));
    }
    edge_[static_cast<size_t>(bands_)] = std::min(from, end);
    reset();
}

void OnsetDetector::reset() noexcept
{
    std::fill(ringL_.begin(), ringL_.end(), 0.0f);
    std::fill(ringR_.begin(), ringR_.end(), 0.0f);
    for (auto& bands : loudness_)
        bands.fill(0.0f);
    rise_.fill(0.0f);
    seen_    = 0;
    silent_  = size_;
    missing_ = hop_ * decimation_;
    write_   = 0;
    held_    = 0;
    sumL_ = sumR_ = 0.0f;
    frame_   = -1;
    loudest_ = 0.0f;
    waiting_ = false;
    best_    = 0;
}

int OnsetDetector::collect(const float* left, const float* right, int count) noexcept
{
    if (missing_ == 0)
        missing_ = hop_ * decimation_;
    const int   taken = std::min(count, missing_);
    const float scale = 1.0f / static_cast<float>(decimation_);
    for (int i = 0; i < taken; ++i)
    {
        sumL_ += left[i];
        sumR_ += right[i];
        if (++held_ < decimation_)
            continue;
        ringL_[static_cast<size_t>(write_)] = std::isfinite(sumL_) ? sumL_ * scale : 0.0f;
        ringR_[static_cast<size_t>(write_)] = std::isfinite(sumR_) ? sumR_ * scale : 0.0f;
        silent_ = sumL_ == 0.0f && sumR_ == 0.0f ? std::min(silent_ + 1, size_) : 0;
        write_ = (write_ + 1) & (size_ - 1);
        held_  = 0;
        sumL_ = sumR_ = 0.0f;
    }
    missing_ -= taken;
    seen_ += taken;
    return taken;
}

// In place, radix 2.
void OnsetDetector::transform() noexcept
{
    for (int i = 0; i < size_; ++i)
    {
        const int r = reversed_[static_cast<size_t>(i)];
        if (r > i)
        {
            std::swap(re_[static_cast<size_t>(i)], re_[static_cast<size_t>(r)]);
            std::swap(im_[static_cast<size_t>(i)], im_[static_cast<size_t>(r)]);
        }
    }
    float* const re = re_.data();
    float* const im = im_.data();
    for (int half = 1; half < size_; half *= 2)
    {
        const int step = size_ / (2 * half);
        for (int start = 0; start < size_; start += 2 * half)
        {
            for (int k = 0; k < half; ++k)
            {
                const float c = cosine_[static_cast<size_t>(k * step)], s = sine_[static_cast<size_t>(k * step)];
                const int   a = start + k, b = a + half;
                const float x = re[b] * c - im[b] * s, y = re[b] * s + im[b] * c;
                re[b] = re[a] - x;
                im[b] = im[a] - y;
                re[a] += x;
                im[a] += y;
            }
        }
    }
}

void OnsetDetector::spectrum(Bands& loudness) noexcept
{
    if (silent_ >= size_)
    {
        loudness.fill(0.0f);
        return;
    }
    // Left as the real part and right as the imaginary one: both spectra in one go, and bin k plus
    // its mirror image hold the power of the two together.
    for (int i = 0; i < size_; ++i)
    {
        const auto from = static_cast<size_t>((write_ + i) & (size_ - 1));
        re_[static_cast<size_t>(i)] = ringL_[from] * window_[static_cast<size_t>(i)];
        im_[static_cast<size_t>(i)] = ringR_[from] * window_[static_cast<size_t>(i)];
    }
    transform();
    for (int b = 0; b < bands_; ++b)
    {
        float power = 0.0f;
        for (int k = edge_[static_cast<size_t>(b)]; k < edge_[static_cast<size_t>(b) + 1]; ++k)
        {
            const auto i = static_cast<size_t>(k), j = static_cast<size_t>(size_ - k);
            power += re_[i] * re_[i] + im_[i] * im_[i] + re_[j] * re_[j] + im_[j] * im_[j];
        }
        loudness[static_cast<size_t>(b)] = std::pow(0.5f * power + kSilence, kExponent) - kNothing;
    }
}

bool OnsetDetector::analyse(Onset& onset) noexcept
{
    ++frame_;
    Bands& now = loud(frame_);
    spectrum(now);

    // How much louder it got since a moment ago.
    const Bands& then = loud(frame_ - kLag);
    float sum = 0.0f;
    for (int b = 0; b < bands_; ++b)
        sum += std::max(0.0f, now[static_cast<size_t>(b)] - loudestAround(then, b));
    rise(frame_) = sum;

    // A new onset is reported once nothing stronger can turn up right behind it: what comes first may
    // be the scratch of a pick or a grace note.
    bool found = false;
    const int64_t at = frame_ - kAhead;
    if (waiting_ && at - best_ >= kApart)
    {
        onset    = candidate_;
        waiting_ = false;
        found    = true;
    }
    if (at >= 0 && isPeak(at) && (!waiting_ || rise(at) > rise(best_)))
    {
        const float level = loudnessOf(at);
        if (level > 0.0f)
        {
            // The end of the frame, less how long the sound takes to make its mark on it.
            candidate_.sample  = (at + 1) * hop_ * decimation_ - early_;
            candidate_.levelDb = 10.0f / kExponent * std::log10(level) + kFullScaleDb;
            best_    = at;
            waiting_ = true;
        }
    }
    return found;
}

// A peak that nothing around tops and that stands out from what the sound does all the time.
bool OnsetDetector::isPeak(int64_t at) noexcept
{
    const float peak = rise(at);
    loudest_ = std::max(loudest_ * 0.9992f, peak);
    for (int k = 1; k <= kAhead; ++k)
        if (rise(at + k) > peak || rise(at - k) >= peak)
            return false;
    float usual = 0.0f;
    for (int k = -kAround; k <= kAhead; ++k)
        usual += rise(at + k);
    usual /= static_cast<float>(kAround + kAhead + 1);
    return peak >= 0.05f + 1.5f * usual && peak >= 0.03f * loudest_;
}

// The loudness of an onset is that of the bands it is heard in, whatever else goes on.
float OnsetDetector::loudnessOf(int64_t at) noexcept
{
    const Bands& struck = loud(at + kSettle);
    const Bands& rested = loud(at - kSettle);
    float level = 0.0f;
    for (int b = 0; b < bands_; ++b)
    {
        const float after = struck[static_cast<size_t>(b)];
        const float gain  = after - loudestAround(rested, b);
        if (gain > 0.0f)
            level += after * std::min(1.0f, 4.0f * gain / after);
    }
    return level;
}

// Taking the loudest of three bands from a moment ago keeps vibrato quiet.
float OnsetDetector::loudestAround(const Bands& then, int band) const noexcept
{
    const auto i = static_cast<size_t>(band);
    return std::max({ then[i], band > 0 ? then[i - 1] : 0.0f, band + 1 < bands_ ? then[i + 1] : 0.0f });
}

} // namespace groovemind
