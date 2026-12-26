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

#include <array>
#include <fstream>
#include <string>
#include <vector>
#include <cstdint>
#include "utils.h"
#include "exs_import.h"
#include "exs_parameters.h"
#include "sample/import_support/import_harness.h"
#include "sample/import_support/import_mapping.h"
#include "sample/import_support/import_loop.h"
#include "sample/import_support/import_envelope.h"
#include "sample/import_support/import_filter.h"
#include "sample/import_support/import_modulation.h"
#include "sample/import_support/import_numeric.h"
#include "infrastructure/filesystem_casesupport.h"
#include "dsp/processor/processor.h"
#include <cmath>

#include <messaging/messaging.h>

namespace scxt::exs_support
{
using byteData_t = std::vector<uint8_t>;

// EXS envelope time bytes (0..127) follow Logic's quartic time control, not
// the linear value/127*10 the Java ConvertWithMoss reference uses (which we
// initially mirrored — they have the same bug). Logic's max release is 10
// seconds (confirmed against Sampler); a power-law fit to readings from
// French Horns Legato.exs and Supergrain 5.exs gives k≈4 anchored at that
// upper bound:
//   v=0   -> 0 s       (hard-zeroed)
//   v=37  -> 72 ms     ✓
//   v=47  -> 188 ms    ✓
//   v=87  -> 2.20 s    ✓
//   v=115 -> 6.27 s    (formula gives 6.74 s; probably display rounding)
//   v=127 -> 10 s      (max)
// Fit: seconds = (v/127)^4 * 10.
inline float exsEnvByteToSeconds(int v)
{
    if (v <= 0)
        return 0.f;
    float frac = v / 127.f;
    return frac * frac * frac * frac * 10.f;
}

uint32_t readU32(std::ifstream &f, bool bigE)
{
    char c4[4];
    f.read(c4, 4);
    uint32_t res{0};
    if (bigE)
    {
        for (int i = 0; i < 4; ++i)
        {
            res = res << 8;
            res += (uint8_t)c4[i];
        }
    }
    else
    {
        for (int i = 3; i >= 0; --i)
        {
            res = res << 8;
            res += (uint8_t)c4[i];
        }
    }
    return res;
}

struct EXSBlock
{
    /** An instrument block. */
    static constexpr uint32_t TYPE_INSTRUMENT = 0x00;
    /** A zone block. */
    static constexpr uint32_t TYPE_ZONE = 0x01;
    /** A group block. */
    static constexpr uint32_t TYPE_GROUP = 0x02;
    /** A sample block. */
    static constexpr uint32_t TYPE_SAMPLE = 0x03;
    /** A parameters block. */
    static constexpr uint32_t TYPE_PARAMS = 0x04;
    /** An unknown block. */
    static constexpr uint32_t TYPE_UNKNOWN = 0x08;

    /** Logic keeps deleted zones, groups and samples in the file and marks them with this
     * value in the low byte of the flags field. Newer files also set bits in the upper
     * bytes (seen: 0x4000000B, 0xC000000B), so only the low byte is compared. */
    static constexpr uint32_t FLAGS_DELETED = 0x0B;

    bool isBigEndian{true};
    uint32_t type{0};
    uint32_t size{0};
    uint32_t index{0};
    uint32_t flags{0};
    std::string name;
    byteData_t content;

    // Deleted objects must still be kept in the zone/group/sample lists, since zones refer
    // to groups and samples by their position in the file.
    bool isDeleted() const { return (flags & 0xFF) == FLAGS_DELETED; }

    bool read(std::ifstream &f)
    {
#define CHECK(...)                                                                                 \
    __VA_ARGS__;                                                                                   \
    if (f.eof())                                                                                   \
        return false;

        uint8_t c;
        CHECK(f.read((char *)&c, 1));

        isBigEndian = (c == 0);

        uint8_t v1, v2, tp;
        CHECK(f.read((char *)&v1, 1));
        CHECK(f.read((char *)&v2, 1));
        CHECK(f.read((char *)&tp, 1));

        type = tp & 0x0F;

        // Known/supported header version is 1.0; anything else is unknown.
        if (!(v1 == 1 && v2 == 0))
        {
            SCLOG_IF(sampleCompoundParsers, "Unknown EXS Version: " << (int)v1 << " " << (int)v2);
            return false;
        }

        CHECK(size = readU32(f, isBigEndian));
        CHECK(index = readU32(f, isBigEndian));
        CHECK(flags = readU32(f, isBigEndian));

        char magic[4];
        CHECK(f.read(magic, 4));
        // TODO: Check

        char namec[64];
        CHECK(f.read(namec, 64));
        name = std::string(namec, strnlen(namec, sizeof(namec)));

        // size is untrusted and can be 4gb, so hold it to what is left in the file
        auto here = f.tellg();
        f.seekg(0, std::ios::end);
        size = (uint32_t)std::min((std::streamoff)size, (std::streamoff)(f.tellg() - here));
        f.seekg(here);

        content.resize(size);
        f.read((char *)(content.data()), size);
#undef CHECK
        return true;
    }
};

struct EXSObject
{
    EXSBlock within;
    EXSObject(EXSBlock in) : within(in) {}

    size_t position{0};
    // Set once any read would have run past the end of the block. Truncated
    // EXS files (or hostile ones) hit this; callers check it to ignore the block
    // rather than acting on half-parsed garbage. Group and sample blocks are still
    // kept as placeholders so the indices of the following blocks stay intact.
    bool overran{false};
    void resetPosition() { position = 0; }

    // True if `n` more bytes are available. Unlike ensure() this doesn't latch
    // overran, so it can be used for optional fields that only newer EXS
    // revisions append to a block.
    bool hasBytes(size_t n) const { return position + n <= within.content.size(); }

    // Guard every indexed read: returns false (and latches overran) when fewer
    // than `n` bytes remain. In release builds the old trailing asserts were
    // no-ops, so a truncated block was a straight heap OOB read.
    bool ensure(size_t n)
    {
        if (position + n > within.content.size())
        {
            overran = true;
            return false;
        }
        return true;
    }

    void skip(int S)
    {
        position += S;
        if (position > within.content.size())
            overran = true;
    }

    int32_t readByteToInt()
    {
        if (!ensure(1))
            return 0;
        char c = within.content[position];
        position++;
        return (int32_t)c;
    }

    uint8_t readByte()
    {
        if (!ensure(1))
            return 0;
        uint8_t c = within.content[position];
        position++;
        return c;
    }

    int16_t readS16()
    {
        if (!ensure(2))
            return 0;
        int16_t res = 0;
        if (within.isBigEndian)
        {
            for (auto i = position; i < position + 2; ++i)
            {
                res = res << 8;
                res += (uint8_t)within.content[i];
            }
        }
        else
        {
            for (auto i = (int)position + 1; i >= (int)position; --i)
            {
                res = res << 8;
                res += (uint8_t)within.content[i];
            }
        }
        position += 2;
        return res;
    }

