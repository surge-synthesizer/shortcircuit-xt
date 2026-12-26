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

/*
 * In-memory fuzz harness for the binary sample-file parsers. The point is to
 * feed malformed/truncated buffers straight into the parser entry points
 * (Sample::parse_riff_wave(void*, size_t)) and assert they fail gracefully
 * rather than crash. Build with -DSCXT_SANITIZE=ON to turn the "didn't
 * obviously crash" checks into real OOB/overflow assertions (ASan+UBSan).
 *
 * Covers the RIFF-WAV hardening: the EndStack/chunk-size clamp, the bounded
 * RIFFReadChunk size, the bounded INAM copy, and the cue/strc count caps.
 *
 * Also covers AIFF: the COMM frame count clamped to the SSND payload, and the
 * capped/zero-initialized MARK marker arrays.
 *
 * And the lengths FLAC, Opus and WAV declare, which must reach the allocator unnarrowed.
 */

#include "catch2/catch2.hpp"
#include "sample/sample.h"
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace
{
// Little-endian appenders + ASCII fourcc, matching what RIFFMemFile reads.
void putTag(std::vector<uint8_t> &b, const char *t) { b.insert(b.end(), t, t + 4); }
void putU16(std::vector<uint8_t> &b, uint16_t v)
{
    b.push_back(v & 0xFF);
    b.push_back((v >> 8) & 0xFF);
}
void putU32(std::vector<uint8_t> &b, uint32_t v)
{
    b.push_back(v & 0xFF);
    b.push_back((v >> 8) & 0xFF);
    b.push_back((v >> 16) & 0xFF);
    b.push_back((v >> 24) & 0xFF);
}
void patchU32(std::vector<uint8_t> &b, size_t at, uint32_t v)
{
    b[at + 0] = v & 0xFF;
    b[at + 1] = (v >> 8) & 0xFF;
    b[at + 2] = (v >> 16) & 0xFF;
    b[at + 3] = (v >> 24) & 0xFF;
}

void putFmt(std::vector<uint8_t> &b, uint16_t fmt, uint16_t ch, uint32_t rate, uint16_t bits)
{
    putTag(b, "fmt ");
    putU32(b, 16);
    putU16(b, fmt);                       // wFormatTag (1 == PCM)
    putU16(b, ch);                        // nChannels
    putU32(b, rate);                      // nSamplesPerSec
    putU32(b, rate * ch * bits / 8);      // nAvgBytesPerSec
    putU16(b, (uint16_t)(ch * bits / 8)); // nBlockAlign
    putU16(b, bits);                      // wBitsPerSample
}

// The bytes after the 8-byte "RIFF"+size header: "WAVE" + fmt + data chunks.
// Tests append further chunks before assembleRiff().
std::vector<uint8_t> wavBody(uint32_t nframes = 16)
{
    std::vector<uint8_t> body;
    putTag(body, "WAVE");
    putFmt(body, 1, 2, 48000, 16);
    putTag(body, "data");
    uint32_t dataBytes = nframes * 2 /*ch*/ * 2 /*bytes16*/;
    putU32(body, dataBytes);
    for (uint32_t i = 0; i < dataBytes; ++i)
        body.push_back((uint8_t)(i & 0xFF));
    return body;
}

// Wrap a body in the outer RIFF header. sizeOverride < 0 => correct size.
std::vector<uint8_t> assembleRiff(const std::vector<uint8_t> &body, int64_t sizeOverride = -1)
{
    std::vector<uint8_t> f;
    putTag(f, "RIFF");
    putU32(f, sizeOverride >= 0 ? (uint32_t)sizeOverride : (uint32_t)body.size());
    f.insert(f.end(), body.begin(), body.end());
    return f;
}
} // namespace

TEST_CASE("parse_riff_wave: valid baseline parses", "[sample][fuzz][wav]")
{
    auto f = assembleRiff(wavBody(32));
    scxt::sample::Sample s;
    REQUIRE(s.parse_riff_wave(f.data(), f.size()));
    CHECK(s.channels == 2);
    CHECK(s.sample_rate == 48000);
    CHECK(s.getSampleLength() == 32);
}

TEST_CASE("parse_riff_wave: inflated LIST size cannot read past the buffer", "[sample][fuzz][wav]")
{
    // a LIST:INFO chunk whose declared size dwarfs the file. Without the
    // EndStack clamp the INFO scan walks off the end of the buffer (ASan trip).
    auto body = wavBody();
    putTag(body, "LIST");
    putU32(body, 0x7FFFFF00); // wildly larger than the buffer
    putTag(body, "INFO");
    putTag(body, "INAM");
    putU32(body, 8);
    const uint8_t nm[8] = {'h', 'e', 'l', 'l', 'o', '!', '!', 0};
    body.insert(body.end(), nm, nm + 8);

    auto f = assembleRiff(body); // outer RIFF size is honest; the LIST lies
    scxt::sample::Sample s;
    // Must terminate without reading out of bounds; success/failure both fine.
    s.parse_riff_wave(f.data(), f.size());
    SUCCEED();
}

