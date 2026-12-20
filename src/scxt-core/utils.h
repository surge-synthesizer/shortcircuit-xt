/*
 * Shortcircuit XT - a Surge Synth Team product
 *
 * A fully featured creative sampler, available as a standalone
 * and plugin for multiple platforms.
 *
 * Copyright 2019 - 2026, Various authors, as described in the github
 * transaction log.
 *
 * This source file and all other files in the shortcircuit-xt repo outside of
 * `libs/` are licensed under the MIT license, available in the
 * file LICENSE or at https://opensource.org/license/mit.
 *
 * As some dependencies of ShortcircuitXT are released under the GNU General
 * Public License 3, if you distribute a binary of ShortcircuitXT
 * without breaking those dependencies, the combined work must be
 * distributed under GPL3.
 *
 * ShortcircuitXT is inspired by, and shares a small amount of code with,
 * the commercial product Shortcircuit 1 and 2, released by VemberTech
 * in the mid 2000s. The code for Shortcircuit 2 was opensourced in
 * 2020 at the outset of this project.
 *
 * All source for ShortcircuitXT is available at
 * https://github.com/surge-synthesizer/shortcircuit-xt
 */
#ifndef SCXT_SRC_SCXT_CORE_UTILS_H
#define SCXT_SRC_SCXT_CORE_UTILS_H

#include "fmt/core.h"
#include <string>
#include <sstream>
#include <cctype>
#include <atomic>
#include <functional>
#include <filesystem>
#include <thread>
#include <array>
#include <set>

#include <iostream>
#include <map>
#include <thread>
#include "unordered_map"
#include "filesystem/import.h"
#include <cassert>
#include <limits>
#include <optional>

namespace scxt
{
/**
 * This is just a little class to make sure we can have IDs for all of our items
 * which are quick to copy but type differentiated so we don't accidentally use
 * a ZoneID on a Sample or some such.
 */
template <int32_t idType_v> struct ID
{
    int32_t id{-1};
    int32_t idType{idType_v};

    static int32_t nextID;
    bool isValid() { return id > 0; }
    static ID<idType_v> next()
    {
        ID<idType_v> res;
        res.id = nextID;
        nextID++;
        return res;
    }

    static void guaranteeNextAbove(const ID<idType_v> &other)
    {
        if (nextID <= other.id)
            nextID = other.id + 1;
    }

    bool operator==(const ID<idType_v> &other) const { return (id == other.id); }
    bool operator!=(const ID<idType_v> &other) const { return !(id == other.id); }

    const std::string to_string() const { return fmt::format("{}::{}", display_name(), id); }
    const std::string display_name() const { return "ERROR(" + std::to_string(idType) + ")"; }
};

template <int idType> int32_t ID<idType>::nextID{1};

typedef ID<2> PatchID;
template <> inline const std::string PatchID::display_name() const { return "Patch"; }
typedef ID<3> PartID;
template <> inline const std::string PartID::display_name() const { return "Part"; }
typedef ID<4> GroupID;
template <> inline const std::string GroupID::display_name() const { return "Group"; }
typedef ID<5> ZoneID;
template <> inline const std::string ZoneID::display_name() const { return "Zone"; }
typedef ID<7> EngineID;
template <> inline const std::string EngineID::display_name() const { return "Engine"; }

struct SampleID
{
    static constexpr size_t md5len{32};
    char md5[md5len + 1]{};

    static constexpr int unusedAddress{-1};
    size_t pathHash{0};
    std::array<int, 3> multiAddress{unusedAddress, unusedAddress, unusedAddress};

    SampleID() { setAsInvalid(); }

    std::string to_string() const
    {
        std::string hd{"SampleID"};
        if (multiAddress[0] == unusedAddress)
            return fmt::format("{}:{}-{:016x}", hd, std::string(md5), pathHash);
        else
            return fmt::format("{}:{}-{:016x}@{}/{}/{}", hd, std::string(md5), pathHash,
                               multiAddress[0], multiAddress[1], multiAddress[2]);
    }

    bool operator==(const SampleID &other) const
    {
        return strncmp(md5, other.md5, md5len) == 0 && multiAddress[0] == other.multiAddress[0] &&
               pathHash == other.pathHash && multiAddress[1] == other.multiAddress[1] &&
               multiAddress[2] == other.multiAddress[2];
    }
    bool operator!=(const SampleID &other) const { return !(other == *this); }

    bool isValid() const { return md5[0] != 'x' && md5[1] != '\0'; }

    bool sameMD5As(const SampleID &other) const { return strncmp(md5, other.md5, md5len) == 0; }

