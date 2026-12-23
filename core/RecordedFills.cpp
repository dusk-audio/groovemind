// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "RecordedFills.hpp"
#include "MiniJson.hpp"
#include "PackPath.hpp"

#include <algorithm>
#include <cmath>
#include <tuple>

namespace groovemind
{

namespace
{
// Notes closer than this are one moment: a kick under a snare, or a flam.
constexpr float kTogether = 0.04f;

// Moments something is hit, and how many of those between the beats are where triplets are.
void measureTiming(RecordedFill& fill, const RecordedNote* notes) noexcept
{
    int   moments = 0, straight = 0, triplets = 0;
    float last = -1.0f;
    for (uint32_t i = 0; i < fill.noteCount; ++i)
    {
        const float beat = notes[i].beat;
        if (moments > 0 && beat - last <= kTogether)
            continue;
        ++moments;
        last = beat;
        for (int before = 1; static_cast<float>(before) < fill.beats - 0.5f; ++before)
            if (const float late = beat - (fill.beats - static_cast<float>(before)); late >= -0.05f && late <= 0.10f)
                fill.joinAt = static_cast<uint8_t>(fill.joinAt | (1u << before));
        const float in = beat - std::floor(beat);
        auto near = [in](float at) noexcept { return std::abs(in - at) <= 0.06f; };
        if (near(1.0f / 3.0f) || near(2.0f / 3.0f))
            ++triplets;
        else if (near(0.25f) || near(0.5f) || near(0.75f))
            ++straight;
    }
    fill.strokes  = static_cast<float>(moments) / fill.beats;
    fill.triplets = straight + triplets > 0 ? static_cast<float>(triplets) / static_cast<float>(straight + triplets) : -1.0f;
}

// How far the last `beats` of a fill are from what was asked for, squared. In each direction 1 is as
// far as it goes without anybody taking notice.
float distance(const RecordedFill& fill, float beats, const RecordedFillRequest& r) noexcept
{
    auto square = [](float v) noexcept { return v * v; };
    const float faster = std::log2(static_cast<float>(r.bpm) / fill.bpm);
    return (beats < fill.beats ? 0.5f : 0.0f) // a fill is best from its beginning
         + square((beats - r.beats) / 0.5f)
         + square((fill.busy - r.busy) / 0.25f)
         // Hands have their limit, so a fill can be slowed down further than it can be sped up.
         + square(faster / (faster > 0.0f ? 0.30f : 0.60f))
         + (fill.triplets < 0.0f ? 0.0f : square((fill.triplets - (r.triplets ? 1.0f : 0.0f)) / 0.35f));
}

constexpr float kTooFar    = 4.0f;
constexpr float kSameBeats = 0.26f; // a quarter of a beat off is still the length that was asked for
} // namespace

bool readRecordedFill(const JsonValue& item, RecordedFill& fill, std::vector<RecordedNote>& notes)
{
    fill.beats = item["beats"].asFloat();
    fill.bpm   = item["bpm"].asFloat();
    if (!(fill.beats > 0.0f && fill.beats <= RecordedFill::kMaxBeats) || !(fill.bpm > 0.0f) || !item["notes"].isArray())
        return false;

    const auto&  flat  = item["notes"].asArray();
    const size_t first = notes.size();
    for (size_t i = 0; i + 2 < flat.size(); i += 3)
    {
        const float beat = flat[i].asFloat();
        if (beat >= 0.0f && beat < fill.beats)
            notes.push_back({ beat, std::clamp(flat[i + 2].asFloat() / 127.0f, 0.0f, 1.0f), midiNoteToPiece(flat[i + 1].asInt()) });
    }
    std::stable_sort(notes.begin() + static_cast<std::ptrdiff_t>(first), notes.end(),
                     [](const RecordedNote& a, const RecordedNote& b) { return a.beat < b.beat; });
    fill.firstNote = static_cast<uint32_t>(first);
    fill.noteCount = static_cast<uint32_t>(notes.size() - first);
    if (fill.noteCount > RecordedFill::kMaxNotes)
    {
        notes.resize(first);
        return false;
    }
    return fill.noteCount > 0;
}

bool RecordedFillPool::load(const std::filesystem::path& file, std::string* errorOut)
{
    fills.clear();
    notes.clear();

    JsonValue root;
    if (!MiniJsonParser::parseFile(file, root) || !root["fills"].isArray())
    {
        if (errorOut) *errorOut = "Could not parse fill pool JSON";
        return false;
    }
    for (const auto& item : root["fills"].asArray())
    {
        if (fills.size() == kMaxFills)
            break;
        RecordedFill fill;
        if (!readRecordedFill(item, fill, notes))
            continue;
        const auto first = notes.begin() + fill.firstNote;
        fill.loudest = std::max_element(first, notes.end(), [](const RecordedNote& a, const RecordedNote& b) {
            return a.velocity < b.velocity;
        })->velocity;
        if (fill.loudest <= 0.0f)
        {
            notes.resize(fill.firstNote);
            continue;
        }
        fill.hatFoot = std::any_of(first, notes.end(), [](const RecordedNote& n) { return n.piece == DrumPiece::HiHatPedal; });
        measureTiming(fill, notes.data() + fill.firstNote);
        fills.push_back(fill);
    }
    measure();
    if (fills.empty() && errorOut)
        *errorOut = "Fill pool holds no usable fill";
    return !fills.empty();
}

void RecordedFillPool::add(const RecordedFillPool& other)
{
    for (RecordedFill fill : other.fills)
    {
        if (fills.size() == kMaxFills)
            break;
        const auto first = other.notes.begin() + fill.firstNote;
        fill.firstNote = static_cast<uint32_t>(notes.size());
        notes.insert(notes.end(), first, first + fill.noteCount);
        fills.push_back(fill);
    }
    measure();
}

// Put the fills in an order that only depends on what they are, and place each among the others.
void RecordedFillPool::measure()
{
    auto key = [](const RecordedFill& f) noexcept {
        return std::make_tuple(f.strokes, f.beats, f.bpm, f.noteCount, f.loudest, f.triplets);
    };
    auto notesOf = [this](const RecordedFill& f) { return notes.begin() + static_cast<std::ptrdiff_t>(f.firstNote); };
    std::stable_sort(fills.begin(), fills.end(), [&](const RecordedFill& a, const RecordedFill& b) {
        if (key(a) != key(b))
            return key(a) < key(b);
        return std::lexicographical_compare(notesOf(a), notesOf(a) + a.noteCount, notesOf(b), notesOf(b) + b.noteCount,
                                            [](const RecordedNote& x, const RecordedNote& y) {
                                                return std::tie(x.beat, x.velocity, x.piece) < std::tie(y.beat, y.velocity, y.piece);
                                            });
    });
    for (size_t i = 0; i < fills.size(); ++i)
        fills[i].busy = fills.size() < 2 ? 0.5f : static_cast<float>(i) / static_cast<float>(fills.size() - 1);
}

RecordedFillChoice chooseRecordedFill(const RecordedFillPool& pool, const RecordedFillRequest& request, float draw) noexcept
{
    // Calls visit(index, beats, weight) for all there is to choose from, until it returns true.
    // The weight is 1 for just what was asked for.
    auto each = [&](auto&& visit) noexcept {
        for (size_t i = 0; i < pool.fills.size(); ++i)
        {
            const RecordedFill& fill = pool.fills[i];
            for (int before = 0; before < static_cast<int>(RecordedFill::kMaxBeats); ++before)
            {
                if (before > 0 && ((fill.joinAt >> before) & 1u) == 0u)
                    continue;
                const float beats = before == 0 ? fill.beats : static_cast<float>(before);
                if (beats > request.room + 1e-3f || (request.exact && std::abs(beats - request.beats) > kSameBeats))
                    continue;
                const float far = distance(fill, beats, request);
                if (far <= kTooFar && visit(static_cast<int>(i), beats, std::exp(-far)))
                    return;
            }
        }
    };

    float total = 0.0f;
    each([&](int, float, float weight) noexcept { total += weight; return false; });

    RecordedFillChoice chosen;
    float left = std::clamp(draw, 0.0f, 1.0f) * total;
    each([&](int fill, float beats, float weight) noexcept {
        chosen = { fill, beats };
        return (left -= weight) < 0.0f;
    });
    return chosen;
}

std::filesystem::path fillPoolPath(const std::filesystem::path& packDir, const std::string& name)
{
    if (name.empty() || name.find_first_of("/\\:") != std::string::npos || name.front() == '.')
        return {};
    const auto file = packDir / "fills" / std::filesystem::u8path(name);
    return liesIn(packDir, file) ? file : std::filesystem::path{}; // a link may lead out of it
}

} // namespace groovemind