TEST_CASE("parse_riff_wave: short un-terminated INAM is copied safely", "[sample][fuzz][wav]")
{
    // INAM declares 10 bytes with no NUL and sits at the very end of the
    // buffer; the copy must stay within the chunk and NUL-terminate name[].
    auto body = wavBody();
    putTag(body, "LIST");
    size_t listSizeAt = body.size();
    putU32(body, 0); // patched below
    putTag(body, "INFO");
    putTag(body, "INAM");
    putU32(body, 10);
    for (int i = 0; i < 10; ++i)
        body.push_back((uint8_t)('A' + i)); // no NUL terminator
    // LIST payload = "INFO" + INAM header(8) + 10 bytes
    patchU32(body, listSizeAt, (uint32_t)(4 + 8 + 10));

    auto f = assembleRiff(body);
    scxt::sample::Sample s;
    REQUIRE(s.parse_riff_wave(f.data(), f.size()));
    // name must be NUL-terminated within its 64-byte buffer
    CHECK(s.name[63] == 0);
    CHECK(strnlen(s.name, sizeof(s.name)) == 10);
}

TEST_CASE("parse_riff_wave: huge cue count does not over-allocate", "[sample][fuzz][wav]")
{
    // a 'cue ' chunk that claims 256M cue points but carries one. The count
    // must be capped to what the chunk can hold, not allocated wholesale.
    auto body = wavBody();
    putTag(body, "cue ");
    putU32(body, 4 + 24);     // chunk size: count(4) + one CuePoint(24)
    putU32(body, 0x10000000); // 268,435,456 cue points (lie)
    for (int i = 0; i < 24; ++i)
        body.push_back(0);

    auto f = assembleRiff(body);
    scxt::sample::Sample s;
    REQUIRE(s.parse_riff_wave(f.data(), f.size()));
    // clamped to what the chunk can hold (1) => below the >1 threshold => no slices
    CHECK(s.meta.n_slices == 0);
}

TEST_CASE("parse_riff_wave: truncated cue chunk leaves no garbage slices", "[sample][fuzz][wav]")
{
    // count says 5, chunk header claims 5 records, but only 2 are present
    // before EOF. Must not read uninitialized memory; n_slices reflects reality.
    auto body = wavBody();
    putTag(body, "cue ");
    putU32(body, 4 + 5 * 24); // header claims room for 5
    putU32(body, 5);          // count: 5
    for (int i = 0; i < 2 * 24; ++i)
        body.push_back((uint8_t)(i & 0xFF)); // only 2 CuePoints actually present

    auto f = assembleRiff(body);
    scxt::sample::Sample s;
    REQUIRE(s.parse_riff_wave(f.data(), f.size()));
    CHECK(s.meta.n_slices <= 2);
}

TEST_CASE("parse_riff_wave: survives truncation at every prefix length", "[sample][fuzz][wav]")
{
    // The core fuzz: a feature-rich WAV (data + smpl + cue + LIST:INFO) parsed at
    // every prefix length. Under ASan this catches OOB reads anywhere in the
    // descent/chunk-walk for any truncation point.
    auto body = wavBody();

    // smpl chunk (root note + one loop)
    putTag(body, "smpl");
    putU32(body, 36 + 24); // SamplerChunk(36) + one SampleLoop(24)
    for (int i = 0; i < 36; ++i)
        body.push_back(0);
    putU32(body, 0);  // SampleLoop.dwIdentifier
    putU32(body, 0);  // dwType
    putU32(body, 4);  // dwStart
    putU32(body, 12); // dwEnd
    putU32(body, 0);
    putU32(body, 0);
    // overwrite cSampleLoops (field index 7 of SamplerChunk) so the loop is read
    // SamplerChunk layout: 9 int32; cSampleLoops is the 8th (offset 28 in chunk data)
    // chunk data starts right after the 8-byte "smpl"+size header.
    {
        size_t smplDataStart = body.size() - (36 + 24);
        patchU32(body, smplDataStart + 28, 1); // cSampleLoops = 1
    }

    // cue chunk (2 points)
    putTag(body, "cue ");
    putU32(body, 4 + 2 * 24);
    putU32(body, 2);
    for (int i = 0; i < 2 * 24; ++i)
        body.push_back((uint8_t)(i & 0xFF));

    // LIST:INFO with an INAM
    putTag(body, "LIST");
    size_t listSizeAt = body.size();
    putU32(body, 0);
    putTag(body, "INFO");
    putTag(body, "INAM");
    putU32(body, 6);
    const uint8_t nm[6] = {'h', 'i', 't', 'h', 'r', 0};
    body.insert(body.end(), nm, nm + 6);
    patchU32(body, listSizeAt, (uint32_t)(4 + 8 + 6));

    auto f = assembleRiff(body);

    for (size_t n = 1; n <= f.size(); ++n)
    {
        scxt::sample::Sample s;
        // Any return value is acceptable; the requirement is "does not crash /
        // read out of bounds" for an arbitrarily truncated file.
        s.parse_riff_wave(f.data(), n);
    }
    SUCCEED();
}

TEST_CASE("parse_riff_wave: byte-flip fuzz of size fields does not crash", "[sample][fuzz][wav]")
{
    auto base = assembleRiff(wavBody(64));
    // Flip the high bit of every 4-aligned word (hits chunk-size fields among
    // others) and parse each mutant.
    for (size_t off = 0; off + 4 <= base.size(); off += 4)
    {
        auto m = base;
        m[off + 3] ^= 0x80;
        scxt::sample::Sample s;
        s.parse_riff_wave(m.data(), m.size());
    }
    SUCCEED();
}