    void setAsInvalid()
    {
        memset(md5, 0, sizeof(md5));
        std::fill(multiAddress.begin(), multiAddress.end(), unusedAddress);
        md5[0] = '!';
    }
    void setAsMD5(const std::string &m)
    {
        strncpy(md5, m.c_str(), md5len + 1);
        std::fill(multiAddress.begin(), multiAddress.end(), unusedAddress);
    }
    void setAsLegacy(int oldId)
    {
        auto ls = fmt::format("lgcy({})", oldId);
        setAsMD5(ls);
    }
    void setPathHash(const fs::path &p) { pathHash = std::hash<std::string>()(p.u8string()); }

    void setAsMD5WithAddress(const std::string &m, int a0, int a1, int a2)
    {
        strncpy(md5, m.c_str(), md5len + 1);
        multiAddress[0] = a0;
        multiAddress[1] = a1;
        multiAddress[2] = a2;
    }
};

/**
 * A class which forces move semantics and optionally runs a naive leak detector
 *
 * @tparam T - use this in the standard mixin/CRTP way namely struct A : MoveableOnly<A>
 */
template <typename T> class MoveableOnly
{
  public:
    MoveableOnly(MoveableOnly &&) = default;
    MoveableOnly(const MoveableOnly &) = delete;
    MoveableOnly &operator=(const MoveableOnly &) = delete;

  protected:
    MoveableOnly() {}
    ~MoveableOnly() = default;
};

struct SCXTError : std::runtime_error
{
    SCXTError(const std::string &w) : std::runtime_error(w) {}
};
struct SampleRateSupport
{
    virtual ~SampleRateSupport() = default;

    void setSampleRate(double sr)
    {
        if (sr == sampleRate)
            return;

        sampleRate = sr;
        sampleRateInv = 1.0 / sr;
        sync();
    }
    void setSampleRate(double sr, double sri)
    {
        if (sr == sampleRate)
            return;

        sampleRate = sr;
        sampleRateInv = sri;
        sync();
    }
    double getSampleRate() const { return sampleRate; }
    double getSampleRateInv() const { return sampleRateInv; }

    void sync()
    {
        samplerate = sampleRate;
        samplerate_inv = sampleRateInv;
        dsamplerate = sampleRate;
        dsamplerate_inv = sampleRateInv;
        onSampleRateChanged();
    }

    inline bool isSampleRateSet() { return sampleRate > 2; }
    inline void assertSampleRateSet() { assert(sampleRate > 2); }
    virtual void onSampleRateChanged() {}
    double dsamplerate, dsamplerate_inv;

    double sampleRate{1}, sampleRateInv{1};

    // TODO remove these aliase
    double samplerate, samplerate_inv;
};

struct ThreadingChecker
{
    // Counter, not a flag — BypassGuard increments/decrements so nested scopes
    // don't have an inner guard's destructor clear an outer guard's state.
    std::atomic<int> bypassThreadChecks{0};

    std::thread::id serialThreadId{}, audioThreadId{};
    std::set<std::thread::id> clientThreadIds{};
    void addAsAClientThread() { clientThreadIds.insert(std::this_thread::get_id()); }
    void addAsAClientThread(std::thread::id tid) { clientThreadIds.insert(tid); }
    void removeAsAClientThread() { clientThreadIds.erase(std::this_thread::get_id()); }
    inline bool isClientThread() const
    {
#if BUILD_IS_DEBUG
        return (bypassThreadChecks > 0 ||
                (clientThreadIds.find(std::this_thread::get_id()) != clientThreadIds.end()));
#else
        return true;
#endif
    }
    void registerAsSerialThread() { serialThreadId = std::this_thread::get_id(); }
    inline bool isSerialThread() const
    {
#if BUILD_IS_DEBUG
        return (bypassThreadChecks > 0 || serialThreadId == std::this_thread::get_id());
#else
        return true;
#endif
    }
    void registerAsAudioThread() { audioThreadId = std::this_thread::get_id(); }
    inline bool isAudioThread() const
    {
#if BUILD_IS_DEBUG
        return (bypassThreadChecks > 0 || audioThreadId == std::thread::id() ||
                audioThreadId == std::this_thread::get_id());
#else
        return true;
#endif
    }

    std::string threadName()
    {
#if BUILD_IS_DEBUG
        auto tid = std::this_thread::get_id();
        if (tid == audioThreadId)
            return "audio";
        if (tid == serialThreadId)
            return "serial";
        if (clientThreadIds.find(tid) != clientThreadIds.end())
            return "client";
        return "unknown";
#else
        return {};
#endif
    }

