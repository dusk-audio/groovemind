// SPDX-License-Identifier: GPL-3.0-or-later
// Copyright (C) 2026 Dusk Audio — GNU GPL v3.0 or later (see LICENSE).

#include "SfzDrumSampler.hpp"

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
#include <sfizz.h>
#endif

#include <algorithm>
#include <cctype>
#include <cmath>
#include <fstream>
#include <map>
#include <sstream>

namespace groovemind
{

namespace
{
constexpr float kTwoPi = 6.28318530717958647692f;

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
                                                      KitKeymap keymapOverride)
{
    SfzPreprocessResult res{};
    std::ostringstream expanded;
    std::map<std::string, std::string> defines;
    bool sawOutput = false;
    bool sawSmDrums = false;
    SfzExpandBudget budget{};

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

SfzDrumSampler::SfzDrumSampler()
{
    busCompGain_.fill(1.0f);
    reset();
}

SfzDrumSampler::~SfzDrumSampler()
{
    loadGeneration_.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(workerMutex_);
        workerStop_     = true;
        hasPendingLoad_ = false;
    }
    workerCv_.notify_all();
    if (loaderThread_.joinable())
        loaderThread_.join();
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    while (sfizzSwapLock_.test_and_set(std::memory_order_acquire)) {}
    sfizz_synth_t* old = activeSfizz_;
    activeSfizz_ = nullptr;
    sfizzSwapLock_.clear(std::memory_order_release);
    if (old != nullptr)
        sfizz_free(old);
#endif
}

void SfzDrumSampler::prepare(double sampleRate, int maxBlockSize)
{
    const double sr = std::clamp(sampleRate, 8000.0, 192000.0);
    const int    bs = std::clamp(maxBlockSize, 32, 8192);

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    while (sfizzSwapLock_.test_and_set(std::memory_order_acquire)) {}
    sampleRate_.store(sr, std::memory_order_release);
    maxBlockSize_.store(bs, std::memory_order_release);
    if (activeSfizz_ != nullptr)
    {
        sfizz_set_sample_rate(activeSfizz_, static_cast<float>(sr));
        sfizz_set_samples_per_block(activeSfizz_, bs);
    }
    sfizzSwapLock_.clear(std::memory_order_release);
#else
    sampleRate_.store(sr, std::memory_order_release);
    maxBlockSize_.store(bs, std::memory_order_release);
#endif

    reset();
}

void SfzDrumSampler::reset() noexcept
{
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
    // Audio-thread-owned invalidation: bump the synth generation so the next
    // render/trigger call clears stale queued events, and request that any
    // sounding SFZ voices be silenced on the render thread.
    activeSynthGen_.fetch_add(1, std::memory_order_release);
    pendingSynthSilence_.store(true, std::memory_order_release);
#endif
    telemetryActiveVoices_.store(0, std::memory_order_relaxed);
    telemetryCymbalWash_.store(0.0f, std::memory_order_relaxed);
}

bool SfzDrumSampler::loadSfzFileSync(const std::filesystem::path& sfzPath,
                                     KitKeymap keymapOverride,
                                     std::string* errorOut)
{
    const uint64_t gen = loadGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;
    return loadSfzFileInternal(sfzPath, keymapOverride, gen, false, errorOut);
}

bool SfzDrumSampler::loadSfzFileInternal(const std::filesystem::path& sfzPath,
                                         KitKeymap keymapOverride,
                                         uint64_t expectedGen,
                                         bool enforceGen,
                                         std::string* errorOut)
{
#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    std::error_code ec;
    if (!std::filesystem::is_regular_file(sfzPath, ec))
    {
        const std::string err = "SFZ file not found: " + sfzPath.u8string();
        if (errorOut) *errorOut = err;
        if (!enforceGen || loadGeneration_.load(std::memory_order_acquire) == expectedGen)
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            lastError_ = err;
        }
        return false;
    }