TEST_CASE("parse_riff_wave: 256MB+ data chunk sample count does not overflow",
          "[.][sample][fuzz][wav][smp3]")
{
    // 8 * WaveDataSize overflowed int32 above 256MB, yielding a negative
    // sample count. Hidden by default ([.]) because it allocates ~256MB; run
    // explicitly with `scxt-test "[smp3]"`.
    const uint32_t dataBytes = 256u * 1024 * 1024 + 4096; // just over the int32 cliff
    std::vector<uint8_t> body;
    putTag(body, "WAVE");
    putFmt(body, 1, 1, 48000, 8); // 8-bit mono: 1 byte per sample
    putTag(body, "data");
    putU32(body, dataBytes);
    body.resize(body.size() + dataBytes, 0);

    auto f = assembleRiff(body, /*sizeOverride*/ (int64_t)body.size());
    scxt::sample::Sample s;
    REQUIRE(s.parse_riff_wave(f.data(), f.size()));
    CHECK(s.getSampleLength() == dataBytes); // 8 * bytes / 8 == bytes, no wrap
}

// ---------------------------------------------------------------------------
// AIFF (big-endian) builders + cases. parse_aiff reads everything big-endian.
// ---------------------------------------------------------------------------
namespace
{
void putU16BE(std::vector<uint8_t> &b, uint16_t v)
{
    b.push_back((v >> 8) & 0xFF);
    b.push_back(v & 0xFF);
}
void putU32BE(std::vector<uint8_t> &b, uint32_t v)
{
    b.push_back((v >> 24) & 0xFF);
    b.push_back((v >> 16) & 0xFF);
    b.push_back((v >> 8) & 0xFF);
    b.push_back(v & 0xFF);
}

// 80-bit IEEE-extended encoding of 44100.0, what ConvertFromIeeeExtended decodes.
const uint8_t kRate44100[10] = {0x40, 0x0E, 0xAC, 0x44, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00};

// COMM chunk: numChannels, numSampleFrames, sampleSize(bits), 10-byte rate.
void putAiffCOMM(std::vector<uint8_t> &b, uint16_t ch, uint32_t nframes, uint16_t bits)
{
    putTag(b, "COMM");
    putU32BE(b, 18); // 2 + 4 + 2 + 10
    putU16BE(b, ch);
    putU32BE(b, nframes);
    putU16BE(b, bits);
    b.insert(b.end(), kRate44100, kRate44100 + 10);
}

// SSND chunk: 4-byte offset, 4-byte blockSize, `offset` pad bytes, then audio.
void putAiffSSND(std::vector<uint8_t> &b, uint32_t offset, const std::vector<uint8_t> &audio)
{
    putTag(b, "SSND");
    putU32BE(b, (uint32_t)(8 + offset + audio.size()));
    putU32BE(b, offset);
    putU32BE(b, 0); // blockSize
    for (uint32_t i = 0; i < offset; ++i)
        b.push_back(0);
    b.insert(b.end(), audio.begin(), audio.end());
}

// Wrap chunks in the outer FORM/AIFF header (FORM size is big-endian).
std::vector<uint8_t> assembleAiff(const std::vector<uint8_t> &chunks)
{
    std::vector<uint8_t> f;
    putTag(f, "FORM");
    putU32BE(f, (uint32_t)(4 + chunks.size())); // "AIFF" + chunks
    putTag(f, "AIFF");
    f.insert(f.end(), chunks.begin(), chunks.end());
    return f;
}

std::vector<uint8_t> rampAudio(size_t bytes)
{
    std::vector<uint8_t> a(bytes);
    for (size_t i = 0; i < bytes; ++i)
        a[i] = (uint8_t)(i & 0xFF);
    return a;
}
} // namespace

TEST_CASE("parse_aiff: valid mono 16-bit baseline parses", "[sample][fuzz][aiff]")
{
    std::vector<uint8_t> chunks;
    putAiffCOMM(chunks, 1, 32, 16);
    putAiffSSND(chunks, 0, rampAudio(32 * 2));
    auto f = assembleAiff(chunks);

    scxt::sample::Sample s;
    REQUIRE(s.parse_aiff(f.data(), f.size()));
    CHECK(s.channels == 1);
    CHECK(s.sample_rate == 44100);
    CHECK(s.getSampleLength() == 32);
}

TEST_CASE("parse_aiff: COMM frame count exceeding SSND payload is clamped (mono)",
          "[sample][fuzz][aiff]")
{
    // COMM claims 100000 frames but SSND carries 16; the frame count must be
    // clamped to the payload or load_data_i16BE reads past the buffer (ASan).
    std::vector<uint8_t> chunks;
    putAiffCOMM(chunks, 1, 100000, 16);
    putAiffSSND(chunks, 0, rampAudio(16 * 2));
    auto f = assembleAiff(chunks);

    scxt::sample::Sample s;
    REQUIRE(s.parse_aiff(f.data(), f.size()));
    CHECK(s.getSampleLength() <= 16);
}