    // RAII guard that increments bypassThreadChecks on entry and decrements on
    // exit. Nestable: inner guard's destructor only takes the count down one
    // step, so an outer scope keeps the bypass live.
    struct BypassGuard
    {
        ThreadingChecker &checker;
        explicit BypassGuard(ThreadingChecker &c) : checker(c) { checker.bypassThreadChecks++; }
        ~BypassGuard() { checker.bypassThreadChecks--; }
        BypassGuard(const BypassGuard &) = delete;
        BypassGuard &operator=(const BypassGuard &) = delete;
    };
    [[nodiscard]] BypassGuard bypassChecksInScope() { return BypassGuard(*this); }
};

void postToLog(const std::string &s);
std::string getFullLog();
std::string logTimestamp();

#define SCLOG_IF(x, ...)                                                                           \
    {                                                                                              \
        if constexpr (scxt::log::x)                                                                \
        {                                                                                          \
            std::ostringstream oss_macr;                                                           \
            oss_macr << __FILE__ << ":" << __LINE__ << " [" << #x << " | " << scxt::logTimestamp() \
                     << "] " << __VA_ARGS__ << "\n";                                               \
            scxt::postToLog(oss_macr.str());                                                       \
        }                                                                                          \
    }

#define SCLOG_WFUNC_IF(x, ...) {SCLOG_IF(x, __func__ << " " << __VA_ARGS__)}

#define SCLOG_ONCE_IF(x, ...)                                                                      \
    {                                                                                              \
        if constexpr (scxt::log::x)                                                                \
        {                                                                                          \
            static bool x842132{false};                                                            \
            if (!x842132)                                                                          \
            {                                                                                      \
                SCLOG_IF(x, __VA_ARGS__);                                                          \
            }                                                                                      \
            x842132 = true;                                                                        \
        }                                                                                          \
    }

#define SCD(x) #x << "=" << (x) << " "

#define RAISE_ERROR_CONT(C, title, msg) (C).reportErrorToClient((title), (msg), __FILE__, __LINE__)

#define RAISE_ERROR_ENGINE(E, title, msg)                                                          \
    RAISE_ERROR_CONT(*((E).getMessageController()), title, msg)

#define RAISE_WARN_CONT(C, title, msg) (C).reportWarningToClient((title), (msg), __FILE__, __LINE__)
#define RAISE_INFO_CONT(C, title, msg) (C).reportInfoToClient((title), (msg), __FILE__, __LINE__)

#define RAISE_ERROR_FROM_WORKER(C, title, msg)                                                     \
    (C).reportErrorFromWorkerThread((title), (msg), __FILE__, __LINE__)

struct DebugTimeGuard
{
    std::string msg, file;
    size_t line;

    std::chrono::time_point<std::chrono::high_resolution_clock> start, laststamp;

    DebugTimeGuard(const std::string &s, const std::string fl, size_t ln)
        : msg(s), file(fl), line(ln)
    {
        start = std::chrono::high_resolution_clock::now();
        laststamp = start;
        print(-1, "Debug Timer - ");
    }
    ~DebugTimeGuard()
    {
        auto end = std::chrono::high_resolution_clock::now();
        auto dur = end - start;
        auto ms = std::chrono::duration_cast<std::chrono::microseconds>(dur);

        print(ms.count());
    }

    void stamp(const std::string &m)
    {
        auto end = std::chrono::high_resolution_clock::now();
        auto dur = end - start;
        auto ms = std::chrono::duration_cast<std::chrono::microseconds>(dur);

        auto durS = end - laststamp;
        auto msS = std::chrono::duration_cast<std::chrono::microseconds>(durS);

        laststamp = end;
        print(ms.count(), m, msS.count());
    }