    uint16_t readU16()
    {
        if (!ensure(2))
            return 0;
        uint32_t res = 0;
        if (within.isBigEndian)
        {
            for (auto i = position; i < position + 2; ++i)
            {
                res = res << 8;
                res += (uint8_t)within.content[i];
            }
        }
        else
        {
            for (auto i = (int)position + 1; i >= (int)position; --i)
            {
                res = res << 8;
                res += (uint8_t)within.content[i];
            }
        }
        position += 2;
        return res;
    }
    uint32_t readU32()
    {
        if (!ensure(4))
            return 0;
        uint32_t res = 0;
        if (within.isBigEndian)
        {
            for (auto i = position; i < position + 4; ++i)
            {
                res = res << 8;
                res += (uint8_t)within.content[i];
            }
        }
        else
        {
            // without this int cast at position = 0 this loop never terminates
            for (auto i = (int)position + 3; i >= (int)position; --i)
            {
                res = res << 8;
                res += (uint8_t)within.content[i];
            }
        }
        position += 4;
        return res;
    }
    std::string readStringNoTerm(size_t chars)
    {
        if (!ensure(chars))
            return {};
        // Read `chars` bytes at the current position. (The previous
        // std::string(content[position], chars) hit the (count, char) ctor:
        // content[position] copies of char (char)chars — never the field.)
        auto res =
            std::string(reinterpret_cast<const char *>(within.content.data() + position), chars);
        position += chars;
        return res;
    }
    std::string readStringNullTerm(size_t chars)
    {
        // Sloppy
        char buf[512];
        assert(chars < 512);
        if (chars >= sizeof(buf) || !ensure(chars))
        {
            overran = true;
            return {};
        }
        memset(buf, 0, sizeof(buf));
        memcpy(buf, within.content.data() + position, chars);
        position += chars;
        return std::string(buf);
    }
};
struct EXSInstrument : EXSObject
{
    EXSInstrument(EXSBlock in) : EXSObject(in) { assert(in.type == EXSBlock::TYPE_INSTRUMENT); }
};

struct EXSZone : EXSObject
{
    bool pitch;
    bool oneshot;
    bool reverse;
    int32_t key;
    int32_t fineTuning;
    int32_t pan;
    int32_t volumeAdjust;
    int32_t volumeScale;
    int32_t coarseTuning;
    int32_t keyLow;
    int32_t keyHigh;
    bool velocityRangeOn;
    int32_t velocityLow;
    int32_t velocityHigh;
    int32_t sampleStart;
    int32_t sampleEnd;
    int32_t loopStart;
    int32_t loopEnd;
    int32_t loopCrossfade;
    int32_t loopTune;
    bool loopOn;
    bool loopEqualPower;
    bool loopPlayToEndOnRelease;
    int32_t loopDirection;
    int32_t flexOptions;
    int32_t flexSpeed;
    int32_t tailTune;
    int32_t output;
    int32_t groupIndex;
    int32_t sampleIndex;
    int32_t sampleFadeOut = 0;
    int32_t offset = 0;

    EXSZone(EXSBlock in) : EXSObject(in)
    {
        assert(within.type == EXSBlock::TYPE_ZONE);
        parse();
    }
    void parse()
    {
        resetPosition();
        int zoneOpts = readByteToInt();
        pitch = (zoneOpts & 1 << 1) == 0;
        oneshot = (zoneOpts & 1 << 0) != 0;
        reverse = (zoneOpts & 1 << 2) != 0;
        velocityRangeOn = (zoneOpts & 1 << 3) != 0;

        key = readByteToInt();
        fineTuning = decodeTwosComplement(readByte());
        pan = decodeTwosComplement(readByte());
        volumeAdjust = decodeTwosComplement(readByte());
        volumeScale = readByteToInt();
        keyLow = readByteToInt();
        keyHigh = readByteToInt();
        skip(1);
        velocityLow = readByteToInt();
        velocityHigh = readByteToInt();
        skip(1);
        sampleStart = (int)readU32();
        sampleEnd = (int)readU32();
        loopStart = (int)readU32();
        loopEnd = (int)readU32();
        loopCrossfade = (int)readU32();
        loopTune = readByteToInt();

        int loopOptions = readByteToInt();
        loopOn = (loopOptions & 1) != 0;
        loopEqualPower = (loopOptions & 2) != 0;
        loopPlayToEndOnRelease = (loopOptions & 4) != 0;

        loopDirection = readByteToInt();
        skip(42);
        flexOptions = readByteToInt();
        flexSpeed = readByteToInt();
        tailTune = readByteToInt();
        coarseTuning = decodeTwosComplement(readByte());

        skip(1);

        output = readByteToInt();
        if ((zoneOpts & 1 << 6) == 0)
            output = -1;

        skip(5);

        groupIndex = (int)readU32();
        sampleIndex = (int)readU32();
    }

    static int32_t decodeTwosComplement(uint8_t value)
    {
        return (value & 0x80) != 0 ? value - 256 : value;
    }
};

struct EXSGroup : EXSObject
{
    int32_t volume = 0;
    int32_t pan = 0;
    int32_t polyphony = 0; // = Max
    int32_t exclusive = 0;
    int32_t minVelocity = 0;
    int32_t maxVelocity = 127;
    int32_t sampleSelectRandomOffset = 0;
    int32_t releaseTriggerTime = 0;
    int32_t velocityRangExFade = 0;
    int32_t velocityRangExFadeType = 0;
    int32_t keyrangExFadeType = 0;
    int32_t keyrangExFade = 0;
    int32_t enableByTempoLow = 80;
    int32_t enableByTempoHigh = 140;
    int32_t cutoffOffset = 0;
    int32_t resoOffset = 0;
    int32_t env1AttackOffset = 0;
    int32_t env1DecayOffset = 0;
    int32_t env1SustainOffset = 0;
    int32_t env1ReleaseOffset = 0;
    bool releaseTrigger = false;
    int32_t output = 0;
    int32_t enableByNoteValue = 0;
    int32_t roundRobinGroupPos = -1;
    int32_t enableByType = 0;
    int32_t enableByControlValue = 0;
    int32_t enableByControlLow = 0;
    int32_t enableByControlHigh = 0;
    int32_t startNote = 0;
    int32_t endNote = 127;
    int32_t enableByMidiChannel = 0;
    int32_t enableByArticulationValue = 0;
    int32_t enableByBenderLow = 0;
    int32_t enableByBenderHigh = 0;
    int32_t env1HoldOffset = 0;
    int32_t env2AttackOffset = 0;
    int32_t env2DecayOffset = 0;
    int32_t env2SustainOffset = 0;
    int32_t env2ReleaseOffset = 0;
    int32_t env2HoldOffset = 0;
    int32_t env1DelayOffset = 0;
    int32_t env2DelayOffset = 0;

    bool mute = false;
    bool releaseTriggerDecay = false;
    bool fixedSampleSelect = false;

    bool enableByNote = false;
    bool enableByRoundRobin = false;
    bool enableByControl = false;
    bool enableByBend = false;
    bool enableByChannel = false;
    bool enableByArticulation = false;
    bool enablebyTempo = false;