TEST_CASE("parse_aiff: COMM frame count exceeding SSND payload is clamped (stereo)",
          "[sample][fuzz][aiff]")
{
    // Same OOB for the stereo path: stride 4, both channels read nframes apart.
    std::vector<uint8_t> chunks;
    putAiffCOMM(chunks, 2, 100000, 16);
    putAiffSSND(chunks, 0, rampAudio(8 * 4));
    auto f = assembleAiff(chunks);

    scxt::sample::Sample s;
    REQUIRE(s.parse_aiff(f.data(), f.size()));
    CHECK(s.channels == 2);
    CHECK(s.getSampleLength() <= 8);
}

TEST_CASE("parse_aiff: 24-bit COMM frame count exceeding SSND payload is clamped",
          "[sample][fuzz][aiff]")
{
    // Exercises the i24 stride-3 path (bytesPerFrame derived from bitdepth/8).
    std::vector<uint8_t> chunks;
    putAiffCOMM(chunks, 1, 100000, 24);
    putAiffSSND(chunks, 0, rampAudio(10 * 3));
    auto f = assembleAiff(chunks);

    scxt::sample::Sample s;
    REQUIRE(s.parse_aiff(f.data(), f.size()));
    CHECK(s.getSampleLength() <= 10);
}

TEST_CASE("parse_aiff: huge MARK count does not over-allocate or read past the chunk",
          "[sample][fuzz][aiff]")
{
    // MARK claims 65535 markers but the chunk carries one. The count is
    // capped to what the chunk can hold; the loop bails on the short read.
    std::vector<uint8_t> chunks;
    putAiffCOMM(chunks, 1, 16, 16);
    putAiffSSND(chunks, 0, rampAudio(16 * 2));

    std::vector<uint8_t> mark;
    putU16BE(mark, 0xFFFF); // lie: 65535 markers
    putU16BE(mark, 0);      // marker id
    putU32BE(mark, 4);      // pos
    mark.push_back(0);      // pstring length 0
    mark.push_back(0);      // pad to even
    putTag(chunks, "MARK");
    putU32BE(chunks, (uint32_t)mark.size());
    chunks.insert(chunks.end(), mark.begin(), mark.end());

    auto f = assembleAiff(chunks);
    scxt::sample::Sample s;
    s.parse_aiff(f.data(), f.size()); // success/failure both fine; must not OOB
    SUCCEED();
}

TEST_CASE("parse_aiff: INST loop referencing an absent marker reads a defined value",
          "[sample][fuzz][aiff]")
{
    // zero-initialized marker arrays mean an INST sustain loop pointing at
    // a marker id that was never written resolves to 0 rather than stale heap.
    std::vector<uint8_t> chunks;
    putAiffCOMM(chunks, 1, 16, 16);
    putAiffSSND(chunks, 0, rampAudio(16 * 2));

    // MARK: declare 4 markers but only supply id 0.
    std::vector<uint8_t> mark;
    putU16BE(mark, 4);
    putU16BE(mark, 0); // id 0 only
    putU32BE(mark, 4); // pos
    mark.push_back(0);
    mark.push_back(0);
    putTag(chunks, "MARK");
    putU32BE(chunks, (uint32_t)mark.size());
    chunks.insert(chunks.end(), mark.begin(), mark.end());

    // INST (20 bytes): sustainLoop playmode=1, markers 2 and 3 (absent).
    std::vector<uint8_t> inst;
    for (int i = 0; i < 6; ++i)
        inst.push_back(0); // baseNote..highvelocity
    putU16BE(inst, 0);     // gain
    putU16BE(inst, 1);     // sustainLoop.playmode (looping)
    putU16BE(inst, 2);     // sustainLoop.marker_start (absent)
    putU16BE(inst, 3);     // sustainLoop.marker_end   (absent)
    putU16BE(inst, 0);     // releaseLoop.playmode
    putU16BE(inst, 0);     // releaseLoop.marker_start
    putU16BE(inst, 0);     // releaseLoop.marker_end
    putTag(chunks, "INST");
    putU32BE(chunks, (uint32_t)inst.size());
    chunks.insert(chunks.end(), inst.begin(), inst.end());

    auto f = assembleAiff(chunks);
    scxt::sample::Sample s;
    REQUIRE(s.parse_aiff(f.data(), f.size()));
    CHECK(s.meta.loop_start == 0);
    CHECK(s.meta.loop_end == 1); // absent marker → 0, code stores +1
}

