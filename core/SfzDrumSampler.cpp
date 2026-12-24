// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "SfzDrumSampler.hpp"
#include "PackPath.hpp"

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
#include <sfizz.h>
#endif

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <fstream>
#include <map>
#include <memory>
#include <sstream>
#include <utility>

namespace groovemind
{

namespace
{
constexpr float kTwoPi = 6.28318530717958647692f;

int64_t clockNs() noexcept
{
    return std::chrono::nanoseconds(std::chrono::steady_clock::now().time_since_epoch()).count();
}

constexpr const char* kBuiltInName = "Built-In Acoustic 4xRR";

// A cymbal or a floor tom rings under everything that is struck after it, on two buses.
constexpr int kKitVoices     = 160;
constexpr int kPreloadFrames = 16384;
// Clean at any host rate. The same while the engine waits for its samples, or a bounce would
// change its sound where it starts to wait.
constexpr int kSampleQuality = 5;
// So far ahead of the clock, a host is bouncing and not playing live.
constexpr double kBounceSeconds = 0.15;
// Far enough ahead to stop for a kit that is still loading. Some hosts play a little ahead too,
// and there a stop would be heard.
constexpr double kWaitForKitSeconds = 0.5;
// How long in all, and how much of that every second of music brings back: a bounce in which the
// kit changes all the time still has to end.
constexpr double kMaxKitPatience    = 15.0;
constexpr double kPatiencePerSecond = 1.5;
// How long the last notes of a replaced kit take to fade.
constexpr float kDepartSeconds = 0.08f;

//                                                   main   kick   snare  hat    toms   ovh    room   perc
constexpr std::array<float, kNumMixerBuses> kBuiltInGain{ 0.50f, 0.45f, 0.45f, 0.40f, 0.50f, 0.40f, 0.27f, 0.50f };

// Tones of the built-in kit (PARAM_KIT).
constexpr int kAcousticTone = 0;
constexpr int kBrushTone    = 1;

// Natural stereo placement from the drummer's seat, by the drum's place in the 3D kit.
float piecePan(DrumPiece piece) noexcept
{
    return std::clamp(getPieceInfo(piece).pos3D.x * 1.15f, -0.75f, 0.75f);
}
float snarePan() noexcept { return piecePan(DrumPiece::Snare); }

inline float nextNoise(uint32_t& state) noexcept
{
    state = state * 1664525u + 1013904223u;
    return static_cast<float>(static_cast<int32_t>(state)) * (1.0f / 2147483648.0f);
}

std::string trimWs(const std::string& s)
{
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

std::string toLowerStr(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return s;
}

// Parse a MIDI note token (either integer 0..127 or note name like C2 / F#1).
bool parseSfzNoteToken(const std::string& token, int& outNote)
{
    const std::string t = trimWs(token);
    if (t.empty()) return false;
    if (std::isdigit(static_cast<unsigned char>(t[0])) || t[0] == '-')
    {
        try
        {
            outNote = std::stoi(t);
            return outNote >= 0 && outNote <= 127;
        }
        catch (...) { return false; }
    }
    static constexpr int kPc[7] = { 9, 11, 0, 2, 4, 5, 7 }; // A B C D E F G
    const char letter = static_cast<char>(std::toupper(static_cast<unsigned char>(t[0])));
    if (letter < 'A' || letter > 'G') return false;
    int semi = kPc[letter - 'A'];
    size_t pos = 1;
    if (pos < t.size() && (t[pos] == '#' || t[pos] == 'b' || t[pos] == 'B'))
    {
        semi += (t[pos] == '#') ? 1 : -1;
        ++pos;
    }
    try
    {
        const int octave = std::stoi(t.substr(pos));
        outNote = (octave + 1) * 12 + semi;
        return outNote >= 0 && outNote <= 127;
    }
    catch (...) { return false; }
}

struct SfzExpandBudget
{
    static constexpr int    kMaxDepth         = 8;
    static constexpr int    kMaxIncludedFiles = 256;
    static constexpr size_t kMaxExpandedBytes = 8u * 1024u * 1024u; // 8 MiB

    int    includedFiles = 0;
    size_t expandedBytes = 0;
    bool   limitExceeded = false;
    std::string error;
    std::vector<std::filesystem::path> activeStack;
    std::filesystem::path packDir; // nothing from outside this folder, if there is one
};

// Recursively expand #include directives and collect #define macros (off-thread)
// with explicit cycle detection, file-count cap, and byte-size budget (CWE-400).
void expandSfzFileRecursive(const std::filesystem::path& filePath,
                            const std::filesystem::path& rootDir,
                            int depth,
                            std::ostringstream& out,
                            std::map<std::string, std::string>& defines,
                            bool& sawOutputOpcode,
                            bool& sawSmDrumsMarker,
                            SfzExpandBudget& budget)
{
    if (budget.limitExceeded)
        return;

    if (depth > SfzExpandBudget::kMaxDepth)
    {
        budget.limitExceeded = true;
        budget.error = "SFZ #include depth limit exceeded";
        return;
    }

    if (budget.includedFiles >= SfzExpandBudget::kMaxIncludedFiles)
    {
        budget.limitExceeded = true;
        budget.error = "SFZ #include total file limit exceeded";
        return;
    }

    std::error_code ec;
    std::filesystem::path canon = std::filesystem::weakly_canonical(filePath, ec);
    if (ec || canon.empty())
        canon = filePath.lexically_normal();

    for (const auto& active : budget.activeStack)
    {
        if (active == canon)
        {
            budget.limitExceeded = true;
            budget.error = "Cyclic SFZ #include detected: " + filePath.filename().u8string();
            return;
        }
    }

    std::error_code statusEc;
    const auto fileStatus = std::filesystem::status(filePath, statusEc);
    if (!std::filesystem::exists(fileStatus))
        return;
    if (!std::filesystem::is_regular_file(fileStatus))
    {
        budget.limitExceeded = true;
        budget.error = "SFZ source is not a regular file: " + filePath.filename().u8string();
        return;
    }

    std::ifstream ifs(filePath);
    if (!ifs.is_open())
        return;

    ++budget.includedFiles;
    budget.activeStack.push_back(canon);
    struct StackPop {
        std::vector<std::filesystem::path>& s;
        ~StackPop() { s.pop_back(); }
    } popGuard{ budget.activeStack };

    std::string line;
    for (;;)
    {
        if (budget.limitExceeded)
            return;

        // Bounded line read: a newline-free source (e.g. /dev/zero or an oversized
        // file) must not allocate beyond the remaining expansion budget.
        line.clear();
        bool sawAny = false;
        char ch = '\0';
        while (ifs.get(ch))
        {
            sawAny = true;
            if (ch == '\n')
                break;
            line.push_back(ch);
            const size_t remaining = (budget.expandedBytes <= SfzExpandBudget::kMaxExpandedBytes)
                ? (SfzExpandBudget::kMaxExpandedBytes - budget.expandedBytes)
                : 0;
            if (line.size() > remaining)
            {
                budget.limitExceeded = true;
                budget.error = "Expanded SFZ size limit exceeded";
                return;
            }
        }
        if (!sawAny)
            break;

        // Strip single-line // comments (preserve URLs/paths safely).
        const size_t cpos = line.find("//");
        const std::string code = (cpos != std::string::npos) ? line.substr(0, cpos) : line;
        const std::string trimmed = trimWs(code);

        if (trimmed.empty())
        {
            out << '\n';
            ++budget.expandedBytes;
            if (budget.expandedBytes > SfzExpandBudget::kMaxExpandedBytes)
            {
                budget.limitExceeded = true;
                budget.error = "Expanded SFZ size limit exceeded";
                return;
            }
            continue;
        }

        const std::string low = toLowerStr(trimmed);
        if (low.find("smdrums") != std::string::npos || low.find("$ri20ekey") != std::string::npos
            || low.find("$hhfootkey") != std::string::npos)
        {
            sawSmDrumsMarker = true;
        }

        // Handle #define $KEY VALUE
        if (trimmed.rfind("#define", 0) == 0)
        {
            std::istringstream iss(trimmed.substr(7));
            std::string name, val;
            if (iss >> name >> val)
                defines[name] = val;
            out << line << '\n';
            budget.expandedBytes += line.size() + 1;
            if (budget.expandedBytes > SfzExpandBudget::kMaxExpandedBytes)
            {
                budget.limitExceeded = true;
                budget.error = "Expanded SFZ size limit exceeded";
                return;
            }
            continue;
        }

        // Handle #include "rel/path.sfz"
        if (trimmed.rfind("#include", 0) == 0)
        {
            const size_t q1 = trimmed.find('"');
            const size_t q2 = (q1 != std::string::npos) ? trimmed.find('"', q1 + 1) : std::string::npos;
            const size_t q3 = (q1 == std::string::npos) ? trimmed.find('\'') : std::string::npos;
            const size_t q4 = (q3 != std::string::npos) ? trimmed.find('\'', q3 + 1) : std::string::npos;
            std::string incRel;
            if (q1 != std::string::npos && q2 != std::string::npos && q2 > q1 + 1)
                incRel = trimmed.substr(q1 + 1, q2 - q1 - 1);
            else if (q3 != std::string::npos && q4 != std::string::npos && q4 > q3 + 1)
                incRel = trimmed.substr(q3 + 1, q4 - q3 - 1);

            if (!incRel.empty())
            {
                std::replace(incRel.begin(), incRel.end(), '\\', '/');
                std::filesystem::path incPath = rootDir / std::filesystem::u8path(incRel);
                std::error_code incEc;
                if (!std::filesystem::is_regular_file(incPath, incEc))
                    incPath = filePath.parent_path() / std::filesystem::u8path(incRel);
                if (!budget.packDir.empty() && std::filesystem::exists(incPath, incEc) && !liesIn(budget.packDir, incPath))
                {
                    budget.limitExceeded = true;
                    budget.error = "SFZ #include leads out of its pack: " + incPath.filename().u8string();
                    return;
                }
                expandSfzFileRecursive(incPath, rootDir, depth + 1, out, defines,
                                       sawOutputOpcode, sawSmDrumsMarker, budget);
                continue;
            }
        }

        // Detect existing output= opcode outside comments.
        const size_t outPos = low.find("output=");
        if (outPos != std::string::npos && (outPos == 0 || std::isspace(static_cast<unsigned char>(low[outPos - 1]))))
            sawOutputOpcode = true;

        out << line << '\n';
        budget.expandedBytes += line.size() + 1;
        if (budget.expandedBytes > SfzExpandBudget::kMaxExpandedBytes)
        {
            budget.limitExceeded = true;
            budget.error = "Expanded SFZ size limit exceeded";
            return;
        }
    }
}

std::string substituteDefines(const std::string& token, const std::map<std::string, std::string>& defines)
{
    auto it = defines.find(token);
    if (it != defines.end())
        return it->second;
    return token;
}

enum class SfzHeaderKind { Other, Global, Master, Group, Region };

// Match an SFZ section header starting at `pos` inside lower-cased text.
bool matchSfzHeaderAt(const std::string& low, size_t pos, SfzHeaderKind& kind, size_t& headerLen)
{
    static constexpr struct { const char* tag; SfzHeaderKind kind; } kHeaders[] = {
        { "<region>",  SfzHeaderKind::Region  },
        { "<group>",   SfzHeaderKind::Group   },
        { "<global>",  SfzHeaderKind::Global  },
        { "<master>",  SfzHeaderKind::Master  },
        { "<control>", SfzHeaderKind::Other   },
        { "<curve>",   SfzHeaderKind::Other   },
        { "<effect>",  SfzHeaderKind::Other   },
    };
    for (const auto& h : kHeaders)
    {
        const size_t len = std::char_traits<char>::length(h.tag);
        if (low.compare(pos, len, h.tag) == 0)
        {
            kind = h.kind;
            headerLen = len;
            return true;
        }
    }
    return false;
}

// Strip // comments line-by-line from a single SFZ header block for safe opcode lookup.
std::string stripLineComments(const std::string& block)
{
    std::string out;
    out.reserve(block.size());
    size_t i = 0;
    while (i < block.size())
    {
        if (block[i] == '/' && i + 1 < block.size() && block[i + 1] == '/')
        {
            while (i < block.size() && block[i] != '\n')
                ++i;
            continue;
        }
        out.push_back(block[i++]);
    }
    return out;
}
} // namespace

SfzPreprocessResult SfzDrumSampler::preprocessDrumSfz(const std::filesystem::path& sfzPath,
                                                      KitKeymap keymapOverride,
                                                      const std::filesystem::path& packDir)
{
    SfzPreprocessResult res{};
    std::ostringstream expanded;
    std::map<std::string, std::string> defines;
    bool sawOutput = false;
    bool sawSmDrums = false;
    SfzExpandBudget budget{};
    budget.packDir = packDir;

    const auto rootDir = sfzPath.parent_path();
    expandSfzFileRecursive(sfzPath, rootDir, 0, expanded, defines, sawOutput, sawSmDrums, budget);

    if (budget.limitExceeded)
    {
        res.limitExceeded = true;
        res.errorMessage  = budget.error;
        return res;
    }

    res.detectedKeymap = (keymapOverride != KitKeymap::Count)
        ? keymapOverride
        : (sawSmDrums ? KitKeymap::SMDrums : KitKeymap::GM);

    const std::string text = expanded.str();
    res.hasRoundRobins = text.find("seq_length=") != std::string::npos || text.find("lorand=") != std::string::npos;
    if (sawOutput)
    {
        res.alreadyMultiOut = true;
        res.hasRoomBus = (text.find("output=6") != std::string::npos);
        res.routedSfzText = text;
        return res;
    }

    // Partition expanded SFZ by <header> boundaries (not line breaks) so both
    // multi-line kits and single-line `<region> ... <region> ...` layouts receive
    // output=<bus> strictly inside each owning <group>/<region> section.
    const std::string lowText = toLowerStr(text);
    struct HeaderSpan { size_t start; size_t headerEnd; SfzHeaderKind kind; };
    std::vector<HeaderSpan> spans;
    {
        bool inComment = false;
        for (size_t i = 0; i < text.size(); ++i)
        {
            if (inComment)
            {
                if (text[i] == '\n') inComment = false;
                continue;
            }
            if (text[i] == '/' && i + 1 < text.size() && text[i + 1] == '/')
            {
                inComment = true;
                ++i;
                continue;
            }
            if (text[i] == '<')
            {
                SfzHeaderKind kind = SfzHeaderKind::Other;
                size_t hlen = 0;
                if (matchSfzHeaderAt(lowText, i, kind, hlen))
                {
                    spans.push_back({ i, i + hlen, kind });
                    i += hlen - 1;
                }
            }
        }
    }

    std::ostringstream routed;
    if (spans.empty())
    {
        routed << text;
    }
    else
    {
        // Resolve key=/lokey= inside one section block to its mixer bus.
        auto resolveSegmentBus = [&](const std::string& segment) -> int
        {
            const std::string code = stripLineComments(segment);
            const std::string low  = toLowerStr(code);
            for (const char* keyTag : { "key=", "lokey=" })
            {
                size_t searchPos = 0;
                while (searchPos < low.size())
                {
                    const size_t pos = low.find(keyTag, searchPos);
                    if (pos == std::string::npos)
                        break;
                    searchPos = pos + 1;
                    if (pos > 0 && !std::isspace(static_cast<unsigned char>(low[pos - 1])) && low[pos - 1] != '>')
                        continue;

                    const size_t valStart = pos + std::char_traits<char>::length(keyTag);
                    size_t valEnd = valStart;
                    while (valEnd < code.size() && !std::isspace(static_cast<unsigned char>(code[valEnd])))
                        ++valEnd;
                    const std::string rawToken = code.substr(valStart, valEnd - valStart);
                    const std::string resolved = substituteDefines(rawToken, defines);
                    int midiNote = -1;
                    if (parseSfzNoteToken(resolved, midiNote))
                    {
                        const DrumPiece piece = midiNoteToPiece(midiNote, res.detectedKeymap);
                        return static_cast<int>(pieceToMixerBus(piece));
                    }
                }
            }
            return -1;
        };

        routed.write(text.data(), static_cast<std::streamsize>(spans[0].start));
        // SFZ scopes inherit opcodes: regions inherit from their <group>, groups
        // inherit from the active <master>, and master inherits from <global>.
        // A new <global> replaces global state and resets master/group state; a
        // new <master> replaces master state (inheriting the active global key)
        // and resets any group scope. Track these separately so keyless regions
        // still reach the right mixer bus.
        int globalBus = -1;
        int masterBus = -1;
        int groupBus  = -1;
        for (size_t s = 0; s < spans.size(); ++s)
        {
            const size_t segStart = spans[s].start;
            const size_t segEnd   = (s + 1 < spans.size()) ? spans[s + 1].start : text.size();
            const std::string seg = text.substr(segStart, segEnd - segStart);

            int injectedBus = -1;
            if (spans[s].kind == SfzHeaderKind::Global)
            {
                globalBus = resolveSegmentBus(seg); // new global replaces global state
                masterBus = -1;
                groupBus  = -1;
            }
            else if (spans[s].kind == SfzHeaderKind::Master)
            {
                const int local = resolveSegmentBus(seg);
                masterBus = (local >= 0) ? local : globalBus; // replaces prior master
                groupBus  = -1;
            }
            else if (spans[s].kind == SfzHeaderKind::Group)
            {
                const int local = resolveSegmentBus(seg);
                groupBus = (local >= 0) ? local : (masterBus >= 0 ? masterBus : globalBus);
                injectedBus = groupBus;
            }
            else if (spans[s].kind == SfzHeaderKind::Region)
            {
                const int local = resolveSegmentBus(seg);
                injectedBus = (local >= 0) ? local
                            : (groupBus >= 0 ? groupBus : (masterBus >= 0 ? masterBus : globalBus));
            }

            if (injectedBus >= 0)
            {
                // Insert output=<bus> immediately after the section header token so it
                // can never be swallowed by a trailing // comment on the region line,
                // and remains inside this section's own header/region block.
                const size_t rest = spans[s].headerEnd - segStart;
                routed.write(seg.data(), static_cast<std::streamsize>(rest));
                routed << " output=" << injectedBus;
                if (rest < seg.size()
                    && !std::isspace(static_cast<unsigned char>(seg[rest])))
                    routed << ' ';
                if (rest < seg.size())
                    routed.write(seg.data() + rest, static_cast<std::streamsize>(seg.size() - rest));
            }
            else
            {
                routed << seg;
            }
        }
    }

    res.alreadyMultiOut = false;
    res.hasRoomBus      = false;
    res.routedSfzText   = routed.str();
    return res;
}

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
namespace
{
// Which notes of a loaded kit play something. sfizz leaves out regions whose sample is missing.
std::bitset<128> playableNotes(sfizz_synth_t* synth)
{
    struct Region
    {
        int  low      = 0;
        int  high     = -1;
        bool onAttack = true;
    } region;
    sfizz_client_t* const client = sfizz_create_client(&region);
    sfizz_set_receive_callback(client, [](void* data, int, const char* path, const char* sig, const sfizz_arg_t* args)
    {
        auto& r = *static_cast<Region*>(data);
        const std::string_view asked(path);
        if (asked.find("/key_range") != std::string_view::npos && std::string_view(sig) == "ii")
        {
            r.low  = args[0].i;
            r.high = args[1].i;
        }
        else if (asked.find("/trigger") != std::string_view::npos && std::string_view(sig) == "s")
            r.onAttack = std::string_view(args[0].s).substr(0, 7) != "release";
    });

    std::bitset<128> notes;
    const int count = sfizz_get_num_regions(synth);
    for (int i = 0; i < count; ++i)
    {
        region = Region{};
        const std::string path = "/region" + std::to_string(i);
        sfizz_send_message(synth, client, 0, (path + "/key_range").c_str(), "", nullptr);
        sfizz_send_message(synth, client, 0, (path + "/trigger").c_str(), "", nullptr);
        if (region.onAttack)
            for (int n = std::max(0, region.low); n <= std::min(127, region.high); ++n)
                notes.set(static_cast<size_t>(n));
    }
    sfizz_delete_client(client);
    return notes;
}

// The drums that come closest to `piece`, best first, for kits that do not have it.
std::array<DrumPiece, 3> standIns(DrumPiece piece) noexcept
{
    using P = DrumPiece;
    switch (piece)
    {
        case P::Snare:          return { P::SnareRimshot, P::Count, P::Count };
        case P::SnareRimshot:   return { P::Snare, P::Count, P::Count };
        case P::SnareSidestick: return { P::SnareRimshot, P::Snare, P::Count };
        case P::HiHatClosed:    return { P::HiHatPedal, P::HiHatOpen, P::Ride };
        case P::HiHatOpen:      return { P::HiHatClosed, P::HiHatPedal, P::Count };
        case P::HiHatPedal:     return { P::HiHatClosed, P::Count, P::Count };
        case P::TomHigh:        return { P::TomMid, P::TomLow, P::TomFloor };
        case P::TomMid:         return { P::TomHigh, P::TomLow, P::TomFloor };
        case P::TomLow:         return { P::TomFloor, P::TomMid, P::TomHigh };
        case P::TomFloor:       return { P::TomLow, P::TomMid, P::TomHigh };
        case P::Crash1:         return { P::Crash2, P::Ride, P::Count };
        case P::Crash2:         return { P::Crash1, P::Ride, P::Count };
        case P::Ride:           return { P::RideBell, P::HiHatClosed, P::Count };
        case P::RideBell:       return { P::Ride, P::HiHatClosed, P::Count };
        default:                return { P::Count, P::Count, P::Count };
    }
}

// The note that plays `piece` in a kit with sounds on `notes`: its own, another one the key map
// gives to the same drum, or a stand-in's. A drum without any of them keeps its own.
uint8_t noteForPiece(DrumPiece piece, KitKeymap map, const std::bitset<128>& notes) noexcept
{
    auto noteOf = [&](DrumPiece p) noexcept
    {
        const int own = pieceToMidiNote(p, map);
        if (notes.test(static_cast<size_t>(own)))
            return own;
        // Every note without a drum of its own counts as percussion, whatever a kit has on it.
        for (int n = 0; p != DrumPiece::AuxPerc && n < 128; ++n)
            if (notes.test(static_cast<size_t>(n)) && midiNoteToPiece(n, map) == p)
                return n;
        return -1;
    };
    int note = noteOf(piece);
    for (const DrumPiece other : standIns(piece))
        if (note < 0 && other != DrumPiece::Count)
            note = noteOf(other);
    return note >= 0 ? static_cast<uint8_t>(note) : pieceToMidiNote(piece, map);
}

// Every sound of a kit comes through here. A damaged recording can hold values that are no numbers.
// One of them would stay in the mixer's filters for good, and in the level a kit is given.
void renderKit(sfizz_synth_t* synth, float** chans, int numFrames) noexcept
{
    sfizz_render_block(synth, chans, kNumMixerBuses * 2, numFrames);
    for (int c = 0; c < kNumMixerBuses * 2; ++c)
        for (int n = 0; n < numFrames; ++n)
            if (!std::isfinite(chans[c][n]))
                chans[c][n] = 0.0f;
}

struct KitLevel
{
    float volumeDb  = 0.0f; // brings the kit's backbeat to where every kit has it
    float sweepGain = 1.0f; // fits GrooveMind's own sweeps and swirls to the kit's snare
};

// SFZ kits come at any level, and their backbeat says which.
KitLevel measureKit(sfizz_synth_t* synth, int snareNote, bool brushes, double sampleRate, int blockSize)
{
    constexpr float kBackbeat  = 0.66f;
    const double    backbeatDb = brushes ? -25.0 : -22.3; // of its first 0.3 s, both channels together
    std::array<std::vector<float>, kNumMixerBuses * 2> buses;
    std::array<float*, kNumMixerBuses * 2> chans{};
    for (size_t c = 0; c < buses.size(); ++c)
    {
        buses[c].assign(static_cast<size_t>(blockSize), 0.0f);
        chans[c] = buses[c].data();
    }
    std::vector<float> unused(static_cast<size_t>(blockSize), 0.0f);

    sfizz_set_volume(synth, 0.0f);
    sfizz_enable_freewheeling(synth);
    sfizz_send_hd_note_on(synth, 0, snareNote, kBackbeat);
    BrushKit brush;
    brush.prepare(sampleRate);
    brush.strike(DrumPiece::Snare, kBackbeat, false, 0, 0.0f, 0.0f, 0);

    // Brushes are over sooner than a snare: the two are compared by how they start.
    const int startFrames = static_cast<int>(0.06 * sampleRate);
    const int allFrames   = static_cast<int>(0.30 * sampleRate);
    double kitStart = 0.0, kitAll = 0.0, brushStart = 0.0;
    for (int done = 0; done < allFrames; done += blockSize)
    {
        for (auto& b : buses)
            std::fill(b.begin(), b.end(), 0.0f);
        renderKit(synth, chans.data(), blockSize);
        const int frames = std::min(blockSize, allFrames - done);
        for (int n = 0; n < frames; ++n)
        {
            float l = 0.0f, r = 0.0f;
            for (size_t c = 0; c < buses.size(); c += 2)
            {
                l += buses[c][static_cast<size_t>(n)];
                r += buses[c + 1][static_cast<size_t>(n)];
            }
            const double energy = static_cast<double>(l * l + r * r);
            kitAll += energy;
            if (done + n < startFrames)
                kitStart += energy;
        }
        if (done >= startFrames)
            continue;
        for (auto& b : buses)
            std::fill(b.begin(), b.end(), 0.0f);
        brush.render(chans.data(), chans.data() + kNumMixerBuses, unused.data(), unused.data(), blockSize);
        for (int n = 0; n < std::min(blockSize, startFrames - done); ++n)
        {
            const float l = buses[BUS_SNARE][static_cast<size_t>(n)];
            const float r = buses[kNumMixerBuses + BUS_SNARE][static_cast<size_t>(n)];
            brushStart += static_cast<double>(l * l + r * r);
        }
    }
    sfizz_all_sound_off(synth);

    KitLevel level;
    if (kitAll < 1.0e-9 || kitStart < 1.0e-9 || brushStart < 1.0e-9)
        return level;
    level.volumeDb  = static_cast<float>(std::clamp(backbeatDb - 10.0 * std::log10(kitAll / allFrames), -18.0, 18.0));
    level.sweepGain = std::clamp(static_cast<float>(std::sqrt(kitStart / brushStart))
                                     * std::pow(10.0f, 0.05f * level.volumeDb), 0.1f, 4.0f);
    sfizz_set_volume(synth, level.volumeDb);
    return level;
}

bool namedAfterBrushes(const std::filesystem::path& sfzPath)
{
    return toLowerStr(sfzPath.stem().u8string()).find("brush") != std::string::npos
        || toLowerStr(sfzPath.parent_path().filename().u8string()).find("brush") != std::string::npos;
}
} // namespace

struct SfzDrumSampler::LoadedKit
{
    sfizz_synth_t* synth       = nullptr;
    KitKeymap      keymap      = KitKeymap::GM;
    bool           hasRoomBus  = false;
    bool           hasRepeats  = false; // several recordings of one stroke, played in turn
    bool           autoRouted  = false;
    int            regionCount = 0;
    float          sweepGain   = 1.0f; // fits sweeps and swirls to the kit's own snare
    std::array<uint8_t, kNumDrumPieces> notes{}; // what plays each drum