    const std::string pathUtf8 = sfzPath.u8string();
    const auto prep = preprocessDrumSfz(sfzPath, keymapOverride);
    if (prep.limitExceeded)
    {
        const std::string err = !prep.errorMessage.empty() ? prep.errorMessage : "SFZ preprocessing limit exceeded";
        if (errorOut) *errorOut = err;
        if (!enforceGen || loadGeneration_.load(std::memory_order_acquire) == expectedGen)
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            lastError_ = err;
        }
        return false;
    }

    if (enforceGen && loadGeneration_.load(std::memory_order_acquire) != expectedGen)
        return false;

    sfizz_synth_t* fresh = sfizz_create_synth();
    if (fresh == nullptr)
    {
        const std::string err = "Failed to initialize dusk-fizz synth";
        if (errorOut) *errorOut = err;
        return false;
    }

    const double configuredSr = sampleRate_.load(std::memory_order_acquire);
    const int    configuredBs = maxBlockSize_.load(std::memory_order_acquire);
    sfizz_set_sample_rate(fresh, static_cast<float>(configuredSr));
    sfizz_set_samples_per_block(fresh, configuredBs);
    sfizz_set_num_voices(fresh, 64);

    bool ok = false;
    bool autoRouted = false;
    if (prep.alreadyMultiOut)
    {
        ok = sfizz_load_file(fresh, pathUtf8.c_str());
    }
    else
    {
        ok = sfizz_load_string(fresh, pathUtf8.c_str(), prep.routedSfzText.c_str());
        if (ok && sfizz_get_num_regions(fresh) > 0)
        {
            autoRouted = true;
        }
        else
        {
            ok = sfizz_load_file(fresh, pathUtf8.c_str());
            autoRouted = false;
        }
    }

    const int regions = ok ? sfizz_get_num_regions(fresh) : 0;
    if (!ok || regions <= 0)
    {
        sfizz_free(fresh);
        const std::string err = "No playable SFZ regions found in " + sfzPath.filename().u8string();
        if (errorOut) *errorOut = err;
        if (!enforceGen || loadGeneration_.load(std::memory_order_acquire) == expectedGen)
        {
            std::lock_guard<std::mutex> lock(metadataMutex_);
            lastError_ = err;
        }
        return false;
    }

    // Atomic pointer swap: check generation and re-sync sample rate / block size
    // under the swap lock. Never touch audio-thread queuedEventCount_ here —
    // increment activeSynthGen_ so the audio thread invalidates its queue cleanly.
    while (sfizzSwapLock_.test_and_set(std::memory_order_acquire)) {}
    if (enforceGen && loadGeneration_.load(std::memory_order_acquire) != expectedGen)
    {
        sfizzSwapLock_.clear(std::memory_order_release);
        sfizz_free(fresh);
        return false;
    }
    const double curSr = sampleRate_.load(std::memory_order_acquire);
    const int    curBs = maxBlockSize_.load(std::memory_order_acquire);
    if (curSr != configuredSr)
        sfizz_set_sample_rate(fresh, static_cast<float>(curSr));
    if (curBs != configuredBs)
        sfizz_set_samples_per_block(fresh, curBs);
    sfizz_synth_t* previous = activeSfizz_;
    activeSfizz_ = fresh;
    activeSynthGen_.fetch_add(1, std::memory_order_release);
    sfizzLoaded_.store(true, std::memory_order_release);
    sfizzHasRoomBus_.store(prep.hasRoomBus, std::memory_order_relaxed);
    sfizzAutoMultiOut_.store(autoRouted, std::memory_order_relaxed);
    sfizzRegionCount_.store(regions, std::memory_order_relaxed);
    activeKeymap_.store(static_cast<int>(prep.detectedKeymap), std::memory_order_relaxed);
    sfizzSwapLock_.clear(std::memory_order_release);

    if (previous != nullptr)
        sfizz_free(previous);

    {
        std::lock_guard<std::mutex> lock(metadataMutex_);
        if (!enforceGen || loadGeneration_.load(std::memory_order_acquire) == expectedGen)
        {
            std::string label = sfzPath.stem().u8string();
            std::replace(label.begin(), label.end(), '_', ' ');
            loadedKitName_    = label;
            loadedKitPath_    = pathUtf8;
            requestedKitPath_ = pathUtf8;
            lastError_.clear();
        }
    }
    return true;
#else
    (void)sfzPath;
    (void)keymapOverride;
    (void)expectedGen;
    (void)enforceGen;
    const std::string err = "dusk-fizz SFZ backend was not enabled in this build";
    if (errorOut) *errorOut = err;
    std::lock_guard<std::mutex> lock(metadataMutex_);
    lastError_ = err;
    return false;
#endif
}