TEST_CASE("parse_aiff: INST loop finds its markers by id, not by slot", "[sample][fuzz][aiff]")
{
    // shaped like the Yamaha CS-20M set (#2904): markers numbered from 1, loop on the last
    auto build = [](const std::vector<std::pair<uint16_t, uint32_t>> &marks, uint16_t loopStartId,
                    uint16_t loopEndId) {
        std::vector<uint8_t> chunks;
        putAiffCOMM(chunks, 1, 64, 16);
        putAiffSSND(chunks, 0, rampAudio(64 * 2));

        std::vector<uint8_t> mark;
        putU16BE(mark, (uint16_t)marks.size());
        for (auto &[id, pos] : marks)
        {
            putU16BE(mark, id);
            putU32BE(mark, pos);
            // pstring "Mrk"; 1 + 3 bytes needs no pad
            const char name[] = "\x03Mrk";
            mark.insert(mark.end(), name, name + 4);
        }
        putTag(chunks, "MARK");
        putU32BE(chunks, (uint32_t)mark.size());
        chunks.insert(chunks.end(), mark.begin(), mark.end());

        std::vector<uint8_t> inst;
        for (int i = 0; i < 6; ++i)
            inst.push_back(0);
        putU16BE(inst, 0);
        putU16BE(inst, 1); // sustain loop, forward
        putU16BE(inst, loopStartId);
        putU16BE(inst, loopEndId);
        putU16BE(inst, 0);
        putU16BE(inst, 0);
        putU16BE(inst, 0);
        putTag(chunks, "INST");
        putU32BE(chunks, (uint32_t)inst.size());
        chunks.insert(chunks.end(), inst.begin(), inst.end());
        return assembleAiff(chunks);
    };

    SECTION("ids 1 to 4, loop on the last two")
    {
        auto f = build({{1, 0}, {2, 64}, {3, 10}, {4, 20}}, 3, 4);
        scxt::sample::Sample s;
        REQUIRE(s.parse_aiff(f.data(), f.size()));
        REQUIRE(s.meta.loop_present);
        CHECK(s.meta.loop_start == 10);
        CHECK(s.meta.loop_end == 21);

        REQUIRE(s.meta.n_slices == 4);
        CHECK(s.meta.slice_start[0] == 0);
        CHECK(s.meta.slice_start[1] == 64);
        CHECK(s.meta.slice_start[2] == 10);
        CHECK(s.meta.slice_start[3] == 20);
    }

    SECTION("sparse ids out of order")
    {
        auto f = build({{42, 30}, {7, 5}}, 7, 42);
        scxt::sample::Sample s;
        REQUIRE(s.parse_aiff(f.data(), f.size()));
        CHECK(s.meta.loop_start == 5);
        CHECK(s.meta.loop_end == 31);
    }
}

TEST_CASE("parse_aiff: survives truncation at every prefix length", "[sample][fuzz][aiff]")
{
    // Full AIFF (COMM + SSND + MARK + INST) parsed at every prefix length. Under
    // ASan this catches an OOB read anywhere in the chunk walk for any cut point.
    std::vector<uint8_t> chunks;
    putAiffCOMM(chunks, 2, 24, 16);
    putAiffSSND(chunks, 4, rampAudio(24 * 4));

    std::vector<uint8_t> mark;
    putU16BE(mark, 2);
    putU16BE(mark, 0);
    putU32BE(mark, 0);
    mark.push_back(0);
    mark.push_back(0);
    putU16BE(mark, 1);
    putU32BE(mark, 12);
    mark.push_back(0);
    mark.push_back(0);
    putTag(chunks, "MARK");
    putU32BE(chunks, (uint32_t)mark.size());
    chunks.insert(chunks.end(), mark.begin(), mark.end());

    std::vector<uint8_t> inst;
    for (int i = 0; i < 6; ++i)
        inst.push_back(0);
    putU16BE(inst, 0);
    putU16BE(inst, 1);
    putU16BE(inst, 0);
    putU16BE(inst, 1);
    putU16BE(inst, 0);
    putU16BE(inst, 0);
    putU16BE(inst, 0);
    putTag(chunks, "INST");
    putU32BE(chunks, (uint32_t)inst.size());
    chunks.insert(chunks.end(), inst.begin(), inst.end());

    auto f = assembleAiff(chunks);
    for (size_t n = 1; n <= f.size(); ++n)
    {
        scxt::sample::Sample s;
        s.parse_aiff(f.data(), n);
    }
    SUCCEED();
}

// AIFC (#2903): the AIFF layout plus a compression code in COMM
namespace
{
void putAifcCOMM(std::vector<uint8_t> &b, uint16_t ch, uint32_t nframes, uint16_t bits,
                 const char *code)
{
    putTag(b, "COMM");
    putU32BE(b, 18 + 4 + 2); // AIFF fields, code, empty pstring padded to even
    putU16BE(b, ch);
    putU32BE(b, nframes);
    putU16BE(b, bits);
    b.insert(b.end(), kRate44100, kRate44100 + 10);
    putTag(b, code);
    b.push_back(0);
    b.push_back(0);
}

std::vector<uint8_t> assembleAifc(const std::vector<uint8_t> &chunks)
{
    std::vector<uint8_t> f;
    putTag(f, "FORM");
    putU32BE(f, (uint32_t)(4 + chunks.size()));
    putTag(f, "AIFC");
    f.insert(f.end(), chunks.begin(), chunks.end());
    return f;
}

template <typename T> void putBE(std::vector<uint8_t> &b, T v)
{
    uint8_t bytes[sizeof(T)];
    memcpy(bytes, &v, sizeof(T));
    for (size_t i = 0; i < sizeof(T); ++i)
        b.push_back(bytes[sizeof(T) - 1 - i]);
}
} // namespace