    EXSGroup(EXSBlock in) : EXSObject(in)
    {
        assert(within.type == EXSBlock::TYPE_GROUP);
        parse();
    }
    void parse()
    {
        resetPosition();
        volume = readByteToInt();
        pan = readByteToInt();
        polyphony = readByteToInt();
        int options = readByteToInt();
        mute = (options & 16) > 0;                // 0 = OFF, 1 = ON
        releaseTriggerDecay = (options & 64) > 0; // 0 = OFF, 1 = ON
        fixedSampleSelect = (options & 128) > 0;  // 0 = OFF, 1 = ON

        exclusive = readByteToInt();
        minVelocity = readByteToInt();
        maxVelocity = readByteToInt();
        sampleSelectRandomOffset = readByteToInt();

        skip(8);

        releaseTriggerTime = readU16();

        skip(14);

        velocityRangExFade = readByteToInt() - 128;
        velocityRangExFadeType = readByteToInt();
        keyrangExFadeType = readByteToInt();
        keyrangExFade = readByteToInt() - 128;

        skip(2);

        enableByTempoLow = readByteToInt();
        enableByTempoHigh = readByteToInt();

        skip(1);

        cutoffOffset = readByteToInt();
        skip(1);

        resoOffset = readByteToInt();
        skip(12);

        env1AttackOffset = (int)readU32();
        env1DecayOffset = (int)readU32();
        env1SustainOffset = (int)readU32();
        env1ReleaseOffset = (int)readU32();

        // Everything below was appended in later EXS revisions. Group blocks come in
        // different sizes (e.g. 72, 76 or 85..86 bytes of content in older files), so
        // read each field only if it is present and keep the defaults otherwise.
        if (hasBytes(2))
        {
            skip(1);
            releaseTrigger = readByteToInt() > 0;
        }
        if (hasBytes(1))
            output = readByteToInt();
        if (hasBytes(1))
            enableByNoteValue = readByteToInt();
        if (hasBytes(8))
        {
            skip(4);
            roundRobinGroupPos = (int)readU32();
        }
        if (hasBytes(1))
        {
            enableByType = readByteToInt();
            enableByNote = enableByType == 1;
            enableByRoundRobin = enableByType == 2;
            enableByControl = enableByType == 3;
            enableByBend = enableByType == 4;
            enableByChannel = enableByType == 5;
            enableByArticulation = enableByType == 6;
            enablebyTempo = enableByType == 7;
        }
        if (hasBytes(1))
            enableByControlValue = readByteToInt();
        if (hasBytes(2))
        {
            enableByControlLow = readByteToInt();
            enableByControlHigh = readByteToInt();
        }
        if (hasBytes(2))
        {
            startNote = readByteToInt();
            endNote = readByteToInt();
        }
        if (hasBytes(2))
        {
            enableByMidiChannel = readByteToInt();
            enableByArticulationValue = readByteToInt();
        }

        // In the shorter blocks (up to 86 bytes of content) the keyswitch note is
        // stored at offset 85 instead of 75.
        if (enableByNote && within.content.size() <= 86)
            enableByNoteValue = enableByControlValue;
    }
};

struct EXSSample : EXSObject
{
    int waveDataStart;
    int length;
    int sampleRate;
    int bitDepth;
    int channels;
    int channels2;
    std::string type;
    int size;
    bool isCompressed = false;
    std::string filePath;
    std::string fileName;

    EXSSample(EXSBlock in) : EXSObject(in)
    {
        assert(in.type == EXSBlock::TYPE_SAMPLE);
        assert(in.size);
        parse();
    }
    void parse()
    {
        resetPosition();
        waveDataStart = readU32();
        length = readU32();
        sampleRate = readU32();
        bitDepth = readU32();

        channels = readU32();
        channels2 = readU32();

        skip(4);

        type = readStringNoTerm(4);
        size = readU32();
        isCompressed = readU32() > 0;

        skip(40);

        filePath = readStringNullTerm(256);

        // Newer EXS revisions append a 256 byte file name. If it is missing (older,
        // shorter blocks) or empty, the name from the block header is used.
        fileName = within.name;
        if (hasBytes(256))
        {
            auto longName = readStringNullTerm(256);
            if (!longName.empty())
                fileName = longName;
        }
    }
};

struct EXSParameters : EXSObject
{
    // Sparse map of (param-id -> int16 value). Named ids live in
    // exs_parameters.h; see that header (and ConvertWithMoss's
    // EXS24Parameters.java which it was transcribed from) for what each id
    // means.
    std::map<uint16_t, int16_t> params;

    // Typed accessor: returns the stored value if present, otherwise
    // `defaultVal`. Use the EXSParam enum so call sites read declaratively.
    int16_t get(EXSParam id, int16_t defaultVal = 0) const
    {
        auto it = params.find(static_cast<uint16_t>(id));
        return it != params.end() ? it->second : defaultVal;
    }
    bool has(EXSParam id) const { return params.find(static_cast<uint16_t>(id)) != params.end(); }