void SfzDrumSampler::workerLoop()
{
    for (;;)
    {
        std::filesystem::path path;
        KitKeymap keymap = KitKeymap::Count;
        uint64_t gen = 0;

        {
            std::unique_lock<std::mutex> lock(workerMutex_);
            workerCv_.wait(lock, [this]() { return workerStop_ || hasPendingLoad_; });
            if (workerStop_)
                return;
            path           = std::move(pendingPath_);
            keymap         = pendingKeymap_;
            gen            = pendingGen_;
            hasPendingLoad_ = false;
        }

        if (loadGeneration_.load(std::memory_order_acquire) != gen)
            continue;

        std::string err;
        const bool ok = loadSfzFileInternal(path, keymap, gen, true, &err);
        if (loadGeneration_.load(std::memory_order_acquire) == gen)
        {
            if (!ok)
            {
                std::lock_guard<std::mutex> mlock(metadataMutex_);
                if (loadGeneration_.load(std::memory_order_acquire) == gen)
                    requestedKitPath_ = loadedKitPath_;
            }
            loadingInProgress_.store(false, std::memory_order_release);
        }
    }
}

void SfzDrumSampler::loadSfzFileAsync(const std::filesystem::path& sfzPath, KitKeymap keymapOverride)
{
    // Non-blocking replacement handoff onto a persistent background worker:
    // selecting Kit B while Kit A is loading never joins/blocks the caller.
    const uint64_t gen = loadGeneration_.fetch_add(1, std::memory_order_acq_rel) + 1;

    {
        std::lock_guard<std::mutex> mlock(metadataMutex_);
        requestedKitPath_ = sfzPath.u8string();
    }
    loadingInProgress_.store(true, std::memory_order_release);

    {
        std::lock_guard<std::mutex> lock(workerMutex_);
        pendingPath_    = sfzPath;
        pendingKeymap_  = keymapOverride;
        pendingGen_     = gen;
        hasPendingLoad_ = true;
        if (!loaderThread_.joinable())
            loaderThread_ = std::thread(&SfzDrumSampler::workerLoop, this);
    }
    workerCv_.notify_one();
}

void SfzDrumSampler::unloadSfzKit()
{
    // Non-blocking cancellation of any pending or in-flight load.
    loadGeneration_.fetch_add(1, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lock(workerMutex_);
        hasPendingLoad_ = false;
    }
    loadingInProgress_.store(false, std::memory_order_release);

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    while (sfizzSwapLock_.test_and_set(std::memory_order_acquire)) {}
    sfizz_synth_t* prev = activeSfizz_;
    activeSfizz_ = nullptr;
    activeSynthGen_.fetch_add(1, std::memory_order_release);
    sfizzLoaded_.store(false, std::memory_order_release);
    sfizzRegionCount_.store(0, std::memory_order_relaxed);
    sfizzAutoMultiOut_.store(false, std::memory_order_relaxed);
    sfizzHasRoomBus_.store(false, std::memory_order_relaxed);
    sfizzSwapLock_.clear(std::memory_order_release);
    if (prev != nullptr)
        sfizz_free(prev);
#endif

    {
        std::lock_guard<std::mutex> lock(metadataMutex_);
        loadedKitName_ = "Built-In Acoustic 4xRR";
        loadedKitPath_.clear();
        requestedKitPath_.clear();
        lastError_.clear();
    }
}