TEST_CASE("parse_aiff: AIFC with uncompressed audio loads", "[sample][fuzz][aiff]")
{
    const int16_t ints[4] = {0x1234, -2, 32767, -32768};

    SECTION("twos is big-endian like AIFF")
    {
        std::vector<uint8_t> audio, chunks;
        for (auto v : ints)
            putU16BE(audio, (uint16_t)v);
        putAifcCOMM(chunks, 1, 4, 16, "twos");
        putAiffSSND(chunks, 0, audio);
        auto f = assembleAifc(chunks);

        scxt::sample::Sample s;
        REQUIRE(s.parse_aiff(f.data(), f.size()));
        REQUIRE(s.bitDepth == scxt::sample::Sample::BD_I16);
        for (int i = 0; i < 4; ++i)
            CHECK(s.GetSamplePtrI16(0)[i] == ints[i]);
    }

    SECTION("sowt is little-endian, stereo interleaved")
    {
        std::vector<uint8_t> audio, chunks;
        for (int fr = 0; fr < 2; ++fr)
        {
            for (int ch = 0; ch < 2; ++ch)
            {
                auto v = (uint16_t)ints[fr * 2 + ch];
                audio.push_back(v & 0xFF);
                audio.push_back(v >> 8);
            }
        }
        putAifcCOMM(chunks, 2, 2, 16, "sowt");
        putAiffSSND(chunks, 0, audio);
        auto f = assembleAifc(chunks);

        scxt::sample::Sample s;
        REQUIRE(s.parse_aiff(f.data(), f.size()));
        REQUIRE(s.channels == 2);
        CHECK(s.GetSamplePtrI16(0)[0] == ints[0]);
        CHECK(s.GetSamplePtrI16(1)[0] == ints[1]);
        CHECK(s.GetSamplePtrI16(0)[1] == ints[2]);
        CHECK(s.GetSamplePtrI16(1)[1] == ints[3]);
    }

    SECTION("fl32 and fl64 are big-endian float")
    {
        const double vals[3] = {0.5, -0.25, 0.125};
        for (auto code : {"fl32", "fl64"})
        {
            INFO(code);
            bool is64 = std::string(code) == "fl64";
            std::vector<uint8_t> audio, chunks;
            for (auto v : vals)
            {
                if (is64)
                    putBE<double>(audio, v);
                else
                    putBE<float>(audio, (float)v);
            }
            putAifcCOMM(chunks, 1, 3, is64 ? 64 : 32, code);
            putAiffSSND(chunks, 0, audio);
            auto f = assembleAifc(chunks);

            scxt::sample::Sample s;
            REQUIRE(s.parse_aiff(f.data(), f.size()));
            REQUIRE(s.bitDepth == scxt::sample::Sample::BD_F32);
            for (int i = 0; i < 3; ++i)
                CHECK(s.GetSamplePtrF32(0)[i] == (float)vals[i]);
        }
    }
}

TEST_CASE("parse_aiff: AIFC that is compressed or has no code is refused", "[sample][fuzz][aiff]")
{
    SECTION("ulaw names its compression")
    {
        std::vector<uint8_t> chunks;
        putAifcCOMM(chunks, 1, 4, 8, "ulaw");
        putAiffSSND(chunks, 0, rampAudio(4));
        auto f = assembleAifc(chunks);

        scxt::sample::Sample s;
        REQUIRE(!s.parse_aiff(f.data(), f.size()));
        CHECK(s.getErrorString().find("'ulaw'") != std::string::npos);
    }

    SECTION("COMM stops before the compression code")
    {
        std::vector<uint8_t> chunks;
        putAiffCOMM(chunks, 1, 4, 16);
        putAiffSSND(chunks, 0, rampAudio(8));
        auto f = assembleAifc(chunks);

        scxt::sample::Sample s;
        REQUIRE(!s.parse_aiff(f.data(), f.size()));
    }

    SECTION("survives truncation at every prefix length")
    {
        std::vector<uint8_t> chunks;
        putAifcCOMM(chunks, 2, 24, 16, "sowt");
        putAiffSSND(chunks, 4, rampAudio(24 * 4));
        auto f = assembleAifc(chunks);
        for (size_t n = 1; n <= f.size(); ++n)
        {
            scxt::sample::Sample s;
            s.parse_aiff(f.data(), n);
        }
        SUCCEED();
    }
}

TEST_CASE("parse_aiff: SSND size that cannot hold its header and offset is refused",
          "[sample][fuzz][aiff]")
{
    std::vector<uint8_t> chunks;
    putAiffCOMM(chunks, 1, 1000000, 16);
    auto sizeAt = chunks.size() + 4;
    putAiffSSND(chunks, 0, rampAudio(32 * 2));

    auto patchBE = [&chunks](size_t at, uint32_t v) {
        std::vector<uint8_t> be;
        putU32BE(be, v);
        std::copy(be.begin(), be.end(), chunks.begin() + at);
    };

    SECTION("size below the 8 byte header") { patchBE(sizeAt, 4); }
    SECTION("size with the high bit set") { patchBE(sizeAt, 0x80000000); }
    SECTION("offset past the chunk") { patchBE(sizeAt + 4, 1000); }
    SECTION("offset past the file when unsized")
    {
        patchBE(sizeAt, 0);
        patchBE(sizeAt + 4, 0xFFFFFFF0);
    }

    auto f = assembleAiff(chunks);
    scxt::sample::Sample s;
    REQUIRE(!s.parse_aiff(f.data(), f.size()));
}