    // Once replaced: how loud its last notes still are.
    bool              departs = false;
    float             fade    = 1.0f;
    std::atomic<bool> faded{ false };

    LoadedKit() = default;
    ~LoadedKit()
    {
        if (synth != nullptr)
            sfizz_free(synth);
    }
    LoadedKit(const LoadedKit&) = delete;
    LoadedKit& operator=(const LoadedKit&) = delete;
};
#endif

SfzDrumSampler::SfzDrumSampler()
{
    busCompGain_.fill(1.0f);
    reset();
}

SfzDrumSampler::~SfzDrumSampler()
{
    {
        std::lock_guard<std::mutex> lock(kitStateMutex_);
        supersedeLoadsLocked();
        workerStop_ = true;
    }
    workerCv_.notify_all();
    if (loaderThread_.joinable())
        loaderThread_.join();
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    delete activeKit_.exchange(nullptr);
#endif
}

void SfzDrumSampler::prepare(double sampleRate, int maxBlockSize)
{
    const double sr = std::clamp(sampleRate, 8000.0, 192000.0);
    const int    bs = std::clamp(maxBlockSize, 32, 8192);

    {
        // Under the kit lock so that a load finishing right now either is updated here or
        // sees the new values when it activates its kit.
        std::lock_guard<std::mutex> lock(kitStateMutex_);
        sampleRate_.store(sr, std::memory_order_release);
        maxBlockSize_.store(bs, std::memory_order_release);
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
        if (LoadedKit* const kit = activeKit_.load())
        {
            sfizz_set_sample_rate(kit->synth, static_cast<float>(sr));
            sfizz_set_samples_per_block(kit->synth, bs);
        }
        departingBuf_.assign(static_cast<size_t>(bs) * kNumMixerBuses * 2, 0.0f);
#endif
    }

    // Delay lengths of the synthetic room, prime-ish at 48 kHz.
    static constexpr float kRoomFrames[4] = { 521.0f, 769.0f, 1093.0f, 1481.0f };
    for (size_t k = 0; k < roomLen_.size(); ++k)
        roomLen_[k] = std::clamp(static_cast<int>(kRoomFrames[k] * static_cast<float>(sr) / 48000.0f), 64, kRoomBufSize - 2);

    kitPatience_ = kMaxKitPatience;
    brush_.prepare(sr);
    sweepL_.assign(static_cast<size_t>(bs), 0.0f);
    sweepR_.assign(static_cast<size_t>(bs), 0.0f);
    reset();
}

void SfzDrumSampler::reset() noexcept
{
    brush_.reset();
    sampleClock_ = 0;
    for (auto& h : pieceHistory_)
    {
        h.lastSamplePos      = -100000;
        h.lastVelocity       = 0.0f;
        h.lastVelBin         = -1;
        h.consecutiveSameBin = 0;
        h.rrCounter          = 0;
    }
    busCompGain_.fill(1.0f);

    kickSubLpL_        = 0.0f;
    kickSubLpR_        = 0.0f;
    kickDuckEnv_       = 1.0f;
    snareRestrikeEnv_  = 1.0f;
    tomRestrikeEnv_    = 1.0f;
    hiHatChokeGain_    = 1.0f;
    cymbalWashEnergy_  = 0.0f;
    snareWireSympathy_ = 0.0f;

    washBufL_.fill(0.0f);
    washBufR_.fill(0.0f);
    washWriteIdx_ = 0;

    for (auto& line : roomDelay_)
        line.fill(0.0f);
    roomWriteIdx_.fill(0);
    roomLpState_.fill(0.0f);

    for (auto& v : synthVoices_)
        v.active = false;

    accumEventCount_ = 0;

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    // The active kit may be swapped at any time, so any sounding SFZ voices are
    // silenced by the next render, which holds on to the kit it works with.
    queuedHitCount_ = 0;
    pendingSynthSilence_.store(true, std::memory_order_release);
    pendingDepartSilence_.store(true, std::memory_order_release);
#endif
    telemetryActiveVoices_.store(0, std::memory_order_relaxed);
    telemetryCymbalWash_.store(0.0f, std::memory_order_relaxed);
}

bool SfzDrumSampler::loadSfzFileSync(const std::filesystem::path& sfzPath,
                                     KitKeymap keymapOverride,
                                     std::string* errorOut)
{
    uint64_t gen = 0;
    {
        std::lock_guard<std::mutex> lock(kitStateMutex_);
        gen = supersedeLoadsLocked();
    }
    return loadSfzFileInternal(sfzPath, keymapOverride, gen, false, errorOut);
}

bool SfzDrumSampler::loadSfzFileInternal(const std::filesystem::path& sfzPath,
                                         KitKeymap keymapOverride,
                                         uint64_t expectedGen,
                                         bool enforceGen,
                                         std::string* errorOut,
                                         int stockKitIndex,
                                         const std::filesystem::path& packDir)
{
    const auto fail = [&](const std::string& err) -> bool
    {
        if (errorOut) *errorOut = err;
        std::lock_guard<std::mutex> lock(kitStateMutex_);
        // After a newer request, the loading state and what is persisted belong to that one.
        if (loadGeneration_.load(std::memory_order_acquire) == expectedGen)
        {
            lastError_ = err;
            ++failedLoads_;
            dropRequestLocked();
        }
        return false;
    };

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    std::error_code ec;
    if (!std::filesystem::is_regular_file(sfzPath, ec))
        return fail("SFZ file not found: " + sfzPath.u8string());

    const std::string pathUtf8 = sfzPath.u8string();
    const auto prep = preprocessDrumSfz(sfzPath, keymapOverride, packDir);
    if (prep.limitExceeded)
        return fail(!prep.errorMessage.empty() ? prep.errorMessage : "SFZ preprocessing limit exceeded");

    if (enforceGen && loadGeneration_.load(std::memory_order_acquire) != expectedGen)
        return false;

    auto fresh = std::make_unique<LoadedKit>();
    fresh->synth = sfizz_create_synth();
    if (fresh->synth == nullptr)
        return fail("Failed to initialize dusk-fizz synth");

    const double configuredSr = sampleRate_.load(std::memory_order_acquire);
    const int    configuredBs = maxBlockSize_.load(std::memory_order_acquire);
    sfizz_set_sample_rate(fresh->synth, static_cast<float>(configuredSr));
    sfizz_set_samples_per_block(fresh->synth, configuredBs);
    sfizz_set_num_voices(fresh->synth, kKitVoices);
    // The start of every sample stays in memory; the rest is read from disk while it plays.
    sfizz_set_preload_size(fresh->synth, static_cast<unsigned int>(kPreloadFrames));
    sfizz_set_sample_quality(fresh->synth, SFIZZ_PROCESS_LIVE, kSampleQuality);
    sfizz_set_sample_quality(fresh->synth, SFIZZ_PROCESS_FREEWHEELING, kSampleQuality);

    bool ok = false;
    if (prep.alreadyMultiOut)
    {
        ok = sfizz_load_file(fresh->synth, pathUtf8.c_str());
    }
    else
    {
        ok = sfizz_load_string(fresh->synth, pathUtf8.c_str(), prep.routedSfzText.c_str());
        if (ok && sfizz_get_num_regions(fresh->synth) > 0)
            fresh->autoRouted = true;
        else
            ok = sfizz_load_file(fresh->synth, pathUtf8.c_str());
    }

    fresh->keymap      = prep.detectedKeymap;
    fresh->hasRoomBus  = prep.hasRoomBus;
    fresh->hasRepeats  = prep.hasRoundRobins;
    fresh->regionCount = ok ? sfizz_get_num_regions(fresh->synth) : 0;
    if (fresh->regionCount <= 0)
        return fail(prep.routedSfzText.find("sample=") != std::string::npos
                    ? "None of the samples named in " + sfzPath.filename().u8string() + " could be found"
                    : "No playable SFZ regions found in " + sfzPath.filename().u8string());

    const std::bitset<128> covered = playableNotes(fresh->synth);
    for (const auto& info : kDrumPieceInfo)
        fresh->notes[static_cast<size_t>(info.piece)] = noteForPiece(info.piece, fresh->keymap, covered);
    fresh->sweepGain = measureKit(fresh->synth, fresh->notes[static_cast<size_t>(DrumPiece::Snare)],
                                  namedAfterBrushes(sfzPath), configuredSr, configuredBs).sweepGain;

    std::string label = sfzPath.stem().u8string();
    std::replace(label.begin(), label.end(), '_', ' ');

    LoadedKit* previous = nullptr;
    {
        std::lock_guard<std::mutex> lock(kitStateMutex_);
        const bool isNewest = (loadGeneration_.load(std::memory_order_acquire) == expectedGen);
        if (enforceGen && !isNewest)
            return false;
        if (stockKitIndex >= 0 && ownKit_.load(std::memory_order_relaxed))
            return false;

        // prepare() may have run since the synth was configured.
        const double curSr = sampleRate_.load(std::memory_order_acquire);
        const int    curBs = maxBlockSize_.load(std::memory_order_acquire);
        if (curSr != configuredSr)
            sfizz_set_sample_rate(fresh->synth, static_cast<float>(curSr));
        if (curBs != configuredBs)
            sfizz_set_samples_per_block(fresh->synth, curBs);

        // Every kit that becomes active is also what gets reported and settled on, even when
        // a newer request is already loading; that one then has it to fall back to.
        // A stock kit is none of that: the project names it by its parameters.
        loadedKitName_ = std::move(label);
        settledStock_  = stockKitIndex;
        if (stockKitIndex >= 0)
        {
            loadedKitPath_.clear();
        }
        else
        {
            loadedKitPath_ = pathUtf8;
            settledKit_    = { pathUtf8, keymapOverride };
            ownKit_.store(true, std::memory_order_relaxed);
        }
        lastError_.clear();
        if (isNewest)
            loadingInProgress_ = false;
        const bool ownNotes = stockKitIndex >= 0 && settledKit_.keymapOverride != KitKeymap::Count;
        activeKeymap_.store(static_cast<int>(ownNotes ? settledKit_.keymapOverride : fresh->keymap), std::memory_order_relaxed);
        sfzBrushKit_.store(namedAfterBrushes(sfzPath), std::memory_order_relaxed);
        previous = swapKitLocked(fresh.release());
    }
    retireKit(previous);
    return true;
#else
    (void)sfzPath;
    (void)keymapOverride;
    (void)enforceGen;
    return fail("dusk-fizz SFZ backend was not enabled in this build");
#endif
}

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
SfzDrumSampler::LoadedKit* SfzDrumSampler::beginKitRender() noexcept
{
    // Announce first, then check that the kit is still active. Both sides are sequentially
    // consistent: either this sees the swap and moves on to the new kit, or retireKit()
    // sees the announcement and waits.
    LoadedKit* kit = activeKit_.load();
    for (;;)
    {
        renderingKit_.store(kit);
        LoadedKit* const current = activeKit_.load();
        if (current == kit)
            return kit;
        kit = current;
    }
}

SfzDrumSampler::LoadedKit* SfzDrumSampler::swapKitLocked(LoadedKit* fresh) noexcept
{
    // Its last notes fade if anybody is listening and no other kit is just doing the same.
    // That is settled before the swap: the very next block may be the first of the fade.
    LoadedKit* const previous = activeKit_.load();
    if (previous != nullptr)
    {
        LoadedKit* none = nullptr;
        previous->departs = clockNs() - lastRender_.load(std::memory_order_relaxed) < 100'000'000
                         && departingKit_.compare_exchange_strong(none, previous);
    }
    activeKit_.store(fresh);
    return previous;
}

void SfzDrumSampler::retireKit(LoadedKit* kit) noexcept
{
    if (kit == nullptr)
        return;
    // At most the rest of one audio block.
    while (renderingKit_.load() == kit)
        std::this_thread::sleep_for(std::chrono::microseconds(100));
    if (kit->departs)
    {
        // Until it has faded, or not much longer than that if the audio has stopped.
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(250);
        while (!kit->faded.load() && std::chrono::steady_clock::now() < deadline)
            std::this_thread::sleep_for(std::chrono::milliseconds(1));
        departingKit_.store(nullptr); // nobody but this thread takes it out
        while (fadingKit_.load() == kit)
            std::this_thread::sleep_for(std::chrono::microseconds(100));
    }
    delete kit;
}

SfzDrumSampler::LoadedKit* SfzDrumSampler::holdDepartingKit() noexcept
{
    // As in beginKitRender(). The kit stays in its place meanwhile, or another one could take it.
    LoadedKit* const kit = departingKit_.load();
    if (kit != nullptr)
    {
        fadingKit_.store(kit);
        if (departingKit_.load() == kit)
            return kit;
        fadingKit_.store(nullptr);
    }
    return nullptr;
}

void SfzDrumSampler::renderDepartingKit(const LoadedKit* justRendered,
                                        float* const busL[kNumMixerBuses],
                                        float* const busR[kNumMixerBuses],
                                        int numFrames) noexcept
{
    LoadedKit* const kit = holdDepartingKit();
    if (kit == nullptr)
        return;
    const auto frames = static_cast<size_t>(numFrames);
    // It may still have been the active one when this block began.
    if (kit != justRendered && !kit->faded.load() && departingBuf_.size() >= frames * kNumMixerBuses * 2)
    {
        float* chans[kNumMixerBuses * 2];
        for (size_t c = 0; c < static_cast<size_t>(kNumMixerBuses) * 2; ++c)
            chans[c] = departingBuf_.data() + c * frames;
        renderKit(kit->synth, chans, numFrames);

        const float step = 1.0f / (kDepartSeconds * static_cast<float>(sampleRate_.load(std::memory_order_relaxed)));
        for (int b = 0; b < kNumMixerBuses; ++b)
        {
            float fade = kit->fade;
            for (size_t n = 0; n < frames; ++n)
            {
                fade = std::max(0.0f, fade - step);
                busL[b][n] += chans[b * 2 + 0][n] * fade * fade;
                busR[b][n] += chans[b * 2 + 1][n] * fade * fade;
            }
        }
        kit->fade = std::max(0.0f, kit->fade - step * static_cast<float>(numFrames));
        if (kit->fade <= 0.0f)
            kit->faded.store(true);
    }
    fadingKit_.store(nullptr);
}
#endif

void SfzDrumSampler::workerLoop()
{
    // The audio thread only leaves its wish for a stock kit; it does not wake anybody up.
    constexpr auto kStockLook = std::chrono::milliseconds(20);
    std::unique_lock<std::mutex> lock(kitStateMutex_);
    for (;;)
    {
        const auto due = [this]() { return workerStop_ || hasPendingLoad_ || stockChangeDueLocked(); };
        if (stockPaths_.empty() || ownKit_.load(std::memory_order_relaxed))
            workerCv_.wait(lock, [&]() { return due() || (!stockPaths_.empty() && !ownKit_.load(std::memory_order_relaxed)); });
        else
            workerCv_.wait_for(lock, kStockLook, due);
        if (workerStop_)
            return;
        if (!hasPendingLoad_)
        {
            if (stockChangeDueLocked())
                changeStockKit(lock);
            continue;
        }
        hasPendingLoad_ = false;
        const KitReference kit = requestedKit_;
        const uint64_t gen = loadGeneration_.load(std::memory_order_acquire);

        lock.unlock();
        loadSfzFileInternal(std::filesystem::u8path(kit.path), kit.keymapOverride, gen, true, nullptr);
        lock.lock();
        settledCv_.notify_all();
    }
}

bool SfzDrumSampler::stockChangeDueLocked() const noexcept
{
    const int wanted = wantedStock_.load(std::memory_order_relaxed);
    return !stockPaths_.empty() && !ownKit_.load(std::memory_order_relaxed)
        && wanted >= 0 && wanted < static_cast<int>(stockPaths_.size()) && wanted != settledStock_;
}

// Loader thread. Lets go of `lock` while it loads.
void SfzDrumSampler::changeStockKit(std::unique_lock<std::mutex>& lock)
{
    const int      kit = wantedStock_.load(std::memory_order_relaxed);
    const auto     path = stockPaths_[static_cast<size_t>(kit)];
    const auto     pack = stockPack_;
    const uint64_t gen  = loadGeneration_.load(std::memory_order_acquire);
    loadingStock_ = true;
    lock.unlock();
    const bool loaded = !path.empty() && loadSfzFileInternal(path, KitKeymap::Count, gen, true, nullptr, kit, pack);
    lock.lock();
    loadingStock_ = false;
    if (static_cast<size_t>(kit) >= stockPaths_.size() || stockPaths_[static_cast<size_t>(kit)] != path)
    {
        settledStock_ = -1; // somewhere else by now
    }
    else if (!loaded && !ownKit_.load(std::memory_order_relaxed) && loadGeneration_.load(std::memory_order_acquire) == gen)
    {
        // Not installed, or damaged: the built-in kit stands in, and nobody tries again.
        settledStock_  = kit;
        loadedKitName_ = kBuiltInName;
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
        LoadedKit* const previous = swapKitLocked(nullptr);
        lock.unlock();
        retireKit(previous);
        lock.lock();
#endif
    }
    settledCv_.notify_all();
}

void SfzDrumSampler::setStockKits(std::vector<std::filesystem::path> sfzPaths, const std::filesystem::path& packDir)
{
    if (std::all_of(sfzPaths.begin(), sfzPaths.end(), [](const auto& p) { return p.empty(); }))
        sfzPaths.clear();
    std::lock_guard<std::mutex> lock(kitStateMutex_);
    if (sfzPaths == stockPaths_ && packDir == stockPack_)
        return;
    stockPack_    = packDir;
    stockPaths_   = std::move(sfzPaths);
    settledStock_ = -1;
    if (!stockPaths_.empty() && !loaderThread_.joinable())
        loaderThread_ = std::thread(&SfzDrumSampler::workerLoop, this);
    workerCv_.notify_one();
}

bool SfzDrumSampler::waitForKit(std::chrono::milliseconds patience)
{
    std::unique_lock<std::mutex> lock(kitStateMutex_);
    const auto settled = [this]() { return !loadingInProgress_ && !loadingStock_ && !stockChangeDueLocked(); };
    if (settled())
        return true;
    workerCv_.notify_one();
    return settledCv_.wait_for(lock, patience, settled);
}

// Ends the async load under way, if any, without its kit: it failed or was superseded.
void SfzDrumSampler::dropRequestLocked() noexcept
{
    if (loadingInProgress_ && requestIsProjectRestore_)
        settledKit_ = std::move(requestedKit_);
    hasPendingLoad_    = false;
    loadingInProgress_ = false;
    ownKit_.store(!loadedKitPath_.empty(), std::memory_order_relaxed);
}

uint64_t SfzDrumSampler::supersedeLoadsLocked() noexcept
{
    dropRequestLocked();
    return loadGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
}

void SfzDrumSampler::requestKitLocked(KitReference kit, bool isProjectRestore)
{
    // Non-blocking replacement handoff onto a persistent background worker:
    // selecting Kit B while Kit A is loading never joins/blocks the caller.
    if (!loaderThread_.joinable())
        loaderThread_ = std::thread(&SfzDrumSampler::workerLoop, this);
    supersedeLoadsLocked();
    requestedKit_            = std::move(kit);
    requestIsProjectRestore_ = isProjectRestore;
    loadingInProgress_       = true;
    hasPendingLoad_          = true;
    ownKit_.store(true, std::memory_order_relaxed);
    workerCv_.notify_one();
}

void SfzDrumSampler::loadSfzFileAsync(const std::filesystem::path& sfzPath, KitKeymap keymapOverride)
{
    std::lock_guard<std::mutex> lock(kitStateMutex_);
    requestKitLocked({ sfzPath.u8string(), keymapOverride }, false);
}

void SfzDrumSampler::restoreKitPath(const std::filesystem::path& sfzPath)
{
    if (sfzPath.empty())
    {
        unloadSfzKit();
        return;
    }
    std::lock_guard<std::mutex> lock(kitStateMutex_);
    requestKitLocked({ sfzPath.u8string(), persistedKitLocked().keymapOverride }, true);
}

void SfzDrumSampler::restoreKeymapOverride(KitKeymap keymapOverride)
{
    std::lock_guard<std::mutex> lock(kitStateMutex_);
    if (keymapOverride != KitKeymap::Count && loadedKitPath_.empty())
        activeKeymap_.store(static_cast<int>(keymapOverride), std::memory_order_relaxed);

    KitReference kit = persistedKitLocked();
    if (kit.keymapOverride == keymapOverride)
        return;
    kit.keymapOverride = keymapOverride;
    // The SFZ routing depends on the keymap, so the kit has to be loaded again. If it was
    // still loading, the new request stands in for that one and keeps its kind.
    if (kit.path.empty())
        settledKit_ = std::move(kit);
    else
        requestKitLocked(std::move(kit), !loadingInProgress_ || requestIsProjectRestore_);
}

void SfzDrumSampler::unloadSfzKit()
{
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    LoadedKit* previous = nullptr;
#endif
    {
        std::lock_guard<std::mutex> lock(kitStateMutex_);
        supersedeLoadsLocked(); // cancels any pending or in-flight load without waiting for it
        settledKit_.path.clear();
        if (settledKit_.keymapOverride != KitKeymap::Count)
            activeKeymap_.store(static_cast<int>(settledKit_.keymapOverride), std::memory_order_relaxed);
        loadedKitPath_.clear();
        lastError_.clear();
        if (ownKit_.exchange(false, std::memory_order_relaxed))
            settledStock_ = -1;
        if (!stockPaths_.empty())
        {
            workerCv_.notify_one(); // plays on until the stock kit is there
            return;
        }
        loadedKitName_ = kBuiltInName;
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
        previous = swapKitLocked(nullptr);
#endif
    }
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    retireKit(previous);
#endif
}

std::string SfzDrumSampler::getPersistedKitPath() const
{
    std::lock_guard<std::mutex> lock(kitStateMutex_);
    return persistedKitLocked().path;
}

KitKeymap SfzDrumSampler::getPersistedKeymapOverride() const
{
    std::lock_guard<std::mutex> lock(kitStateMutex_);
    return persistedKitLocked().keymapOverride;
}

SfzDrumSampler::DynamicDecision SfzDrumSampler::computeDynamicLayer(
    DrumPiece piece, float velocity, Limb limb, int delaySamples) noexcept
{
    DynamicDecision out{};
    const float clampedVel = std::clamp(velocity, 0.04f, 1.0f);
    auto& hist = pieceHistory_[static_cast<size_t>(piece)];

    const int64_t nowSample = sampleClock_ + static_cast<int64_t>(std::max(0, delaySamples));
    const double dtSec = static_cast<double>(nowSample - hist.lastSamplePos)
                       / std::max(8000.0, sampleRate_.load(std::memory_order_relaxed));

    const int velBin = std::clamp(static_cast<int>(clampedVel * 8.0f), 0, 7);
    const bool rapidRepeat = (dtSec < 0.35 && velBin == hist.lastVelBin);

    if (rapidRepeat)
        hist.consecutiveSameBin = std::min(hist.consecutiveSameBin + 1, 16);
    else
        hist.consecutiveSameBin = 0;

    // Anti-repeat 4-way round-robin stepping.
    hist.rrCounter = (hist.rrCounter + 1) & 3;
    out.roundRobin = hist.rrCounter;

    const float dynAmt = dynamicScalingAmt_.load(std::memory_order_relaxed);

    // Compute dynamic velocity-layer nudge + inverse compensating gain scaling
    // so rapid consecutive strikes sample neighboring timbre layers without
    // losing intended loudness or creating machine-gunning!
    float nudge = 0.0f;
    if (dynAmt > 0.01f)
    {
        const float handSign = (limb == Limb::LeftHand) ? -1.0f : 1.0f;
        const float parity = ((hist.rrCounter & 1) == 0) ? 1.0f : -1.0f;

        if (hist.consecutiveSameBin > 0)
        {
            // Progressively widen layer traversal on fast rolls/fills.
            const float spread = std::min(0.11f, 0.04f + 0.022f * static_cast<float>(hist.consecutiveSameBin));
            nudge = parity * spread * dynAmt;
        }
        else
        {
            nudge = handSign * 0.025f * dynAmt;
        }

        out.pitchCents = (parity * 5.0f + handSign * 3.5f) * dynAmt
                       + static_cast<float>(hist.consecutiveSameBin) * 0.8f * parity * dynAmt;
    }

    out.triggeredVel = std::clamp(clampedVel + nudge, 0.04f, 1.0f);
    // Compensate output gain smoothly toward the intended dynamic level.
    out.compensatingGain = std::clamp(clampedVel / std::max(0.04f, out.triggeredVel), 0.78f, 1.28f);

    hist.lastSamplePos = nowSample;
    hist.lastVelocity  = clampedVel;
    hist.lastVelBin    = velBin;

    telemetryLastRR_.store(out.roundRobin, std::memory_order_relaxed);
    telemetryLastScale_.store(out.compensatingGain, std::memory_order_relaxed);
    return out;
}

void SfzDrumSampler::triggerHit(DrumPiece piece, float velocity, Limb limb, int delaySamples,
                                float lengthSec, bool offHand) noexcept
{
    const float clampedVel = std::clamp(velocity, 0.02f, 1.0f);
    const int safeDelay = std::clamp(delaySamples, 0, std::max(0, maxBlockSize_.load(std::memory_order_relaxed) - 1));

    if (piece == DrumPiece::BrushSweep || isSustained(piece))
    {
        brush_.sweep(clampedVel, lengthSec > 0.0f ? lengthSec : isSustained(piece) ? 0.9f : 0.3f, snarePan(), safeDelay);
        return;
    }
    const DynamicDecision dyn = computeDynamicLayer(piece, clampedVel, limb, safeDelay);

    // Defer bus gain scaling & drum-type accumulation envelope updates to the exact
    // scheduled sample offset `safeDelay` inside applyDrumAccumulation().
    if (accumEventCount_ < kMaxAccumEvents)
    {
        auto& ae = accumEvents_[static_cast<size_t>(accumEventCount_++)];
        ae.delay    = safeDelay;
        ae.piece    = piece;
        ae.velocity = clampedVel;
        ae.compGain = dyn.compensatingGain;
    }

    const QueuedHit hit{ safeDelay, piece, clampedVel, offHand, dyn };
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    // Which kit plays this hit, SFZ or built-in, is only known once the block renders.
    if (queuedHitCount_ < kMaxQueuedHits)
        queuedHits_[static_cast<size_t>(queuedHitCount_++)] = hit;
#else
    playBuiltIn(hit);
#endif
}

void SfzDrumSampler::setSwirl(const SwirlSpan* spans, int count, double beat, double beatsPerSample) noexcept
{
    brush_.setSwirl(spans, count, beat, beatsPerSample, snarePan());
}

bool SfzDrumSampler::isBrushKit() const noexcept
{
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    if (activeKit_.load(std::memory_order_acquire) != nullptr)
        return sfzBrushKit_.load(std::memory_order_relaxed);
#endif
    return synthKitStyle_.load(std::memory_order_relaxed) == kBrushTone;
}

// The built-in kit: sampled brushes when the drummer holds them, else the synthesised drums.
void SfzDrumSampler::playBuiltIn(const QueuedHit& hit) noexcept
{
    const int  tone    = synthKitStyle_.load(std::memory_order_relaxed);
    const bool brushed = tone == kBrushTone || (brushes_ && tone == kAcousticTone);
    if (brushed && BrushKit::plays(hit.piece))
        brush_.strike(hit.piece, hit.velocity, hit.offHand, hit.dyn.roundRobin, hit.dyn.pitchCents, piecePan(hit.piece), hit.delay);
    else
        triggerSynthVoice(hit.piece, hit.dyn, hit.velocity, hit.delay);
}

void SfzDrumSampler::triggerMidiNote(int midiNote, float velocity, int delaySamples) noexcept
{
    const auto km = static_cast<KitKeymap>(activeKeymap_.load(std::memory_order_relaxed));
    const DrumPiece piece = midiNoteToPiece(midiNote, km);
    triggerHit(piece, velocity, Limb::RightHand, delaySamples);
}

void SfzDrumSampler::triggerSynthVoice(DrumPiece piece,
                                       const DynamicDecision& dyn,
                                       float intendedVel,
                                       int delaySamples) noexcept
{
    // Hi-hat choke group: schedule open-hat choke at the exact closed/pedal hit offset.
    if (piece == DrumPiece::HiHatClosed || piece == DrumPiece::HiHatPedal)
    {
        const int chokeAt = std::max(0, delaySamples);
        for (auto& v : synthVoices_)
        {
            if (v.active && v.piece == DrumPiece::HiHatOpen && !v.choking)
            {
                if (v.chokeDelayLeft < 0 || chokeAt < v.chokeDelayLeft)
                    v.chokeDelayLeft = chokeAt;
            }
        }
    }

    // Find a free voice or steal the oldest voice.
    int slot = -1;
    int maxAge = -1;
    int oldestSlot = 0;
    for (int i = 0; i < kMaxSynthVoices; ++i)
    {
        if (!synthVoices_[static_cast<size_t>(i)].active)
        {
            slot = i;
            break;
        }
        if (synthVoices_[static_cast<size_t>(i)].ageSamples > maxAge)
        {
            maxAge = synthVoices_[static_cast<size_t>(i)].ageSamples;
            oldestSlot = i;
        }
    }
    if (slot < 0)
        slot = oldestSlot;

    auto& v = synthVoices_[static_cast<size_t>(slot)];
    v = SynthVoice{};
    v.active       = true;
    v.piece        = piece;
    v.bus          = pieceToMixerBus(piece);
    v.delayLeft    = std::max(0, delaySamples);
    v.ageSamples   = 0;
    v.velocity     = std::clamp(intendedVel * dyn.compensatingGain, 0.05f, 1.15f);
    v.rrIndex      = dyn.roundRobin;
    v.noiseState   = 0x9E3779B9u ^ static_cast<uint32_t>(piece) * 4099u
                   ^ static_cast<uint32_t>(dyn.roundRobin * 1315423911u)
                   ^ static_cast<uint32_t>(sampleClock_ & 0xFFFFu);

    // 4x round-robin micro pitch offset + dynamic pitch variation.
    static constexpr float kRrCents[4] = { -4.5f, +3.0f, -1.5f, +5.5f };
    const float totalCents = dyn.pitchCents + kRrCents[dyn.roundRobin & 3];
    v.pitchRatio = std::pow(2.0f, totalCents / 1200.0f);

    const float pan   = piecePan(piece);
    const float angle = (pan + 1.0f) * 0.25f * 3.14159265f;
    v.gainL = std::cos(angle) * v.velocity;
    v.gainR = std::sin(angle) * v.velocity;

    // Realistic acoustic durations per drum piece.
    double durSec = 0.35;
    switch (piece)
    {
        case DrumPiece::Kick:           durSec = 0.48; break;
        case DrumPiece::Snare:          durSec = 0.34; break;
        case DrumPiece::SnareRimshot:   durSec = 0.38; break;
        case DrumPiece::SnareSidestick: durSec = 0.14; break;
        case DrumPiece::HiHatClosed:    durSec = 0.11; break;
        case DrumPiece::HiHatPedal:     durSec = 0.13; break;
        case DrumPiece::HiHatOpen:      durSec = 0.85; break;
        case DrumPiece::TomHigh:        durSec = 0.50; break;
        case DrumPiece::TomMid:         durSec = 0.60; break;
        case DrumPiece::TomLow:         durSec = 0.72; break;
        case DrumPiece::TomFloor:       durSec = 0.88; break;
        case DrumPiece::Crash1:
        case DrumPiece::Crash2:         durSec = 2.20; break;
        case DrumPiece::Ride:
        case DrumPiece::RideBell:       durSec = 1.65; break;
        case DrumPiece::AuxPerc:        durSec = 0.26; break;
        default: break;
    }
    v.totalSamples = std::max(64, static_cast<int>(durSec * sampleRate_.load(std::memory_order_relaxed)));
}

void SfzDrumSampler::renderSynthVoices(float* const busL[kNumMixerBuses],
                                       float* const busR[kNumMixerBuses],
                                       int numFrames) noexcept
{
    const float sr = static_cast<float>(sampleRate_.load(std::memory_order_relaxed));
    const float invSr = 1.0f / std::max(8000.0f, sr);
    const int kitTone = synthKitStyle_.load(std::memory_order_relaxed); // 0=Acoustic,1=Brush,2=Elec,3=Hybrid
    const float brushNoise = (kitTone == 1) ? 1.45f : 1.0f;
    const float elecSub    = (kitTone == 2) ? 1.25f : 1.0f;

    int activeCount = 0;
    for (auto& v : synthVoices_)
    {
        if (!v.active)
            continue;
        ++activeCount;

        float* dstL = busL[static_cast<size_t>(v.bus)];
        float* dstR = busR[static_cast<size_t>(v.bus)];
        const float chokeDecay = std::exp(-1.0f / (0.018f * sr));

        for (int n = 0; n < numFrames; ++n)
        {
            if (v.chokeDelayLeft >= 0)
            {
                if (v.chokeDelayLeft == 0)
                {
                    v.choking        = true;
                    v.chokeDelayLeft = -1;
                }
                else
                {
                    --v.chokeDelayLeft;
                }
            }
            if (v.delayLeft > 0)
            {
                --v.delayLeft;
                continue;
            }
            if (v.ageSamples >= v.totalSamples)
            {
                v.active = false;
                break;
            }

            const float t = static_cast<float>(v.ageSamples) * invSr;
            const float nz = nextNoise(v.noiseState);
            float sample = 0.0f;

            switch (v.piece)
            {
                case DrumPiece::Kick:
                {
                    const float baseF = (kitTone == 2 ? 48.0f : 54.0f) * v.pitchRatio;
                    const float f = baseF + (135.0f + 55.0f * v.velocity) * std::exp(-t * 42.0f);
                    v.phase1 += kTwoPi * f * invSr;
                    const float body = std::sin(v.phase1) * std::exp(-t * (7.2f / elecSub));
                    const float click = nz * std::exp(-t * 165.0f) * (0.28f + 0.35f * v.velocity);
                    // Subtle punch harmonic
                    const float punch = std::sin(v.phase1 * 2.0f) * std::exp(-t * 28.0f) * 0.16f * v.velocity;
                    sample = (body * 0.90f + click + punch);
                    break;
                }

                case DrumPiece::Snare:
                case DrumPiece::SnareRimshot:
                {
                    const bool rim = (v.piece == DrumPiece::SnareRimshot);
                    const float fBody = (rim ? 215.0f : 188.0f) * v.pitchRatio;
                    const float fSweep = fBody + 95.0f * std::exp(-t * 60.0f);
                    v.phase1 += kTwoPi * fSweep * invSr;
                    v.phase2 += kTwoPi * (fBody * 1.74f) * invSr;
                    const float shell = (std::sin(v.phase1) * 0.65f + std::sin(v.phase2) * (rim ? 0.38f : 0.20f))
                                      * std::exp(-t * 16.0f);
                    // Filtered snare wire rattle scaling with velocity layer.
                    v.hpState = 0.72f * v.hpState + 0.28f * nz;
                    const float wireHz = (nz - v.hpState);
                    const float wireEnv = std::exp(-t * (kitTone == 1 ? 7.0f : 13.5f));
                    const float crack = nz * std::exp(-t * 220.0f) * (rim ? 0.55f : 0.28f);
                    sample = shell * 0.65f + wireHz * wireEnv * (0.35f + 0.45f * v.velocity) * brushNoise + crack;
                    break;
                }

                case DrumPiece::SnareSidestick:
                {
                    v.phase1 += kTwoPi * (485.0f * v.pitchRatio) * invSr;
                    v.phase2 += kTwoPi * (1180.0f * v.pitchRatio) * invSr;
                    sample = (std::sin(v.phase1) * 0.55f + std::sin(v.phase2) * 0.45f + nz * 0.25f)
                           * std::exp(-t * 48.0f);
                    break;
                }

                case DrumPiece::HiHatClosed:
                case DrumPiece::HiHatOpen:
                case DrumPiece::HiHatPedal:
                {
                    const bool isOpen = (v.piece == DrumPiece::HiHatOpen);
                    const bool isPedal = (v.piece == DrumPiece::HiHatPedal);
                    // Metallic 3-oscillator FM clang + high-passed sizzle.
                    v.phase1 += kTwoPi * (3350.0f * v.pitchRatio) * invSr;
                    v.phase2 += kTwoPi * (4810.0f * v.pitchRatio) * invSr;
                    v.phase3 += kTwoPi * (6740.0f * v.pitchRatio) * invSr;
                    const float metal = (std::sin(v.phase1) + std::sin(v.phase2) + std::sin(v.phase3)) * 0.18f;
                    v.hpState = 0.62f * v.hpState + 0.38f * nz;
                    const float hiNz = nz - v.hpState;
                    const float decayRate = isOpen ? 3.8f : (isPedal ? 28.0f : 38.0f);
                    sample = (hiNz * 0.72f + metal * (0.55f + 0.35f * v.velocity)) * std::exp(-t * decayRate);
                    break;
                }

                case DrumPiece::TomHigh:
                case DrumPiece::TomMid:
                case DrumPiece::TomLow:
                case DrumPiece::TomFloor:
                {
                    float baseF = 165.0f;
                    if (v.piece == DrumPiece::TomMid)   baseF = 132.0f;
                    if (v.piece == DrumPiece::TomLow)   baseF = 104.0f;
                    if (v.piece == DrumPiece::TomFloor) baseF = 80.0f;
                    baseF *= v.pitchRatio;
                    const float f = baseF + baseF * 0.48f * std::exp(-t * 22.0f);
                    v.phase1 += kTwoPi * f * invSr;
                    v.phase2 += kTwoPi * (f * 1.58f) * invSr;
                    const float body = (std::sin(v.phase1) * 0.80f + std::sin(v.phase2) * 0.20f)
                                     * std::exp(-t * (6.8f - (baseF < 110.0f ? 2.0f : 0.0f)));
                    const float stick = nz * std::exp(-t * 140.0f) * 0.22f * v.velocity;
                    sample = body * 0.82f + stick;
                    break;
                }

                case DrumPiece::Crash1:
                case DrumPiece::Crash2:
                case DrumPiece::Ride:
                case DrumPiece::RideBell:
                {
                    const bool isCrash = (v.piece == DrumPiece::Crash1 || v.piece == DrumPiece::Crash2);
                    const bool isBell  = (v.piece == DrumPiece::RideBell);
                    const float f1 = (isBell ? 980.0f : (isCrash ? 2650.0f : 2920.0f)) * v.pitchRatio;
                    const float f2 = (isBell ? 2140.0f : (isCrash ? 4190.0f : 4610.0f)) * v.pitchRatio;
                    const float f3 = (isBell ? 3510.0f : (isCrash ? 6310.0f : 6880.0f)) * v.pitchRatio;
                    v.phase1 += kTwoPi * f1 * invSr;
                    v.phase2 += kTwoPi * f2 * invSr;
                    v.phase3 += kTwoPi * f3 * invSr;
                    const float metal = (std::sin(v.phase1) * (isBell ? 0.55f : 0.28f)
                                       + std::sin(v.phase2) * 0.28f
                                       + std::sin(v.phase3) * 0.22f);
                    v.hpState = 0.68f * v.hpState + 0.32f * nz;
                    const float shimmer = (nz - v.hpState);
                    const float env = isCrash ? std::exp(-t * 1.85f)
                                    : (isBell ? std::exp(-t * 2.9f) : std::exp(-t * 2.6f));
                    const float ping = std::exp(-t * 45.0f) * (isBell ? 0.45f : 0.22f);
                    sample = (metal * (0.45f + ping) + shimmer * (isCrash ? 0.62f : 0.34f)) * env * 0.72f;
                    break;
                }

                case DrumPiece::AuxPerc:
                default:
                {
                    v.phase1 += kTwoPi * (560.0f * v.pitchRatio) * invSr;
                    v.phase2 += kTwoPi * (845.0f * v.pitchRatio) * invSr;
                    v.hpState = 0.65f * v.hpState + 0.35f * nz;
                    sample = ((std::sin(v.phase1) + std::sin(v.phase2)) * 0.32f + (nz - v.hpState) * 0.55f)
                           * std::exp(-t * 18.0f);
                    break;
                }
            }

            if (v.choking)
            {
                v.chokeEnv *= chokeDecay;
                sample *= v.chokeEnv;
                if (v.chokeEnv < 0.002f)
                {
                    v.active = false;
                    break;
                }
            }

            dstL[n] += sample * v.gainL;
            dstR[n] += sample * v.gainR;
            ++v.ageSamples;
        }
    }

    telemetryActiveVoices_.store(activeCount, std::memory_order_relaxed);
}

void SfzDrumSampler::applyDrumAccumulation(float* const busL[kNumMixerBuses],
                                           float* const busR[kNumMixerBuses],
                                           int numFrames) noexcept
{
    const float accum = accumulationAmt_.load(std::memory_order_relaxed);
    const float sr = static_cast<float>(std::max(8000.0, sampleRate_.load(std::memory_order_relaxed)));

    // Exponential envelope recovery coefficients.
    const float kickRecover   = std::exp(-1.0f / (0.045f * sr));
    const float shellRecover  = std::exp(-1.0f / (0.018f * sr));
    const float hatRecover    = std::exp(-1.0f / (0.025f * sr));
    const float washDecay     = std::exp(-1.0f / (0.650f * sr));
    const float sympDecay     = std::exp(-1.0f / (0.095f * sr));
    const float subAlpha      = 1.0f - std::exp(-kTwoPi * 120.0f / sr);

    const float srScale = sr / 48000.0f;
    const int washTap1 = std::clamp(static_cast<int>(211.0f * srScale), 32, kWashBufSize - 2);
    const int washTap2 = std::clamp(static_cast<int>(547.0f * srScale), 32, kWashBufSize - 2);

    // Sort scheduled accumulation events by sample offset so each hit applies
    // its bus gain & envelope update at its exact strike frame (zero pre-attack artifacts).
    if (accumEventCount_ > 1)
    {
        stableInsertionSort(accumEvents_.begin(), accumEvents_.begin() + accumEventCount_,
                            [](const ScheduledAccumEvent& a, const ScheduledAccumEvent& b) {
                                return a.delay < b.delay;
                            });
    }
    int accumCursor = 0;

    for (int n = 0; n < numFrames; ++n)
    {
        while (accumCursor < accumEventCount_ && accumEvents_[static_cast<size_t>(accumCursor)].delay <= n)
        {
            const auto& ae = accumEvents_[static_cast<size_t>(accumCursor++)];
            const MixerBus bus = pieceToMixerBus(ae.piece);
            busCompGain_[static_cast<size_t>(bus)] = ae.compGain;
            if (accum > 0.01f)
            {
                const DrumFamily fam = pieceToFamily(ae.piece);
                if (fam == DrumFamily::Kick)
                {
                    kickDuckEnv_ = std::min(kickDuckEnv_, 1.0f - 0.55f * accum * ae.velocity);
                    snareWireSympathy_ = std::min(1.0f, snareWireSympathy_ + 0.14f * ae.velocity * accum);
                }
                else if (fam == DrumFamily::Snare)
                {
                    snareRestrikeEnv_ = std::min(snareRestrikeEnv_, 1.0f - 0.34f * accum);
                }
                else if (fam == DrumFamily::Tom)
                {
                    tomRestrikeEnv_ = std::min(tomRestrikeEnv_, 1.0f - 0.38f * accum);
                    snareWireSympathy_ = std::min(1.0f, snareWireSympathy_ + 0.18f * ae.velocity * accum);
                }
                else if (fam == DrumFamily::Cymbal || ae.piece == DrumPiece::HiHatOpen)
                {
                    cymbalWashEnergy_ = std::min(1.0f, cymbalWashEnergy_ + 0.32f * ae.velocity * accum);
                }

                if (ae.piece == DrumPiece::HiHatClosed || ae.piece == DrumPiece::HiHatPedal)
                    hiHatChokeGain_ = 0.25f;
                else if (ae.piece == DrumPiece::HiHatOpen)
                    hiHatChokeGain_ = 1.0f;
            }
        }
        // Recover per-bus dynamic layer compensating gains gently toward 1.0.
        // 1. Kick sub-bass (<120 Hz) membrane re-strike ducking on rapid double kicks.
        {
            float kL = busL[BUS_KICK][n] * busCompGain_[BUS_KICK];
            float kR = busR[BUS_KICK][n] * busCompGain_[BUS_KICK];
            kickSubLpL_ += subAlpha * (kL - kickSubLpL_);
            kickSubLpR_ += subAlpha * (kR - kickSubLpR_);
            const float hiL = kL - kickSubLpL_;
            const float hiR = kR - kickSubLpR_;
            busL[BUS_KICK][n] = hiL + kickSubLpL_ * kickDuckEnv_;
            busR[BUS_KICK][n] = hiR + kickSubLpR_ * kickDuckEnv_;
            kickDuckEnv_ = 1.0f - (1.0f - kickDuckEnv_) * kickRecover;
        }

        // 2. Snare head re-strike damping + sympathetic snare-wire buzz from kick/toms.
        {
            float sL = busL[BUS_SNARE][n] * busCompGain_[BUS_SNARE] * snareRestrikeEnv_;
            float sR = busR[BUS_SNARE][n] * busCompGain_[BUS_SNARE] * snareRestrikeEnv_;
            if (accum > 0.01f && snareWireSympathy_ > 0.001f)
            {
                const float bleed = (busL[BUS_KICK][n] * 0.05f + busL[BUS_TOMS][n] * 0.08f) * snareWireSympathy_ * 0.35f;
                sL += bleed;
                sR += bleed;
            }
            busL[BUS_SNARE][n] = sL + sweepL_[static_cast<size_t>(n)];
            busR[BUS_SNARE][n] = sR + sweepR_[static_cast<size_t>(n)];
            snareRestrikeEnv_ = 1.0f - (1.0f - snareRestrikeEnv_) * shellRecover;
            snareWireSympathy_ *= sympDecay;
        }

        // 3. Hi-Hat smooth choke envelope.
        {
            busL[BUS_HIHAT][n] *= busCompGain_[BUS_HIHAT] * hiHatChokeGain_;
            busR[BUS_HIHAT][n] *= busCompGain_[BUS_HIHAT] * hiHatChokeGain_;
            hiHatChokeGain_ = 1.0f - (1.0f - hiHatChokeGain_) * hatRecover;
        }

        // 4. Tom membrane re-strike damping.
        {
            busL[BUS_TOMS][n] *= busCompGain_[BUS_TOMS] * tomRestrikeEnv_;
            busR[BUS_TOMS][n] *= busCompGain_[BUS_TOMS] * tomRestrikeEnv_;
            tomRestrikeEnv_ = 1.0f - (1.0f - tomRestrikeEnv_) * shellRecover;
        }

        // 5. Overheads cymbal wash accumulation + subtle close-mic overhead bleed.
        {
            const float ohInL = busL[BUS_OVERHEADS][n] * busCompGain_[BUS_OVERHEADS];
            const float ohInR = busR[BUS_OVERHEADS][n] * busCompGain_[BUS_OVERHEADS];

            const int r1 = (washWriteIdx_ - washTap1 + kWashBufSize) & (kWashBufSize - 1);
            const int r2 = (washWriteIdx_ - washTap2 + kWashBufSize) & (kWashBufSize - 1);
            const float washL = 0.55f * washBufL_[static_cast<size_t>(r1)] + 0.45f * washBufR_[static_cast<size_t>(r2)];
            const float washR = 0.55f * washBufR_[static_cast<size_t>(r1)] - 0.45f * washBufL_[static_cast<size_t>(r2)];

            const float washFb = std::min(0.68f, 0.25f + 0.42f * cymbalWashEnergy_ * accum);
            washBufL_[static_cast<size_t>(washWriteIdx_)] = ohInL + washL * washFb;
            washBufR_[static_cast<size_t>(washWriteIdx_)] = ohInR + washR * washFb;
            washWriteIdx_ = (washWriteIdx_ + 1) & (kWashBufSize - 1);

            const float washWet = 0.22f * cymbalWashEnergy_ * accum;
            // Subtle close-mic snare/tom/hat bleed into overheads for kit cohesion.
            const float ohBleedL = (busL[BUS_SNARE][n] * 0.08f + busL[BUS_TOMS][n] * 0.07f + busL[BUS_HIHAT][n] * 0.06f) * accum;
            const float ohBleedR = (busR[BUS_SNARE][n] * 0.08f + busR[BUS_TOMS][n] * 0.07f + busR[BUS_HIHAT][n] * 0.06f) * accum;
            busL[BUS_OVERHEADS][n] = std::tanh(ohInL + washL * washWet + ohBleedL);
            busR[BUS_OVERHEADS][n] = std::tanh(ohInR + washR * washWet + ohBleedR);
            cymbalWashEnergy_ *= washDecay;
        }

        // 6. Aux / Perc dynamic scale.
        {
            busL[BUS_AUX_PERC][n] *= busCompGain_[BUS_AUX_PERC];
            busR[BUS_AUX_PERC][n] *= busCompGain_[BUS_AUX_PERC];
        }

        // 7. Studio Drum Room Bus (BUS_ROOM = 6):
        //    If the SFZ kit doesn't supply dedicated room mics, synthesize realistic
        //    4-line Hadamard FDN studio room ambience from all close & overhead buses!
        {
            const float kitL = busL[BUS_KICK][n] * 0.30f + busL[BUS_SNARE][n] * 0.55f
                             + busL[BUS_HIHAT][n] * 0.22f + busL[BUS_TOMS][n] * 0.45f
                             + busL[BUS_OVERHEADS][n] * 0.40f + busL[BUS_AUX_PERC][n] * 0.25f;
            const float kitR = busR[BUS_KICK][n] * 0.30f + busR[BUS_SNARE][n] * 0.55f
                             + busR[BUS_HIHAT][n] * 0.22f + busR[BUS_TOMS][n] * 0.45f
                             + busR[BUS_OVERHEADS][n] * 0.40f + busR[BUS_AUX_PERC][n] * 0.25f;

            float d[4];
            roomTaps(kitL, kitR, d);
            busL[BUS_ROOM][n] += (d[0] + d[2]) * 0.52f;
            busR[BUS_ROOM][n] += (d[1] + d[3]) * 0.52f;
        }
    }

    accumEventCount_ = 0;
    telemetryCymbalWash_.store(cymbalWashEnergy_, std::memory_order_relaxed);
}

// One frame through a small synthetic drum room: four delay lines that feed each other.
void SfzDrumSampler::roomTaps(float inL, float inR, float (&d)[4]) noexcept
{
    for (int k = 0; k < 4; ++k)
    {
        const int rIdx = (roomWriteIdx_[static_cast<size_t>(k)] - roomLen_[static_cast<size_t>(k)] + kRoomBufSize) & (kRoomBufSize - 1);
        const float raw = roomDelay_[static_cast<size_t>(k)][static_cast<size_t>(rIdx)];
        // Warm studio room high-frequency damping.
        roomLpState_[static_cast<size_t>(k)] += 0.32f * (raw - roomLpState_[static_cast<size_t>(k)]);
        d[k] = roomLpState_[static_cast<size_t>(k)];
    }

    // Orthogonal 4x4 Hadamard feedback matrix (gain 0.5 * 0.62 -> ~0.35s tight drum room).
    constexpr float g = 0.31f;
    const float fb[4] = { g * (d[0] + d[1] + d[2] + d[3]) + inL * 0.38f,
                          g * (d[0] - d[1] + d[2] - d[3]) + inR * 0.38f,
                          g * (d[0] + d[1] - d[2] - d[3]) + inL * 0.32f,
                          g * (d[0] - d[1] - d[2] + d[3]) + inR * 0.32f };
    for (int k = 0; k < 4; ++k)
    {
        roomDelay_[static_cast<size_t>(k)][static_cast<size_t>(roomWriteIdx_[static_cast<size_t>(k)])] = fb[k];
        roomWriteIdx_[static_cast<size_t>(k)] = (roomWriteIdx_[static_cast<size_t>(k)] + 1) & (kRoomBufSize - 1);
    }
}

// For a kit that was recorded in a room, with overheads and all: nothing of applyDrumAccumulation()
// is missing from it. Only GrooveMind's own sweeps and swirls still need to be put into a room.
void SfzDrumSampler::addSweeps(float* const busL[kNumMixerBuses],
                               float* const busR[kNumMixerBuses],
                               int numFrames) noexcept
{
    for (int n = 0; n < numFrames; ++n)
    {
        const float l = sweepL_[static_cast<size_t>(n)];
        const float r = sweepR_[static_cast<size_t>(n)];
        busL[BUS_SNARE][n] += l;
        busR[BUS_SNARE][n] += r;
        float d[4];
        roomTaps(l * 0.55f, r * 0.55f, d);
        busL[BUS_ROOM][n] += (d[0] + d[2]) * 0.52f;
        busR[BUS_ROOM][n] += (d[1] + d[3]) * 0.52f;
    }
    accumEventCount_ = 0;
    telemetryCymbalWash_.store(0.0f, std::memory_order_relaxed);
}

// Plug-in formats seldom say that a host bounces, but its pace does.
bool SfzDrumSampler::runsAheadOfClock(int numFrames) noexcept
{
    const int64_t now     = clockNs();
    const double  elapsed = static_cast<double>(now - lastRender_.exchange(now, std::memory_order_relaxed)) * 1.0e-9;
    // Without the block that is asked for now: playing live, a large one comes no earlier than others.
    lead_         = std::max(0.0, secondsAhead_ - elapsed);
    secondsAhead_ = lead_ + numFrames / sampleRate_.load(std::memory_order_relaxed);
    // Once ahead it stays a bounce until the lead is gone.
    bouncing_ = lead_ > kBounceSeconds || (bouncing_ && lead_ > 0.0);
    return bouncing_;
}

void SfzDrumSampler::renderBlock(float* const busL[kNumMixerBuses],
                                 float* const busR[kNumMixerBuses],
                                 int numFrames) noexcept
{
    if (numFrames <= 0)
        return;

    for (int b = 0; b < kNumMixerBuses; ++b)
    {
        std::fill_n(busL[b], numFrames, 0.0f);
        std::fill_n(busR[b], numFrames, 0.0f);
    }

    const bool    bouncing = runsAheadOfClock(numFrames);
    const int64_t began    = lastRender_.load(std::memory_order_relaxed);
    bool  renderedBySfizz = false;
    bool  sfzProvidesRoom = false;
    bool  sfzRepeats      = false;
    float sweepGain       = 1.0f;

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    // A bounce has the time to wait for a kit, and nobody could undo its drums changing late.
    if (lead_ > kWaitForKitSeconds && kitPatience_ > 0.0)
    {
        const int64_t from = clockNs();
        waitForKit(std::chrono::milliseconds(static_cast<int>(kitPatience_ * 1000.0)));
        kitPatience_ -= static_cast<double>(clockNs() - from) * 1.0e-9;
    }
    kitPatience_ = std::min(kMaxKitPatience, kitPatience_ + kPatiencePerSecond * numFrames / sampleRate_.load(std::memory_order_relaxed));
    // After a reset(), a kit that is on its way out by now has nothing more to say. One that is replaced
    // during this block has: it plays what came after the reset.
    if (pendingDepartSilence_.exchange(false, std::memory_order_acq_rel))
    {
        if (LoadedKit* const departing = holdDepartingKit())
            departing->faded.store(true);
        fadingKit_.store(nullptr);
    }
    LoadedKit* const kit = beginKitRender();
    if (kit != nullptr)
    {
        if (pendingSynthSilence_.exchange(false, std::memory_order_acq_rel))
            sfizz_all_sound_off(kit->synth);
        // A bounce can be faster than the disk. The engine then waits for the rest of a sample
        // instead of cutting it short, which it must never do while the host plays live.
        if (bouncing)
            sfizz_enable_freewheeling(kit->synth);
        else
            sfizz_disable_freewheeling(kit->synth);
        if (numFrames <= maxBlockSize_.load(std::memory_order_acquire))
        {
            // Dispatch delay-ordered queued hits into dusk-fizz.
            stableInsertionSort(queuedHits_.begin(), queuedHits_.begin() + queuedHitCount_,
                                [](const QueuedHit& a, const QueuedHit& b) {
                                    return a.delay < b.delay;
                                });
            for (int i = 0; i < queuedHitCount_; ++i)
            {
                const auto& hit = queuedHits_[static_cast<size_t>(i)];
                // A kit without repeats gets variety from its neighbouring layers instead.
                sfizz_send_hd_note_on(kit->synth, std::clamp(hit.delay, 0, numFrames - 1),
                                      static_cast<int>(kit->notes[static_cast<size_t>(hit.piece)]),
                                      kit->hasRepeats ? hit.velocity : hit.dyn.triggeredVel);
            }
            queuedHitCount_ = 0;

            float* chans[kNumMixerBuses * 2];
            for (int b = 0; b < kNumMixerBuses; ++b)
            {
                chans[b * 2 + 0] = busL[b];
                chans[b * 2 + 1] = busR[b];
            }
            renderKit(kit->synth, chans, numFrames);
            telemetryActiveVoices_.store(sfizz_get_num_active_voices(kit->synth), std::memory_order_relaxed);
            sfzProvidesRoom = kit->hasRoomBus;
            sfzRepeats      = kit->hasRepeats;
            sweepGain       = kit->sweepGain;
            renderedBySfizz = true;
        }
    }
    else
    {
        // Built-in multi-velocity 4x round-robin acoustic synth kit fallback.
        for (int i = 0; i < queuedHitCount_; ++i)
        {
            playBuiltIn(queuedHits_[static_cast<size_t>(i)]);
        }
        queuedHitCount_ = 0;
    }
#endif

    if (!renderedBySfizz)
        renderSynthVoices(busL, busR, numFrames);

    std::fill_n(sweepL_.begin(), numFrames, 0.0f);
    std::fill_n(sweepR_.begin(), numFrames, 0.0f);
    brush_.render(busL, busR, sweepL_.data(), sweepR_.data(), numFrames);
    if (sweepGain != 1.0f)
    {
        for (int n = 0; n < numFrames; ++n)
        {
            sweepL_[static_cast<size_t>(n)] *= sweepGain;
            sweepR_[static_cast<size_t>(n)] *= sweepGain;
        }
    }
    if (const int strokes = brush_.activeVoices(); strokes > 0)
        telemetryActiveVoices_.fetch_add(strokes, std::memory_order_relaxed);

    if (sfzRepeats) // their hits went out as loud as they were meant
        for (int i = 0; i < accumEventCount_; ++i)
            accumEvents_[static_cast<size_t>(i)].compGain = 1.0f;
    if (sfzProvidesRoom)
        addSweeps(busL, busR, numFrames);
    else
        applyDrumAccumulation(busL, busR, numFrames);
    if (!renderedBySfizz)
    {
        // The built-in kit is balanced here: a flat mixer has to do for every kit.
        for (int b = 0; b < kNumMixerBuses; ++b)
        {
            const float gain = kBuiltInGain[static_cast<size_t>(b)];
            for (int n = 0; n < numFrames; ++n)
            {
                busL[b][n] *= gain;
                busR[b][n] *= gain;
            }
        }
    }
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    renderDepartingKit(kit, busL, busR, numFrames);
    renderingKit_.store(nullptr);
#endif
    sampleClock_ += numFrames;

    // A bounce that took longer than its block lasts has waited for the disk or for a kit. That
    // is no sign of the host slowing down.
    if (const int64_t now = clockNs(); bouncing && static_cast<double>(now - began) * 1.0e-9 > numFrames / sampleRate_.load(std::memory_order_relaxed))
        lastRender_.store(now, std::memory_order_relaxed);
}

SfzSamplerTelemetry SfzDrumSampler::getTelemetry() const
{
    SfzSamplerTelemetry t{};
    t.activeVoices     = telemetryActiveVoices_.load(std::memory_order_relaxed);
    t.lastRoundRobin   = telemetryLastRR_.load(std::memory_order_relaxed);
    t.lastDynamicScale = telemetryLastScale_.load(std::memory_order_relaxed);
    t.cymbalWashLevel  = telemetryCymbalWash_.load(std::memory_order_relaxed);

    std::lock_guard<std::mutex> lock(kitStateMutex_);
    t.activeKeymap      = static_cast<KitKeymap>(activeKeymap_.load(std::memory_order_relaxed));
    t.loadingInProgress = loadingInProgress_ || loadingStock_ || stockChangeDueLocked();
        t.kitName           = loadedKitName_;
    t.kitPath           = loadedKitPath_;
    t.lastError         = lastError_;
    t.failedLoads       = failedLoads_;
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    t.duskFizzAvailable = true;
    if (const LoadedKit* const kit = activeKit_.load())
    {
        t.sfzLoaded          = true;
        t.stockKit           = ownKit_.load(std::memory_order_relaxed) ? -1 : settledStock_;
        t.regionCount        = kit->regionCount;
        t.autoRoutedMultiOut = kit->autoRouted;
    }
#endif
    t.brushKit = isBrushKit();
    return t;
}

} // namespace groovemind