std::string SfzDrumSampler::getPersistedKitPath() const
{
    std::lock_guard<std::mutex> lock(metadataMutex_);
    return !requestedKitPath_.empty() ? requestedKitPath_ : loadedKitPath_;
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

void SfzDrumSampler::triggerHit(DrumPiece piece, float velocity, Limb limb, int delaySamples) noexcept
{
    const float clampedVel = std::clamp(velocity, 0.02f, 1.0f);
    const int safeDelay = std::clamp(delaySamples, 0, std::max(0, maxBlockSize_.load(std::memory_order_relaxed) - 1));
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

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    const uint64_t curGen = activeSynthGen_.load(std::memory_order_acquire);
    if (audioSeenSynthGen_ != curGen)
    {
        queuedEventCount_  = 0;
        audioSeenSynthGen_ = curGen;
    }
    if (sfizzLoaded_.load(std::memory_order_acquire))
    {
        if (queuedEventCount_ < kMaxQueuedEvents)
        {
            const auto km = static_cast<KitKeymap>(activeKeymap_.load(std::memory_order_relaxed));
            auto& ev = queuedEvents_[static_cast<size_t>(queuedEventCount_++)];
            ev.delay    = safeDelay;
            ev.midiNote = static_cast<int>(pieceToMidiNote(piece, km));
            ev.hdVel    = dyn.triggeredVel;
            ev.isOff    = false;
        }
        return;
    }
#endif

    // Built-in multi-velocity 4x round-robin acoustic synth kit fallback.
    triggerSynthVoice(piece, dyn, clampedVel, safeDelay);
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

    // Natural stereo placement from drummer's perspective based on 3D kit X coordinate.
    const float pan = std::clamp(getPieceInfo(piece).pos3D.x * 1.15f, -0.75f, 0.75f);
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
                                           int numFrames,
                                           bool sfzProvidesRoom) noexcept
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

    // 4-line stereo studio drum room FDN prime-ish delay lengths (scaled with SR).
    const float srScale = sr / 48000.0f;
    const int roomLen[4] = {
        std::clamp(static_cast<int>(521.0f  * srScale), 64, kRoomBufSize - 2),
        std::clamp(static_cast<int>(769.0f  * srScale), 64, kRoomBufSize - 2),
        std::clamp(static_cast<int>(1093.0f * srScale), 64, kRoomBufSize - 2),
        std::clamp(static_cast<int>(1481.0f * srScale), 64, kRoomBufSize - 2)
    };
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
            busL[BUS_SNARE][n] = sL;
            busR[BUS_SNARE][n] = sR;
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
        if (!sfzProvidesRoom)
        {
            const float kitL = busL[BUS_KICK][n] * 0.30f + busL[BUS_SNARE][n] * 0.55f
                             + busL[BUS_HIHAT][n] * 0.22f + busL[BUS_TOMS][n] * 0.45f
                             + busL[BUS_OVERHEADS][n] * 0.40f + busL[BUS_AUX_PERC][n] * 0.25f;
            const float kitR = busR[BUS_KICK][n] * 0.30f + busR[BUS_SNARE][n] * 0.55f
                             + busR[BUS_HIHAT][n] * 0.22f + busR[BUS_TOMS][n] * 0.45f
                             + busR[BUS_OVERHEADS][n] * 0.40f + busR[BUS_AUX_PERC][n] * 0.25f;

            float d[4];
            for (int k = 0; k < 4; ++k)
            {
                const int rIdx = (roomWriteIdx_[static_cast<size_t>(k)] - roomLen[k] + kRoomBufSize) & (kRoomBufSize - 1);
                const float raw = roomDelay_[static_cast<size_t>(k)][static_cast<size_t>(rIdx)];
                // Warm studio room high-frequency damping.
                roomLpState_[static_cast<size_t>(k)] += 0.32f * (raw - roomLpState_[static_cast<size_t>(k)]);
                d[k] = roomLpState_[static_cast<size_t>(k)];
            }

            // Orthogonal 4x4 Hadamard feedback matrix (gain 0.5 * 0.62 -> ~0.35s tight drum room).
            constexpr float g = 0.31f;
            const float f0 = g * ( d[0] + d[1] + d[2] + d[3]) + kitL * 0.38f;
            const float f1 = g * ( d[0] - d[1] + d[2] - d[3]) + kitR * 0.38f;
            const float f2 = g * ( d[0] + d[1] - d[2] - d[3]) + kitL * 0.32f;
            const float f3 = g * ( d[0] - d[1] - d[2] + d[3]) + kitR * 0.32f;
            const float fb[4] = { f0, f1, f2, f3 };

            for (int k = 0; k < 4; ++k)
            {
                roomDelay_[static_cast<size_t>(k)][static_cast<size_t>(roomWriteIdx_[static_cast<size_t>(k)])] = fb[k];
                roomWriteIdx_[static_cast<size_t>(k)] = (roomWriteIdx_[static_cast<size_t>(k)] + 1) & (kRoomBufSize - 1);
            }

            busL[BUS_ROOM][n] += (d[0] + d[2]) * 0.52f;
            busR[BUS_ROOM][n] += (d[1] + d[3]) * 0.52f;
        }
    }

    accumEventCount_ = 0;
    telemetryCymbalWash_.store(cymbalWashEnergy_, std::memory_order_relaxed);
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

    bool renderedBySfizz = false;
    bool sfzProvidesRoom = false;

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    if (sfizzLoaded_.load(std::memory_order_acquire))
    {
        // Non-blocking try-lock matching Dusk Studio's RT render guard.
        if (!sfizzSwapLock_.test_and_set(std::memory_order_acquire))
        {
            const uint64_t curGen = activeSynthGen_.load(std::memory_order_acquire);
            if (audioSeenSynthGen_ != curGen)
            {
                queuedEventCount_  = 0;
                audioSeenSynthGen_ = curGen;
            }
            if (pendingSynthSilence_.exchange(false, std::memory_order_acq_rel) && activeSfizz_ != nullptr)
                sfizz_all_sound_off(activeSfizz_);
            if (activeSfizz_ != nullptr && numFrames <= maxBlockSize_.load(std::memory_order_acquire))
            {
                // Dispatch delay-ordered queued events into dusk-fizz.
                stableInsertionSort(queuedEvents_.begin(), queuedEvents_.begin() + queuedEventCount_,
                                    [](const QueuedSfizzEvent& a, const QueuedSfizzEvent& b) {
                                        return a.delay < b.delay;
                                    });
                for (int i = 0; i < queuedEventCount_; ++i)
                {
                    const auto& ev = queuedEvents_[static_cast<size_t>(i)];
                    const int d = std::clamp(ev.delay, 0, numFrames - 1);
                    if (ev.isOff)
                        sfizz_send_hd_note_off(activeSfizz_, d, ev.midiNote, 0.0f);
                    else
                        sfizz_send_hd_note_on(activeSfizz_, d, ev.midiNote, ev.hdVel);
                }
                queuedEventCount_ = 0;

                float* chans[kNumMixerBuses * 2];
                for (int b = 0; b < kNumMixerBuses; ++b)
                {
                    chans[b * 2 + 0] = busL[b];
                    chans[b * 2 + 1] = busR[b];
                }
                sfizz_render_block(activeSfizz_, chans, kNumMixerBuses * 2, numFrames);
                telemetryActiveVoices_.store(sfizz_get_num_active_voices(activeSfizz_), std::memory_order_relaxed);
                sfzProvidesRoom = sfizzHasRoomBus_.load(std::memory_order_relaxed);
                renderedBySfizz = true;
            }
            sfizzSwapLock_.clear(std::memory_order_release);
        }
        else
        {
            // Swap in flight for ~1 us: drop queued events cleanly and output silence for 1 block.
            queuedEventCount_ = 0;
            accumEventCount_  = 0;
            sampleClock_ += numFrames;
            return;
        }
    }