TEST_CASE("parse_aiff: SSND size of zero runs to the end of the file", "[sample][fuzz][aiff]")
{
    auto build = [](uint32_t commFrames, uint32_t offset) {
        std::vector<uint8_t> chunks;
        putAiffCOMM(chunks, 2, commFrames, 16);
        auto sizeAt = chunks.size() + 4;
        putAiffSSND(chunks, offset, rampAudio(32 * 4));
        std::fill_n(chunks.begin() + sizeAt, 4, (uint8_t)0);
        return assembleAiff(chunks);
    };

    auto check = [](std::vector<uint8_t> f, size_t frames) {
        scxt::sample::Sample s;
        REQUIRE(s.parse_aiff(f.data(), f.size()));
        REQUIRE(s.getSampleLength() == frames);
        CHECK(s.GetSamplePtrI16(0)[0] == 0x0001);
        CHECK(s.GetSamplePtrI16(1)[0] == 0x0203);
        auto last = (int)(frames - 1) * 4;
        CHECK(s.GetSamplePtrI16(1)[frames - 1] == (int16_t)(((last + 2) << 8) | (last + 3)));
    };

    SECTION("COMM frame count is right") { check(build(32, 0), 32); }
    SECTION("COMM frame count is short") { check(build(20, 0), 20); }
    SECTION("COMM frame count is too long") { check(build(100000, 0), 32); }
    SECTION("COMM frame count is zero too") { check(build(0, 0), 32); }
    SECTION("offset is still skipped") { check(build(0, 6), 32); }
    SECTION("survives truncation at every prefix length")
    {
        auto f = build(0, 4);
        for (size_t n = 1; n <= f.size(); ++n)
        {
            scxt::sample::Sample s;
            s.parse_aiff(f.data(), n);
        }
        SUCCEED();
    }
}

TEST_CASE("Sample allocators refuse lengths they cannot hold", "[sample][fuzz]")
{
    for (int64_t len : {(int64_t)-8, (int64_t)INT32_MAX, (int64_t)0x80000000, (int64_t)0xFFFFFFF8,
                        ((int64_t)1 << 32) + 100})
    {
        INFO("length " << len);
        scxt::sample::Sample s;
        CHECK(!s.allocateI16(0, len));
        CHECK(!s.sampleData[0]);
        CHECK(!s.allocateF32(0, len));
        CHECK(!s.sampleData[0]);
    }

    scxt::sample::Sample s;
    CHECK(s.allocateI16(0, 0));
    CHECK(s.allocateF32(0, 100));
}

TEST_CASE("load_data: a 4 GiB count is refused before the data is read", "[sample][fuzz][wav]")
{
    // what an 8 bit mono wav of 4 GiB asks for, without needing the file
    uint8_t one{0};
    scxt::sample::Sample s;
    CHECK(!s.load_data_ui8(0, &one, 0xFFFFFFF8, 1));
    CHECK(!s.load_data_f32(0, &one, 0xFFFFFFF8, 4));
}

namespace
{
struct FlacInfo
{
    uint64_t frames{256};
    int channels{1};
    int bits{16};
};

void putFlacStreamInfo(std::vector<uint8_t> &b, const FlacInfo &i, bool last)
{
    b.push_back(last ? 0x80 : 0x00);
    b.insert(b.end(), {0, 0, 34});
    putU16BE(b, 256); // min and max block size
    putU16BE(b, 256);
    b.insert(b.end(), 6, 0); // frame sizes unknown
    uint64_t packed = ((uint64_t)48000 << 44) | ((uint64_t)(i.channels - 1) << 41) |
                      ((uint64_t)(i.bits - 1) << 36) | i.frames;
    putU32BE(b, (uint32_t)(packed >> 32));
    putU32BE(b, (uint32_t)packed);
    b.insert(b.end(), 16, 0); // no md5
}

uint32_t flacCRC(const std::vector<uint8_t> &b, int width, uint32_t poly)
{
    uint32_t crc{0};
    for (auto v : b)
    {
        crc ^= (uint32_t)v << (width - 8);
        for (int i = 0; i < 8; ++i)
            crc = (crc << 1) ^ ((crc >> (width - 1)) & 1 ? poly : 0);
        crc &= (1u << width) - 1;
    }
    return crc;
}

// 256 samples of 0x0101.. as one constant subframe per channel
void putFlacFrame(std::vector<uint8_t> &b, int channels, int bits)
{
    std::vector<uint8_t> fr{0xFF, 0xF8, 0x60};
    fr.push_back((uint8_t)(((channels - 1) << 4) | ((bits == 16 ? 4 : 6) << 1)));
    fr.push_back(0);   // frame number
    fr.push_back(255); // block size - 1
    fr.push_back((uint8_t)flacCRC(fr, 8, 0x07));
    for (int c = 0; c < channels; ++c)
    {
        fr.push_back(0);
        fr.insert(fr.end(), bits / 8, 1);
    }
    putU16BE(fr, (uint16_t)flacCRC(fr, 16, 0x8005));
    b.insert(b.end(), fr.begin(), fr.end());
}

std::vector<uint8_t> buildFlac(const std::vector<FlacInfo> &infos, int frameChannels = 1,
                               int frameBits = 16)
{
    std::vector<uint8_t> f;
    putTag(f, "fLaC");
    for (size_t i = 0; i < infos.size(); ++i)
        putFlacStreamInfo(f, infos[i], i + 1 == infos.size());
    putFlacFrame(f, frameChannels, frameBits);
    return f;
}

uint32_t oggCRC(const std::vector<uint8_t> &b, size_t from)
{
    uint32_t crc{0};
    for (size_t i = from; i < b.size(); ++i)
    {
        crc ^= (uint32_t)b[i] << 24;
        for (int j = 0; j < 8; ++j)
            crc = (crc << 1) ^ (crc & 0x80000000 ? 0x04C11DB7 : 0);
    }
    return crc;
}
} // namespace