    EXSParameters(EXSBlock in) : EXSObject(in)
    {
        assert(in.type == EXSBlock::TYPE_PARAMS);
        assert(in.size);
        parse();
    }
    void parse()
    {
        int paramCount = (int)readU32();
        if (paramCount < 0)
            return;

        // After the 4-byte count we just consumed, the chunk holds
        // `paramCount` 1-byte IDs followed by `paramCount` 2-byte LE values.
        // Offset both lookups by the current position so we read from
        // *after* the count, not from byte 0 of the chunk (which is the
        // count itself).
        const auto idsBase = position;
        const auto valuesBase = position + paramCount;

        // paramCount is untrusted: bail if the declared block (ids + values)
        // doesn't fit, rather than indexing content[] out of bounds.
        if (valuesBase + 2 * (size_t)paramCount > within.content.size())
        {
            overran = true;
            return;
        }

        for (int i = 0; i < paramCount; i++)
        {
            int paramId = within.content[idsBase + i] & 0xFF;
            if (paramId != 0)
            {
                auto offset = valuesBase + 2 * i;
                int16_t value = within.content[offset] | (within.content[offset + 1] << 8);
                params[paramId] = value;
            }
        }

        position += 3 * (size_t)paramCount;
        if (position < within.size)
        {
            paramCount = (int)readU32();
            if (paramCount > 0)
            {
                while (!overran && position < within.size)
                {
                    auto id = readU16();
                    auto val = readS16();
                    if (id != 0)
                    {
                        params[id] = val;
                    }
                }
            }
        }
    }
};
;

struct EXSInfo
{
    std::vector<EXSZone> zones;
    std::vector<EXSGroup> groups;
    std::vector<EXSSample> samples;
    std::optional<EXSParameters> parameters;
};

EXSInfo parseEXS(const fs::path &p)
{
    SCLOG_IF(sampleCompoundParsers, "Importing EXS from " << p.u8string());
    std::ifstream inputFile(p, std::ios_base::binary);

    auto block = EXSBlock();
    std::vector<EXSZone> zones;
    std::vector<EXSGroup> groups;
    std::vector<EXSSample> samples;
    std::optional<EXSParameters> parameters;

    while (block.read(inputFile))
    {
        switch (block.type)
        {
        case EXSBlock::TYPE_INSTRUMENT:
        {
            auto inst = EXSInstrument(block);
        }
        break;
        case EXSBlock::TYPE_ZONE:
        {
            auto z = EXSZone(block);
            if (z.overran)
            {
                SCLOG_IF(sampleCompoundParsers, "Skipping truncated EXS zone block");
            }
            else
            {
                zones.push_back(std::move(z));
            }
        }
        break;
        case EXSBlock::TYPE_GROUP:
        {
            // Zones refer to groups by index, so truncated (and deleted) groups are kept
            // as placeholders; dropping them would shift all following groups.
            auto g = EXSGroup(block);
            if (g.overran)
            {
                SCLOG_IF(sampleCompoundParsers, "Truncated EXS group block, keeping placeholder");
            }
            groups.push_back(std::move(g));
        }
        break;
        case EXSBlock::TYPE_SAMPLE:
        {
            // Same for samples: keep truncated blocks so sample indices stay intact.
            auto s = EXSSample(block);
            if (s.overran)
            {
                SCLOG_IF(sampleCompoundParsers, "Truncated EXS sample block, keeping placeholder");
            }
            samples.push_back(std::move(s));
        }
        break;
        case EXSBlock::TYPE_PARAMS:
        {
            parameters = EXSParameters(block);
        }
        break;
        default:
        {
            // SCLOG_IF(sampleCompoundParsers, "Un-parsed EXS block type " << block.type);
            break;
        }
        }
    }

    auto res = EXSInfo();
    res.zones = zones;
    res.groups = groups;
    res.samples = samples;
    res.parameters = parameters;
    return res;
}

std::vector<EXSCompoundElement> getEXSCompoundElements(const fs::path &p)
{
    auto info = parseEXS(p);
    std::vector<EXSCompoundElement> res;
    int idx = 0;
    for (const auto &s : info.samples)
    {
        // Skip deleted and truncated samples, but keep counting so the index still
        // matches the position used by loadSampleFromEXS.
        if (!s.within.isDeleted() && !s.overran)
            res.push_back({s.within.name, idx});
        idx++;
    }
    return res;
}

// the stored absolute path, then beside the .exs for instruments moved between machines
static std::array<fs::path, 2> sampleCandidates(const fs::path &exsPath, const EXSSample &s)
{
    return {fs::path{s.filePath} / s.fileName, exsPath.parent_path() / s.fileName};
}

std::optional<scxt::SampleID> loadSampleFromEXS(const fs::path &p, int sampleIndex,
                                                sample::SampleManager *sm)
{
    auto info = parseEXS(p);
    if (sampleIndex < 0 || sampleIndex >= info.samples.size())
        return std::nullopt;

    auto &s = info.samples[sampleIndex];
    if (s.within.isDeleted() || s.overran)
        return std::nullopt;

    auto candidates = sampleCandidates(p, s);
    for (const auto &c : candidates)
    {
        if (auto onDisk = infrastructure::caseInsensitiveResolve(c))
            return sm->loadSampleByPath(*onDisk);
    }
    // a miss keeps the stored path so the load still reports it
    return sm->loadSampleByPath(candidates[0]);
}

// Holds dedup state for EXS mod-slot warnings across all zones of one import.
struct ExsModWarnings
{
    std::set<int> reportedSources;
    std::set<int> reportedDests;
    // Set when a MOD slot explicitly routes Env 2 (-14) → Filter Cutoff (8).
    // Used to suppress the implicit env2→cutoff fallback so we don't duplicate.
    bool routedEnv2ToCutoff{false};
};

// Apply the 11 EXS mod-matrix slots to a zone. Source/destination enum
// interpretations below are best-effort: the EXS24 format isn't formally
// documented and our reference (ConvertWithMoss) doesn't translate these
// slots either. Refine as we encounter real files.
static void applyExsModSlots(engine::Zone &zone, import_support::ImporterContext &ctx,
                             const std::optional<EXSParameters> &params,
                             import_support::EGHandle egAmpHandle,
                             import_support::EGHandle egFilHandle,
                             import_support::FilterHandle filterHandle, ExsModWarnings &warn)
{
    if (!params.has_value())
        return;

    struct SlotDef
    {
        EXSParam dest, source, via, amountLo, amountHi, srcInvert, bypass;
    };
    static const SlotDef slots[] = {
        {EXSParam::MOD1_DESTINATION, EXSParam::MOD1_SOURCE, EXSParam::MOD1_VIA,
         EXSParam::MOD1_AMOUNT_LOW, EXSParam::MOD1_AMOUNT_HIGH, EXSParam::MOD1_SRC_INVERT,
         EXSParam::MOD1_BYPASS},
        {EXSParam::MOD2_DESTINATION, EXSParam::MOD2_SOURCE, EXSParam::MOD2_VIA,
         EXSParam::MOD2_AMOUNT_LOW, EXSParam::MOD2_AMOUNT_HIGH, EXSParam::MOD2_SRC_INVERT,
         EXSParam::MOD2_BYPASS},
        {EXSParam::MOD3_DESTINATION, EXSParam::MOD3_SOURCE, EXSParam::MOD3_VIA,
         EXSParam::MOD3_AMOUNT_LOW, EXSParam::MOD3_AMOUNT_HIGH, EXSParam::MOD3_SRC_INVERT,
         EXSParam::MOD3_BYPASS},
        {EXSParam::MOD4_DESTINATION, EXSParam::MOD4_SOURCE, EXSParam::MOD4_VIA,
         EXSParam::MOD4_AMOUNT_LOW, EXSParam::MOD4_AMOUNT_HIGH, EXSParam::MOD4_SRC_INVERT,
         EXSParam::MOD4_BYPASS},
        {EXSParam::MOD5_DESTINATION, EXSParam::MOD5_SOURCE, EXSParam::MOD5_VIA,
         EXSParam::MOD5_AMOUNT_LOW, EXSParam::MOD5_AMOUNT_HIGH, EXSParam::MOD5_SRC_INVERT,
         EXSParam::MOD5_BYPASS},
        {EXSParam::MOD6_DESTINATION, EXSParam::MOD6_SOURCE, EXSParam::MOD6_VIA,
         EXSParam::MOD6_AMOUNT_LOW, EXSParam::MOD6_AMOUNT_HIGH, EXSParam::MOD6_SRC_INVERT,
         EXSParam::MOD6_BYPASS},
        {EXSParam::MOD7_DESTINATION, EXSParam::MOD7_SOURCE, EXSParam::MOD7_VIA,
         EXSParam::MOD7_AMOUNT_LOW, EXSParam::MOD7_AMOUNT_HIGH, EXSParam::MOD7_SRC_INVERT,
         EXSParam::MOD7_BYPASS},
        {EXSParam::MOD8_DESTINATION, EXSParam::MOD8_SOURCE, EXSParam::MOD8_VIA,
         EXSParam::MOD8_AMOUNT_LOW, EXSParam::MOD8_AMOUNT_HIGH, EXSParam::MOD8_SRC_INVERT,
         EXSParam::MOD8_BYPASS},
        {EXSParam::MOD9_DESTINATION, EXSParam::MOD9_SOURCE, EXSParam::MOD9_VIA,
         EXSParam::MOD9_AMOUNT_LOW, EXSParam::MOD9_AMOUNT_HIGH, EXSParam::MOD9_SRC_INVERT,
         EXSParam::MOD9_BYPASS},
        {EXSParam::MOD10_DESTINATION, EXSParam::MOD10_SOURCE, EXSParam::MOD10_VIA,
         EXSParam::MOD10_AMOUNT_LOW, EXSParam::MOD10_AMOUNT_HIGH, EXSParam::MOD10_SRC_INVERT,
         EXSParam::MOD10_BYPASS},
        {EXSParam::MOD11_DESTINATION, EXSParam::MOD11_SOURCE, EXSParam::MOD11_VIA,
         EXSParam::MOD11_AMOUNT_LOW, EXSParam::MOD11_AMOUNT_HIGH, EXSParam::MOD11_SRC_INVERT,
         EXSParam::MOD11_BYPASS},
    };

    // EXS24 source enum → ImportedSource. Values verified against a Logic
    // EXS instrument's mod-matrix UI (see exs_import notes). Sources can be
    // negative; -1 is "no source".
    auto mapSource = [&](int s) -> std::optional<import_support::ImportedSource> {
        switch (s)
        {
        case 1:
            return import_support::ImportedSource::modWheel();
        case -3:
            return import_support::ImportedSource::velocity();
        case -4:
            return import_support::ImportedSource::keyTrack();
        case -13:
            return egAmpHandle.egSlot >= 0
                       ? std::optional{import_support::ImportedSource::fromEG(egAmpHandle)}
                       : std::nullopt;
        case -14:
            return egFilHandle.egSlot >= 0
                       ? std::optional{import_support::ImportedSource::fromEG(egFilHandle)}
                       : std::nullopt;
        default:
            return std::nullopt;
        }
    };

    // EXS24 destination enum → ImportedTarget. Verified values: 8 = Filter 1
    // Cutoff, 9 = Filter 1 Resonance. Others (pitch/vol/pan) are still
    // best-effort and may need refinement.
    auto mapDest = [&](int d) -> std::optional<import_support::ImportedTarget> {
        switch (d)
        {
        case 1: // best-effort: Pitch
            return import_support::ImportedTarget::pitch();
        case 8: // Filter 1 Cutoff
            if (filterHandle.procSlot < 0)
                return std::nullopt;
            return import_support::ImportedTarget::filter(filterHandle,
                                                          import_support::FilterParam::Cutoff);
        case 9: // Filter 1 Resonance
            if (filterHandle.procSlot < 0)
                return std::nullopt;
            return import_support::ImportedTarget::filter(filterHandle,
                                                          import_support::FilterParam::Resonance);
        case 4: // best-effort: Volume
            return import_support::ImportedTarget::zoneAmplitude();
        case 5: // best-effort: Pan
            return import_support::ImportedTarget::zonePan();
        default:
            return std::nullopt;
        }
    };

    // Target-native depth scale per destination enum (used to turn the EXS
    // percent into a target-native depth that addImportedModRoute then
    // normalizes back). Mirrors the (max-min) ranges in import_modulation.
    auto destDepthScale = [](int d) -> float {
        switch (d)
        {
        case 1:
            return 192.f; // pitch
        case 4:
            return 72.f; // amp dB
        case 5:
            return 2.f; // pan
        case 8:
            return 130.f; // cutoff
        case 9:
            return 1.f; // resonance
        default:
            return 1.f;
        }
    };

    for (const auto &sd : slots)
    {
        if (!params->has(sd.dest) || !params->has(sd.source))
            continue;
        if (params->has(sd.bypass) && params->get(sd.bypass) != 0)
            continue;

        int srcEnum = params->get(sd.source);
        int destEnum = params->get(sd.dest);
        // Inactive slot: -1 (Logic "no source/no dest") or 0.
        if (destEnum <= 0 || srcEnum == -1 || srcEnum == 0)
            continue;

        auto src = mapSource(srcEnum);
        if (!src)
        {
            if (warn.reportedSources.insert(srcEnum).second)
                ctx.unsupported("EXS mod source", std::to_string(srcEnum));
            continue;
        }
        auto tgt = mapDest(destEnum);
        if (!tgt)
        {
            if (warn.reportedDests.insert(destEnum).second)
                ctx.unsupported("EXS mod dest", std::to_string(destEnum));
            continue;
        }

        // amount: stored as percent × 10. amtLo is the depth at via=0 (or the
        // only depth when via is absent); amtHi is the depth at via=max. When
        // via is set we emit *two* mod rows so the SCXT matrix can rebuild the
        // Logic UI's range:
        //   row A: src → target with depth amtLo            (always-active base)
        //   row B: src → target via VIA, depth (amtHi-amtLo) (velocity-scaled adder)
        int rawLo = params->has(sd.amountLo) ? params->get(sd.amountLo) : 0;
        int rawHi = params->has(sd.amountHi) ? params->get(sd.amountHi) : 0;
        const float scale = destDepthScale(destEnum);
        float baseDepth = (float)rawLo / 1000.f * scale;
        if (params->has(sd.srcInvert) && params->get(sd.srcInvert) != 0)
            baseDepth = -baseDepth;

        int viaEnum = params->has(sd.via) ? params->get(sd.via) : -1;
        std::optional<import_support::ImportedSource> viaSrc;
        if (viaEnum != -1 && viaEnum != 0)
        {
            viaSrc = mapSource(viaEnum);
            if (!viaSrc)
            {
                if (warn.reportedSources.insert(viaEnum).second)
                    ctx.unsupported("EXS mod via source", std::to_string(viaEnum));
            }
        }

        import_support::addImportedModRoute(zone, ctx,
                                            {
                                                .source = *src,
                                                .target = *tgt,
                                                .depth = baseDepth,
                                            });

        if (viaSrc.has_value())
        {
            float viaDelta = (float)(rawHi - rawLo) / 1000.f * scale;
            import_support::addImportedModRoute(zone, ctx,
                                                {
                                                    .source = *src,
                                                    .via = viaSrc,
                                                    .target = *tgt,
                                                    .depth = viaDelta,
                                                });
        }

        if (srcEnum == -14 && destEnum == 8)
            warn.routedEnv2ToCutoff = true;
    }
}

bool importEXS(const fs::path &p, engine::Engine &e)
{
    import_support::ImporterContext ctx(e, "Loading EXS '" + p.filename().u8string() + "'");

    auto info = parseEXS(p);

    if (info.zones.empty())
        ctx.raise("EXS Parse Warning", "Parsed file contains no zones");
    if (info.samples.empty())
        ctx.raise("EXS Parse Warning", "Parsed file contains no sample references");

    std::vector<int> groupIndexByOrder;
    std::vector<SampleID> sampleIDByOrder;

    // Push a SampleID for every EXS sample so downstream zone lookups by
    // index stay in range. Failed loads become an invalid SampleID (and a
    // raised error); zones that reference them will skip with a clear error.
    for (auto &s : info.samples)
    {
        // Deleted and truncated samples keep their slot (invalid SampleID) so the
        // indices of the following samples stay intact.
        if (s.within.isDeleted())
        {
            sampleIDByOrder.push_back(SampleID{});
            continue;
        }
        if (s.overran)
        {
            ctx.raise("EXS Sample Skipped", "Sample block '" + s.within.name + "' is truncated");
            sampleIDByOrder.push_back(SampleID{});
            continue;
        }

        auto [absolutePath, siblingPath] = sampleCandidates(p, s);
        if (auto lsid = ctx.loadSampleFromDisk({absolutePath, siblingPath}))
        {
            sampleIDByOrder.push_back(*lsid);
        }
        else
        {
            ctx.raise("EXS Sample Not Found", "Could not locate '" + s.fileName +
                                                  "'. Tried: " + absolutePath.u8string() + " and " +
                                                  siblingPath.u8string());
            sampleIDByOrder.push_back(SampleID{});
        }
    }

    // Group-level config (volume/pan to GroupOutputInfo, polyphony to playMode,
    // exclusive to choke-group ID). Bumps Part::numExclusiveGroups for any
    // non-zero exclusive IDs we've seen.
    int maxExclusive = 0;
    for (auto &g : info.groups)
    {
        // Deleted and truncated groups keep their slot as -1 so the indices stay
        // aligned. Zones pointing to them are treated like ungrouped zones below.
        if (g.within.isDeleted() || g.overran)
        {
            if (g.overran && !g.within.isDeleted())
                ctx.raise("EXS Group Skipped", "Group block '" + g.within.name + "' is truncated");
            groupIndexByOrder.push_back(-1);
            continue;
        }

        int scxtGid = ctx.addGroup(g.within.name);
        groupIndexByOrder.push_back(scxtGid);

        auto &grp = *ctx.getPart().getGroup(scxtGid);
        if (g.volume != 0)
            grp.outputInfo.amplitude = import_support::dBToCubicAttenuation((float)g.volume);
        if (g.pan != 0)
            grp.outputInfo.pan = g.pan / 50.f;

        if (g.polyphony == 1)
        {
            grp.outputInfo.playMode = engine::Group::PlayMode::MONO;
        }
        else if (g.polyphony > 1)
        {
            grp.outputInfo.hasIndependentPolyLimit = true;
            grp.outputInfo.polyLimit = g.polyphony;
        }
        // polyphony == 0: leave defaults (POLY, no limit).

        if (g.exclusive > 0)
        {
            grp.outputInfo.exclusiveGroup = g.exclusive;
            if (g.exclusive > maxExclusive)
                maxExclusive = g.exclusive;
        }
    }
    if (maxExclusive > 0)
    {
        auto &cfg = ctx.getPart().configuration;
        if (maxExclusive > cfg.numExclusiveGroups)
            cfg.numExclusiveGroups = maxExclusive;
    }

    // --- Global "parameters block" wiring ----------------------------------
    //
    // Logic stores program-wide settings (master tune, pitch-bend range,
    // global filter, global ENV1=amp / ENV2=filter envelopes) in the
    // parameters chunk. SCXT doesn't have a program-level filter or
    // envelope, so we project these onto every zone — every zone gets the
    // same ENV1/ENV2 + filter, and the global filter envelope (ENV2) is
    // wired to filter cutoff via a mod route.
    //
    // Param IDs are in exs_parameters.h (named from ConvertWithMoss's
    // EXS24Parameters.java); conversions follow the same reference unless
    // noted.
    const bool haveParams = info.parameters.has_value();
    const auto &params = info.parameters;

    float globalTuneSemis = 0;
    if (haveParams)
    {
        int coarse = params->get(EXSParam::COARSE_TUNE);
        int fine = params->get(EXSParam::FINE_TUNE);
        globalTuneSemis = coarse + import_support::centsToSemitones((float)fine);
    }

    float globalPbUp = 2, globalPbDown = -2;
    bool haveGlobalPb = false;
    if (haveParams && params->has(EXSParam::PITCH_BEND_UP))
    {
        haveGlobalPb = true;
        int up = params->get(EXSParam::PITCH_BEND_UP, 2);
        int down = params->get(EXSParam::PITCH_BEND_DOWN, -1);
        globalPbUp = (float)up;
        // EXS convention: PITCH_BEND_DOWN == -1 means "match PITCH_BEND_UP"
        // exs holds the down range as a magnitude, scxt as the signed offset reached
        globalPbDown = -(float)((down == -1) ? up : down);
    }
    if (haveGlobalPb)
    {
        for (int gid : groupIndexByOrder)
        {
            if (gid < 0)
                continue; // deleted or truncated group
            auto &grp = *ctx.getPart().getGroup(gid);
            grp.outputInfo.pbUp = globalPbUp;
            grp.outputInfo.pbDown = globalPbDown;
        }
    }

    const bool filterEnabled = haveParams && params->get(EXSParam::FILTER1_TOGGLE) > 0;

    // Pre-scan: if any active MOD slot routes Env 2 (-14) → Filter Cutoff (8),
    // skip the implicit env2→cutoff fallback below. The file authored its own
    // routing and our implicit route would duplicate (and clobber) it.
    bool modSlotsRouteEnv2ToCutoff = false;
    if (haveParams)
    {
        const std::pair<EXSParam, EXSParam> modSrcDest[] = {
            {EXSParam::MOD1_SOURCE, EXSParam::MOD1_DESTINATION},
            {EXSParam::MOD2_SOURCE, EXSParam::MOD2_DESTINATION},
            {EXSParam::MOD3_SOURCE, EXSParam::MOD3_DESTINATION},
            {EXSParam::MOD4_SOURCE, EXSParam::MOD4_DESTINATION},
            {EXSParam::MOD5_SOURCE, EXSParam::MOD5_DESTINATION},
            {EXSParam::MOD6_SOURCE, EXSParam::MOD6_DESTINATION},
            {EXSParam::MOD7_SOURCE, EXSParam::MOD7_DESTINATION},
            {EXSParam::MOD8_SOURCE, EXSParam::MOD8_DESTINATION},
            {EXSParam::MOD9_SOURCE, EXSParam::MOD9_DESTINATION},
            {EXSParam::MOD10_SOURCE, EXSParam::MOD10_DESTINATION},
            {EXSParam::MOD11_SOURCE, EXSParam::MOD11_DESTINATION},
        };
        for (const auto &[s, d] : modSrcDest)
        {
            if (params->get(s) == -14 && params->get(d) == 8)
            {
                modSlotsRouteEnv2ToCutoff = true;
                break;
            }
        }
    }
    import_support::FilterArgs filterArgs;
    if (filterEnabled)
    {
        // EXS24 FILTER1_TYPE enum (Logic Sampler "Filter Slope" selector):
        //   0=LP 24dB/oct (4-pole), 1=LP 18dB (3-pole), 2=LP 12dB (2-pole),
        //   3=LP 6dB (1-pole), 4=HP 12dB (2-pole), 5=BP 12dB (2-pole).
        switch (params->get(EXSParam::FILTER1_TYPE))
        {
        case 0:
            filterArgs.type = import_support::FilterType::LP24;
            break;
        case 1:
            filterArgs.type = import_support::FilterType::LP18;
            break;
        case 2:
            filterArgs.type = import_support::FilterType::LP12;
            break;
        case 3:
            filterArgs.type = import_support::FilterType::LP6;
            break;
        case 4:
            filterArgs.type = import_support::FilterType::HP12;
            break;
        case 5:
            filterArgs.type = import_support::FilterType::BP12;
            break;
        default:
            filterArgs.type = import_support::FilterType::Other;
            ctx.unsupported("EXS filter type",
                            "FILTER1_TYPE=" + std::to_string(params->get(EXSParam::FILTER1_TYPE)));
            break;
        }
        int rawCutoff = params->get(EXSParam::FILTER1_CUTOFF, 1000);
        int rawReso = params->get(EXSParam::FILTER1_RESO, 0);
        // Logic Sampler's filter cutoff is stored as 0..1000 (UI shows it as
        // a 0..100% percentage with no Hz reading). The raw value maps
        // logarithmically to Hz across the audio range: 0% → 20 Hz,
        // 100% → 20 kHz. The Java ConvertWithMoss reference uses a linear
        // 0..20kHz map which is wrong — they have the same bug.
        // Formula: hz = 20 * 1000^(rawCutoff/1000).
        float pct = std::clamp(rawCutoff / 1000.f, 0.f, 1.f);
        float hz = 20.f * std::pow(1000.f, pct);
        float cutoffSemis = 12.f * std::log2(hz / 440.f);
        filterArgs.cutoff = std::clamp(cutoffSemis, -69.f, 70.f);
        filterArgs.resonance = std::clamp(rawReso / 1000.f, 0.f, 1.f);
    }

    // Times go through exsEnvByteToSeconds (exponential curve, calibrated
    // against Logic Sampler — not the linear /127*10 the Java reference
    // uses). Sustain is a 0..127 byte → 0..1 level. Only write the field
    // if the file actually specified it (matches Java's null-default
    // behavior — important for sustain so an omitted param means "full
    // sustain" 1.0 not "silent" 0).
    auto envFromParams = [&](EXSParam delay, EXSParam attack, EXSParam hold, EXSParam decay,
                             EXSParam sustain, EXSParam release) -> import_support::EnvelopeArgs {
        import_support::EnvelopeArgs args;
        if (!haveParams)
            return args;
        if (params->has(delay))
            args.delaySeconds = exsEnvByteToSeconds(params->get(delay));
        if (params->has(attack))
            args.attackSeconds = exsEnvByteToSeconds(params->get(attack));
        if (params->has(hold))
            args.holdSeconds = exsEnvByteToSeconds(params->get(hold));
        if (params->has(decay))
            args.decaySeconds = exsEnvByteToSeconds(params->get(decay));
        if (params->has(sustain))
            args.sustainLevel = params->get(sustain) / 127.f;
        if (params->has(release))
            args.releaseSeconds = exsEnvByteToSeconds(params->get(release));
        return args;
    };
    auto env1Args =
        envFromParams(EXSParam::ENV1_DELAY_START, EXSParam::ENV1_ATK_HI_VEL, EXSParam::ENV1_HOLD,
                      EXSParam::ENV1_DECAY, EXSParam::ENV1_SUSTAIN, EXSParam::ENV1_RELEASE);
    auto env2Args =
        envFromParams(EXSParam::ENV2_DELAY_START, EXSParam::ENV2_ATK_HI_VEL, EXSParam::ENV2_HOLD,
                      EXSParam::ENV2_DECAY, EXSParam::ENV2_SUSTAIN, EXSParam::ENV2_RELEASE);

    bool warnedAboutRoundRobin = false;
    int zoneOrdinal = 0;
    ExsModWarnings exsModWarnings;
    // Lazily-created fallback group for zones with groupIndex == -1 (some EXS
    // files, particularly Logic factory FX presets, store zones without a
    // group association — Logic itself shows them as one implicit group).
    int fallbackGroupId = -1;
    auto fallbackGroup = [&]() {
        if (fallbackGroupId < 0)
            fallbackGroupId = ctx.addGroup("Default");
        return fallbackGroupId;
    };

    for (auto &z : info.zones)
    {
        auto exsgi = z.groupIndex;
        auto exssi = z.sampleIndex;

        // EXS files sometimes leave sampleIndex == -1 expecting the loader to
        // fall back to the zone ordinal as the sample index (matches the
        // ConvertWithMoss reference implementation).
        if (exssi < 0)
            exssi = zoneOrdinal;
        ++zoneOrdinal;

        // Deleted zones stay in the file, but Logic doesn't play them.
        if (z.within.isDeleted())
            continue;

        int gi;
        if (exsgi == -1)
        {
            gi = fallbackGroup();
        }
        else if (exsgi < 0 || exsgi >= (int)groupIndexByOrder.size())
        {
            ctx.raise("EXS Zone Skipped",
                      "Zone references out-of-bounds group index " + std::to_string(exsgi));
            continue;
        }
        else if (groupIndexByOrder[exsgi] < 0)
        {
            // Deleted or truncated group. Logic normally resets the zones of a deleted
            // group to -1, so this is rare; treat the zone as ungrouped.
            gi = fallbackGroup();
        }
        else
        {
            gi = groupIndexByOrder[exsgi];
        }
        if (exssi < 0 || exssi >= (int)sampleIDByOrder.size())
        {
            ctx.raise("EXS Zone Skipped", "Zone in group " + std::to_string(exsgi) +
                                              " references out-of-bounds sample index " +
                                              std::to_string(exssi));
            continue;
        }
        auto si = sampleIDByOrder[exssi];
        if (!si.isValid())
        {
            ctx.raise("EXS Zone Skipped", "Zone references sample index " + std::to_string(exssi) +
                                              " which failed to load");
            continue;
        }
        // Group-dependent config only applies when the zone references a real
        // EXS group; fallback-group zones (exsgi == -1) have no per-group
        // clamps or round-robin flags to honor.
        const EXSGroup *exsGroupPtr =
            (exsgi >= 0 && groupIndexByOrder[exsgi] >= 0) ? &info.groups[exsgi] : nullptr;

        // EXS round-robin: groups flagged with enableByRoundRobin form a
        // sequence keyed by roundRobinGroupPos (-1, 0, 1, …). Each "position"
        // is a separate EXS group covering the same key/vel range; played
        // back in order on repeated note-ons. SCXT does this via Zone
        // variants — one zone with N variants — which would require gathering
        // multiple EXS zones into a single SCXT zone instead of one-per-EXS.
        // Not implemented yet; import the zone as a regular non-RR zone for
        // now so it still plays.
        if (exsGroupPtr && exsGroupPtr->enableByRoundRobin && !warnedAboutRoundRobin)
        {
            ctx.unsupported("EXS round-robin groups",
                            "imported as parallel zones; per-variant RR not yet supported");
            warnedAboutRoundRobin = true;
        }

        // velocityRangeOn=false means "use full velocity range"; otherwise
        // honor the per-zone velocityLow/High the EXS specifies.
        int velStart = z.velocityRangeOn ? z.velocityLow : 0;
        int velEnd = z.velocityRangeOn ? z.velocityHigh : 127;
        int keyStart = z.keyLow;
        int keyEnd = z.keyHigh;

        // Intersect with the group's vel/key range (per the ConvertWithMoss
        // reference). Skip the zone entirely if it falls outside the group's
        // range. The "!= 0" guards on the clamps preserve the reference
        // behavior of treating zero as "no bound applied" — see EXS24Detector
        // limitByGroupAttributes.
        if (exsGroupPtr)
        {
            const auto &exsGroup = *exsGroupPtr;
            if (velEnd < exsGroup.minVelocity || velStart > exsGroup.maxVelocity)
                continue;
            if (keyEnd < exsGroup.startNote || keyStart > exsGroup.endNote)
                continue;
            if (exsGroup.minVelocity != 0 && velStart < exsGroup.minVelocity)
                velStart = exsGroup.minVelocity;
            if (exsGroup.maxVelocity != 0 && velEnd > exsGroup.maxVelocity)
                velEnd = exsGroup.maxVelocity;
            if (exsGroup.startNote != 0 && keyStart < exsGroup.startNote)
                keyStart = exsGroup.startNote;
            if (exsGroup.endNote != 0 && keyEnd > exsGroup.endNote)
                keyEnd = exsGroup.endNote;
        }

        auto zone = std::make_unique<engine::Zone>(si);
        zone->engine = &e;

        // Tuning: EXS only respects coarse/fine when the `pitch` flag is set
        // (mirrors the ConvertWithMoss reference). volumeAdjust is in dB.
        // Global COARSE_TUNE+FINE_TUNE adds on top.
        float perZoneTune = 0;
        if (z.pitch && (z.coarseTuning != 0 || z.fineTuning != 0))
            perZoneTune = z.coarseTuning + import_support::centsToSemitones((float)z.fineTuning);
        float totalTune = perZoneTune + globalTuneSemis;
        std::optional<float> pitchOffsetSemis;
        if (totalTune != 0)
            pitchOffsetSemis = totalTune;

        import_support::importZoneMapping(*zone, ctx,
                                          {
                                              .rootKey = z.key,
                                              .keyStart = keyStart,
                                              .keyEnd = keyEnd,
                                              .velStart = velStart,
                                              .velEnd = velEnd,
                                              .pitchOffsetSemitones = pitchOffsetSemis,
                                          });

        // EXS pan is -50..50 → -1..1.
        if (z.pan != 0)
            zone->outputInfo.pan = z.pan / 50.f;

        // volumeAdjust is in dB (range -96..+12).
        if (z.volumeAdjust != 0)
            zone->mapping.amplitude = (float)z.volumeAdjust;

        // Mask MAPPING and LOOP off attach — EXS supplies both itself. Leave
        // ENDPOINTS on so attach populates sample-length defaults; we override
        // below if the .exs explicitly set sampleStart/End.
        zone->attachToSample(*(e.getSampleManager()), 0, engine::Zone::ENDPOINTS);

        auto &variant = zone->variantData.variants[0];

        // Explicit sample bounds win over the attach-loaded defaults.
        if (z.sampleStart > 0)
            variant.startSample = z.sampleStart;
        if (z.sampleEnd > 0)
            variant.endSample = z.sampleEnd;

        variant.playReverse = z.reverse;
        if (exsGroupPtr && exsGroupPtr->releaseTrigger)
            variant.playMode = engine::Zone::PlayMode::ON_RELEASE;
        else if (z.oneshot)
            zone->egStorage[0].gateMode =
                modulation::modulators::AdsrStorage::GateMode::SAMPLE_GATED;

        if (z.loopOn)
        {
            // EXS loopCrossfade is in milliseconds. Convert via the loaded
            // sample's rate so it lands in samples for the engine.
            int64_t fadeSamples = 0;
            if (z.loopCrossfade > 0 && exssi < (int)info.samples.size())
            {
                const auto &smp = info.samples[exssi];
                fadeSamples = (int64_t)z.loopCrossfade * smp.sampleRate / 1000;
            }
            // EXS loopDirection: 0 = forward, non-zero treated as alternate
            // (spec doesn't enumerate other values; most loops are forward).
            auto direction = (z.loopDirection != 0)
                                 ? engine::Zone::LoopDirection::ALTERNATE_DIRECTIONS
                                 : engine::Zone::LoopDirection::FORWARD_ONLY;
            import_support::importZoneLoop(*zone, ctx, 0,
                                           {
                                               .mode = engine::Zone::LoopMode::LOOP_DURING_VOICE,
                                               .direction = direction,
                                               .startSamples = z.loopStart,
                                               .endSamples = z.loopEnd,
                                               .fadeSamples = fadeSamples,
                                               .active = true,
                                           });
        }

        // Global env1 (AmpEG) / env2 (FilEG) — every zone gets the same
        // global envelope shape.
        import_support::EGHandle egAmpHandle, egFilHandle;
        if (haveParams)
        {
            egAmpHandle = import_support::importZoneEnvelope(*zone, ctx, 0, env1Args);
            egFilHandle = import_support::importZoneEnvelope(*zone, ctx, 1, env2Args);
        }

        // Global filter + env2-to-cutoff mod route. Logic models env2 as the
        // filter's cutoff modulator with depth 1.0; SCXT routes it through
        // the mod matrix.
        import_support::FilterHandle filterHandle;
        if (filterEnabled)
        {
            filterHandle = import_support::importZoneFilter(*zone, ctx, 0, filterArgs);
            // Skip implicit env2→cutoff when the MOD slots already wire it.
            if (!modSlotsRouteEnv2ToCutoff)
                import_support::addImportedModRoute(
                    *zone, ctx,
                    {
                        .source = import_support::ImportedSource::fromEG(egFilHandle),
                        .target = import_support::ImportedTarget::filter(
                            filterHandle, import_support::FilterParam::Cutoff),
                        .depth = 1.0f,
                    });
        }

        // EXS24 mod matrix (11 slots). Source/destination enum values are not
        // formally documented; mappings here are best-effort based on common
        // EXS24 references and may need adjustment as we encounter more files.
        applyExsModSlots(*zone, ctx, params, egAmpHandle, egFilHandle, filterHandle,
                         exsModWarnings);

        ctx.addZoneToGroup(gi, std::move(zone));
    }
    return ctx.finish();
}

void dumpEXSToLog(const fs::path &p)
{
    auto info = parseEXS(p);

    if (info.parameters.has_value())
    {
        SCLOG_IF(sampleCompoundParsers,
                 "Parameters block found with " << info.parameters->params.size() << " parameters");

        // Dump the 11 MOD slots so we can verify source/destination/amount.
        const EXSParam slotIds[][6] = {
            {EXSParam::MOD1_DESTINATION, EXSParam::MOD1_SOURCE, EXSParam::MOD1_VIA,
             EXSParam::MOD1_AMOUNT_LOW, EXSParam::MOD1_AMOUNT_HIGH, EXSParam::MOD1_BYPASS},
            {EXSParam::MOD2_DESTINATION, EXSParam::MOD2_SOURCE, EXSParam::MOD2_VIA,
             EXSParam::MOD2_AMOUNT_LOW, EXSParam::MOD2_AMOUNT_HIGH, EXSParam::MOD2_BYPASS},
            {EXSParam::MOD3_DESTINATION, EXSParam::MOD3_SOURCE, EXSParam::MOD3_VIA,
             EXSParam::MOD3_AMOUNT_LOW, EXSParam::MOD3_AMOUNT_HIGH, EXSParam::MOD3_BYPASS},
            {EXSParam::MOD4_DESTINATION, EXSParam::MOD4_SOURCE, EXSParam::MOD4_VIA,
             EXSParam::MOD4_AMOUNT_LOW, EXSParam::MOD4_AMOUNT_HIGH, EXSParam::MOD4_BYPASS},
            {EXSParam::MOD5_DESTINATION, EXSParam::MOD5_SOURCE, EXSParam::MOD5_VIA,
             EXSParam::MOD5_AMOUNT_LOW, EXSParam::MOD5_AMOUNT_HIGH, EXSParam::MOD5_BYPASS},
            {EXSParam::MOD6_DESTINATION, EXSParam::MOD6_SOURCE, EXSParam::MOD6_VIA,
             EXSParam::MOD6_AMOUNT_LOW, EXSParam::MOD6_AMOUNT_HIGH, EXSParam::MOD6_BYPASS},
            {EXSParam::MOD7_DESTINATION, EXSParam::MOD7_SOURCE, EXSParam::MOD7_VIA,
             EXSParam::MOD7_AMOUNT_LOW, EXSParam::MOD7_AMOUNT_HIGH, EXSParam::MOD7_BYPASS},
            {EXSParam::MOD8_DESTINATION, EXSParam::MOD8_SOURCE, EXSParam::MOD8_VIA,
             EXSParam::MOD8_AMOUNT_LOW, EXSParam::MOD8_AMOUNT_HIGH, EXSParam::MOD8_BYPASS},
            {EXSParam::MOD9_DESTINATION, EXSParam::MOD9_SOURCE, EXSParam::MOD9_VIA,
             EXSParam::MOD9_AMOUNT_LOW, EXSParam::MOD9_AMOUNT_HIGH, EXSParam::MOD9_BYPASS},
            {EXSParam::MOD10_DESTINATION, EXSParam::MOD10_SOURCE, EXSParam::MOD10_VIA,
             EXSParam::MOD10_AMOUNT_LOW, EXSParam::MOD10_AMOUNT_HIGH, EXSParam::MOD10_BYPASS},
            {EXSParam::MOD11_DESTINATION, EXSParam::MOD11_SOURCE, EXSParam::MOD11_VIA,
             EXSParam::MOD11_AMOUNT_LOW, EXSParam::MOD11_AMOUNT_HIGH, EXSParam::MOD11_BYPASS},
        };
        for (int i = 0; i < 11; ++i)
        {
            const auto &ids = slotIds[i];
            auto get = [&](EXSParam p) -> std::string {
                if (!info.parameters->has(p))
                    return "?";
                return std::to_string(info.parameters->get(p));
            };
            SCLOG_IF(cliTools, "MOD" << (i + 1) << " dest=" << get(ids[0]) << " src=" << get(ids[1])
                                     << " via=" << get(ids[2]) << " amtLo=" << get(ids[3])
                                     << " amtHi=" << get(ids[4]) << " bypass=" << get(ids[5]));
        }
    }
    else
    {
        SCLOG_IF(sampleCompoundParsers, "NO parameters block found");
    }
    for (auto &z : info.zones)
    {
        SCLOG_IF(sampleCompoundParsers, "Zone '" << z.within.name << "'");
        SCLOG_IF(sampleCompoundParsers,
                 "  KeyRange " << z.keyLow << "-" << z.key << "-" << z.keyHigh);
        SCLOG_IF(sampleCompoundParsers, "  VelRange " << z.velocityLow << "-" << z.velocityHigh);
        SCLOG_IF(sampleCompoundParsers, "  Group");
        SCLOG_IF(sampleCompoundParsers, "    gidx=" << z.groupIndex);
        if (z.groupIndex >= 0 && z.groupIndex < (int)info.groups.size())
        {
            const auto &grp = info.groups[z.groupIndex];
            SCLOG_IF(sampleCompoundParsers, "    gname='" << grp.within.name << "'");
        }
        SCLOG_IF(sampleCompoundParsers, "  Sample");
        SCLOG_IF(sampleCompoundParsers, "    sidx=" << z.sampleIndex);
        if (z.sampleIndex >= 0 && z.sampleIndex < (int)info.samples.size())
        {
            const auto &smp = info.samples[z.sampleIndex];
            SCLOG_IF(sampleCompoundParsers, "    sname=" << smp.within.name);
            SCLOG_IF(sampleCompoundParsers, "    spath=" << smp.filePath);
            SCLOG_IF(sampleCompoundParsers, "    sname=" << smp.fileName);
        }
    }
}
} // namespace scxt::exs_support