#endif

    if (!renderedBySfizz)
        renderSynthVoices(busL, busR, numFrames);

    applyDrumAccumulation(busL, busR, numFrames, sfzProvidesRoom);
    sampleClock_ += numFrames;
}

SfzSamplerTelemetry SfzDrumSampler::getTelemetry() const
{
    SfzSamplerTelemetry t{};
    t.activeVoices     = telemetryActiveVoices_.load(std::memory_order_relaxed);
    t.lastRoundRobin   = telemetryLastRR_.load(std::memory_order_relaxed);
    t.lastDynamicScale = telemetryLastScale_.load(std::memory_order_relaxed);
    t.cymbalWashLevel  = telemetryCymbalWash_.load(std::memory_order_relaxed);
    t.activeKeymap     = static_cast<KitKeymap>(activeKeymap_.load(std::memory_order_relaxed));
    t.loadingInProgress = loadingInProgress_.load(std::memory_order_acquire);

#if defined(GROOVEMIND_HAS_DUSK_FIZZ) && GROOVEMIND_HAS_DUSK_FIZZ
    t.duskFizzAvailable  = true;
    t.sfzLoaded          = sfizzLoaded_.load(std::memory_order_acquire);
    t.regionCount        = sfizzRegionCount_.load(std::memory_order_relaxed);
    t.autoRoutedMultiOut = sfizzAutoMultiOut_.load(std::memory_order_relaxed);
#else
    t.duskFizzAvailable  = false;
    t.sfzLoaded          = false;
#endif

    {
        std::lock_guard<std::mutex> lock(metadataMutex_);
        t.kitName   = loadedKitName_;
        t.kitPath   = loadedKitPath_;
        t.lastError = lastError_;
    }
    return t;
}

} // namespace groovemind