TEST_CASE("parseFlac: valid built files parse", "[sample][fuzz][flac]")
{
    auto check = [](const std::vector<uint8_t> &f, int channels) {
        scxt::sample::Sample s;
        REQUIRE(s.parseFlac(f.data(), f.size()));
        CHECK(s.channels == channels);
        REQUIRE(s.getSampleLength() == 256);
        for (int c = 0; c < channels; ++c)
        {
            if (s.bitDepth == scxt::sample::Sample::BD_I16)
                CHECK(s.GetSamplePtrI16(c)[255] == 0x0101);
            else
                CHECK(s.GetSamplePtrF32(c)[255] == Approx(0x010101 / 8388608.f));
        }
    };
    SECTION("mono 16") { check(buildFlac({{256, 1, 16}}), 1); }
    SECTION("stereo 16") { check(buildFlac({{256, 2, 16}}, 2), 2); }
    SECTION("mono 24") { check(buildFlac({{256, 1, 24}}, 1, 24), 1); }
    SECTION("no declared length") { check(buildFlac({{0, 1, 16}}), 1); }
    SECTION("the last of two STREAMINFOs wins")
    {
        check(buildFlac({{16, 1, 16}, {256, 1, 16}}), 1);
    }
}

TEST_CASE("parseFlac: a length past what fits is refused", "[sample][fuzz][flac]")
{
    for (int bits : {16, 24})
    {
        for (uint64_t frames :
             {(uint64_t)0x80000000, (uint64_t)0xFFFFFFF8, ((uint64_t)1 << 32) + 100})
        {
            INFO(frames << " frames at " << bits << " bits");
            auto f = buildFlac({{frames, 1, bits}}, 1, bits);
            scxt::sample::Sample s;
            CHECK(!s.parseFlac(f.data(), f.size()));
        }
    }
}

TEST_CASE("parseFlac: an unsupported later STREAMINFO is refused", "[sample][fuzz][flac]")
{
    std::vector<uint8_t> f;
    SECTION("channels") { f = buildFlac({{16, 1, 16}, {256, 3, 16}}); }
    SECTION("bit depth") { f = buildFlac({{16, 1, 16}, {256, 1, 2}}); }

    scxt::sample::Sample s;
    CHECK(!s.parseFlac(f.data(), f.size()));
}

TEST_CASE("parseFlac: a frame with fewer channels than STREAMINFO is refused",
          "[sample][fuzz][flac]")
{
    auto f = buildFlac({{256, 2, 16}}, 1);
    scxt::sample::Sample s;
    CHECK(!s.parseFlac(f.data(), f.size()));
}

TEST_CASE("parseOpus: a length past what fits is refused", "[sample][fuzz][opus]")
{
    auto p = fs::path(SCXT_TEST_SOURCE_DIR) / "resources" / "test_samples" /
             fs::u8path("\xE8\x81\xB2\xE9\x9F\xB3\xE4\xB8\x8D\xE5\xA5\xBD.opus");
    std::ifstream in(p, std::ios::binary);
    REQUIRE(in);
    std::vector<uint8_t> f((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());

    const std::string oggs{"OggS"};
    auto it = std::find_end(f.begin(), f.end(), oggs.begin(), oggs.end());
    REQUIRE(it != f.end());
    auto page = (size_t)(it - f.begin());
    REQUIRE(page + 27 < f.size());
    const std::vector<uint8_t> src(f.begin() + page, f.end());
    const size_t segs = src[26];
    REQUIRE(src.size() > 27 + segs);

    // opusfile measures from the first audio page, so the fixture's only one becomes two
    size_t split{0}, splitBytes{0}, packets{0};
    for (size_t i = 0; i < segs && packets < 4; ++i)
    {
        splitBytes += src[27 + i];
        split = i + 1;
        packets += src[27 + i] < 255;
    }
    REQUIRE(split < segs);

    f.resize(page);
    auto putPage = [&](size_t seg0, size_t seg1, size_t from, size_t to, uint64_t granule,
                       bool last) {
        auto at = f.size();
        f.insert(f.end(), src.begin(), src.begin() + 27);
        f[at + 5] = last ? 4 : 0;
        patchU32(f, at + 6, (uint32_t)granule);
        patchU32(f, at + 10, (uint32_t)(granule >> 32));
        f[at + 18] = (uint8_t)(src[18] + last); // page sequence
        patchU32(f, at + 22, 0);
        f[at + 26] = (uint8_t)(seg1 - seg0);
        f.insert(f.end(), src.begin() + 27 + seg0, src.begin() + 27 + seg1);
        f.insert(f.end(), src.begin() + 27 + segs + from, src.begin() + 27 + segs + to);
        patchU32(f, at + 22, oggCRC(f, at));
    };
    putPage(0, split, 0, splitBytes, packets * 960, false);
    putPage(split, segs, splitBytes, src.size() - 27 - segs, ((uint64_t)1 << 32) + 1000, true);

    scxt::sample::Sample s;
    CHECK(!s.parseOpus(f.data(), f.size()));
    // so a rejected page or stream cannot pass for the length check
    CHECK(s.getErrorString().find("allocate") != std::string::npos);
}