    void print(int64_t t, const std::string &extraMsg = "", int64_t t2 = -1)
    {
        std::ostringstream oss_macr;
        oss_macr << file << ":" << line << " [" << scxt::logTimestamp() << "] ";
        if (t > 0)
            oss_macr << "time=" << t << " us; ";
        if (t2 > 0)
            oss_macr << " dt=" << t2 << " us; ";
        oss_macr << extraMsg << msg << "\n";
        scxt::postToLog(oss_macr.str());
    }
};

#define SCLOG_TIME(objn, msg) DebugTimeGuard objn(msg, __FILE__, __LINE__);

#define DECLARE_ENUM_STRING(E)                                                                     \
    static std::string toString##E(const E &);                                                     \
    static E fromString##E(const std::string &);

template <typename E, std::string (*F)(const E &)>
inline std::unordered_map<std::string, E> makeEnumInverse(const E &from, const E &to)
{
    std::unordered_map<std::string, E> res;
    for (auto i = (int32_t)from; i <= (int32_t)to; ++i)
    {
        res[F((E)i)] = (E)i;
    }
    return res;
}

void printStackTrace(int frameDepth = -1);

inline bool extensionStringMatches(const std::string &pes, const std::string &s)
{
    if (pes.size() != s.size())
        return false;

    auto cic = [](const auto &c1, const auto &c2) {
        if (c1 == c2)
            return true;
        else if (std::toupper(c1) == std::toupper(c2))
            return true;
        return false;
    };
    return std::equal(pes.begin(), pes.end(), s.begin(), cic);
}

inline bool extensionMatches(const fs::path &p, const std::string &s)
{
    auto pes = p.extension().u8string();
    return extensionStringMatches(pes, s);
}

/*
 * Native save dialogs don't all append the filter's extension to the name the
 * user typed - the GTK one on linux hands back "FooBaz" verbatim - which
 * leaves a patch the browser will never match again. So force it on at every
 * save-as and export site.
 *
 * This appends rather than replacing. The two only differ once the typed name
 * contains a dot, and there replace_extension discards everything after the
 * last one: a user saving "Bass 3.2" gets "Bass 3.scm" and loses half the name
 * they typed. Appending gives "Bass 3.2.scm" and can never destroy input.
 *
 * `ext` takes "scm", ".scm" or a file chooser's own "*.scm" filter, so a call
 * site can hand over the exact string it built the chooser with and the two
 * can't drift apart. A single extension only, not a ";" pattern list.
 */
inline fs::path guaranteeExtension(const fs::path &p, const std::string &ext)
{
    auto dotted = ext;
    if (!dotted.empty() && dotted.front() == '*')
        dotted = dotted.substr(1);
    if (!dotted.empty() && dotted.front() != '.')
        dotted = "." + dotted;

    // Nothing to guarantee, or nothing to guarantee it onto
    if (dotted.size() < 2 || p.empty() || p.filename().empty())
        return p;

    if (extensionMatches(p, dotted))
        return p;

    auto res = p;
    res += dotted;
    return res;
}

/*
 * A part or multi name is typed by the user but also used as a filename by a
 * plain save, so strip what no filesystem we ship on will take. An empty result
 * means there is no name to save under and the caller has to ask.
 */
inline std::string sanitizeFilename(const std::string &n)
{
    static const std::string illegal{"/\\:*?\"<>|"};
    std::string res;
    for (auto c : n)
    {
        if ((unsigned char)c < 0x20 || illegal.find(c) != std::string::npos)
            continue;
        res += c;
    }
    auto b = res.find_first_not_of(" .");
    auto e = res.find_last_not_of(" .");
    if (b == std::string::npos)
        return {};
    return res.substr(b, e - b + 1);
}

inline std::string humanReadableVersion(uint64_t v)
{
    return fmt::format("{:04x}-{:02x}-{:02x}", (v >> 16) & 0xFFFF, (v >> 8) & 0xFF, v & 0xFF);
}

bool isValidUtf(const std::string &s);

// a typed "+N" or "-N" asks for a change of N rather than the value N
inline std::optional<int64_t> parseRelativeTypein(const std::string &s)
{
    auto b = s.find_first_not_of(" \t");
    auto e = s.find_last_not_of(" \t");
    if (b == std::string::npos || (s[b] != '+' && s[b] != '-') || e == b)
        return std::nullopt;

    int64_t res{0};
    for (auto i = b + 1; i <= e; ++i)
    {
        if (!std::isdigit((unsigned char)s[i]))
            return std::nullopt;
        if (res > (std::numeric_limits<int64_t>::max() - 9) / 10)
            return std::nullopt;
        res = res * 10 + (s[i] - '0');
    }
    return s[b] == '-' ? -res : res;
}

} // namespace scxt

// Make the ID hashable so we can use it as a map key
template <int idType> struct std::hash<scxt::ID<idType>>
{
    size_t operator()(const scxt::ID<idType> &v) const { return std::hash<int>()(v.id); }
};

template <> struct std::hash<scxt::SampleID>
{
    size_t operator()(const scxt::SampleID &v) const
    {
        auto mh = std::hash<std::string>()(v.md5);
        mh ^= 0x9e3779b9 + (v.pathHash << 6) + (v.pathHash >> 2);
        for (int i = 0; i < 3; ++i)
        {
            if (v.multiAddress[i] >= 0)
            {
                mh = mh + ((v.multiAddress[i] + 1) << (i * 8));
            }
        }
        return mh;
    }
};
#endif
