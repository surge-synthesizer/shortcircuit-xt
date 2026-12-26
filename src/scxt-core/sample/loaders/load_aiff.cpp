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

#include "riff_memfile.h"
#include <cassert>
#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "sample/sample.h"

namespace scxt::sample
{
#define UnsignedToFloat(u) (((double)((long)(u - 2147483647L - 1))) + 2147483648.0)

double ConvertFromIeeeExtended(unsigned char *bytes /* LCN */)
{
    double f;
    int expon;
    unsigned long hiMant, loMant;

    expon = ((bytes[0] & 0x7F) << 8) | (bytes[1] & 0xFF);
    hiMant = ((unsigned long)(bytes[2] & 0xFF) << 24) | ((unsigned long)(bytes[3] & 0xFF) << 16) |
             ((unsigned long)(bytes[4] & 0xFF) << 8) | ((unsigned long)(bytes[5] & 0xFF));
    loMant = ((unsigned long)(bytes[6] & 0xFF) << 24) | ((unsigned long)(bytes[7] & 0xFF) << 16) |
             ((unsigned long)(bytes[8] & 0xFF) << 8) | ((unsigned long)(bytes[9] & 0xFF));

    if (expon == 0 && hiMant == 0 && loMant == 0)
    {
        f = 0;
    }
    else
    {
        if (expon == 0x7FFF)
        { /* Infinity or NaN */
            f = std::numeric_limits<float>::infinity();
        }
        else
        {
            expon -= 16383;
            f = std::ldexp(UnsignedToFloat(hiMant), expon -= 31);
            f += std::ldexp(UnsignedToFloat(loMant), expon -= 32);
        }
    }

    if (bytes[0] & 0x80)
        return -f;
    else
        return f;
}

#pragma pack(push, 1)

struct aiff_CommonChunk
{
    uint16_t numChannels;
    uint32_t numSampleFrames;
    uint16_t sampleSize;
    unsigned char sampleRate[10];
};

struct aiff_loop
{
    uint16_t playmode;
    uint16_t marker_start, marker_end;
};

struct aiff_marker
{
    uint16_t id;
    uint32_t pos;
    // pstring comes here
};
struct aiff_INST_chunk
{
    char baseNote;
    char detune;
    char lowNote;
    char highNote;
    char lowvelocity;
    char highvelocity;
    short gain;
    aiff_loop sustainLoop;
    aiff_loop releaseLoop;
};

#pragma pack(pop)

bool Sample::parse_aiff(void *data, size_t filesize)
{
    int datasize;
    scxt::sample::loaders::RIFFMemFile mf(data, filesize);
    mf.useWaveEndian = false;
    bool isAIFC{false};
    if (!mf.iff_descend_FORM('AIFF', &datasize))
    {
        mf.SeekI(0);
        if (!mf.iff_descend_FORM('AIFC', &datasize))
        {
            addError("Unable to locate 'AIFF' or 'AIFC' form in file");
            return false;
        }
        isAIFC = true;
    }
    off_t wr = mf.TellI();

    if (!mf.iff_descend('COMM', &datasize))
    {
        addError("Unable to locate 'COMM' chunk in file");
        return false;
    }
    aiff_CommonChunk cc;
    // read header
    if (!mf.Read(&cc, sizeof(cc)))
    {
        addError("AIFF 'COMM' chunk is truncated");
        return false;
    }
    channels = sst::basic_blocks::mechanics::swap_endian_16(cc.numChannels);
    if (channels > 2)
    {
        addError("Unable to load aif with " + std::to_string(channels) + " channels");
        return false;
    }
    int nsamples = sst::basic_blocks::mechanics::swap_endian_32(cc.numSampleFrames);
    int bitdepth = sst::basic_blocks::mechanics::swap_endian_16(cc.sampleSize);
    // depths like 12 bit are stored left-justified in the next whole byte
    int bytesPerSample = (bitdepth + 7) / 8;

    enum class Encoding
    {
        INT_BE,
        INT_LE,
        FLOAT_BE
    } encoding{Encoding::INT_BE};
    if (isAIFC)
    {
        char compression[4];
        if (datasize < (int)(sizeof(cc) + 4) || !mf.Read(compression, 4))
        {
            addError("AIFC 'COMM' chunk has no compression type");
            return false;
        }
        auto code = std::string(compression, 4);
        if (code == "NONE" || code == "twos")
        {
            encoding = Encoding::INT_BE;
        }
        else if (code == "sowt")
        {
            encoding = Encoding::INT_LE;
        }
        else if (code == "fl32" || code == "FL32")
        {
            encoding = Encoding::FLOAT_BE;
            bytesPerSample = 4;
        }
        else if (code == "fl64" || code == "FL64")
        {
            encoding = Encoding::FLOAT_BE;
            bytesPerSample = 8;
        }
        else
        {
            addError("AIFC compression '" + code + "' is not supported");
            return false;
        }
    }

    // load sample data
    mf.SeekI(wr);
    if (!mf.iff_descend('SSND', &datasize))
    {
        addError("AIFF file is missing 'SSND' chunk");
        return false;
    }
    // a recorder which never finalized leaves the size at 0, so take the rest of the file
    bool unsizedSSND = datasize == 0;
    int64_t ssndBytes = unsizedSSND ? (int64_t)mf.bytesRemaining() : datasize;

    uint32_t offset = sst::basic_blocks::mechanics::swap_endian_32(mf.ReadDWORD());
    mf.ReadDWORD();                                          // block size
    mf.SeekI(offset, scxt::sample::loaders::mf_FromCurrent); // skip alignment padding

    // SSND chunk content is: 4-byte offset + 4-byte blockSize + `offset` bytes
    // of padding + the actual audio data. Logic factory AIFFs use a non-zero
    // offset (e.g. 386 bytes), and ignoring it causes ReadPtr to walk past the
    // chunk end and return null → SIGSEGV in the loader.
    if (ssndBytes < 8 || offset > ssndBytes - 8)
    {
        addError("AIFF 'SSND' chunk is too short for its own header and offset");
        return false;
    }
    size_t audioBytes = (size_t)(ssndBytes - 8 - offset);
    unsigned char *loaddata = (unsigned char *)mf.ReadPtr(audioBytes);
    if (!loaddata)
    {
        addError("AIFF 'SSND' chunk is shorter than the declared audio length");
        return false;
    }

    // the COMM frame count is independent of the SSND payload, so a file
    // that declares more frames than the chunk holds makes the load_data_*
    // helpers read past the mapped buffer. Clamp to what the SSND data can
    // actually supply before SetMeta allocates and the loaders fill it.
    unsigned int bytesPerFrame = (unsigned int)channels * bytesPerSample;
    if (bytesPerFrame > 0)
    {
        size_t maxFrames = audioBytes / bytesPerFrame;
        // the frame count goes unwritten along with the size
        if (unsizedSSND && nsamples == 0)
            nsamples = (int)maxFrames;
        if (nsamples < 0 || (size_t)nsamples > maxFrames)
        {
            SCLOG_IF(warnings, "AIFF COMM frame count " << nsamples
                                                        << " exceeds SSND payload; clamping to "
                                                        << maxFrames);
            nsamples = (int)maxFrames;
        }
    }

    if (!SetMeta(channels, ConvertFromIeeeExtended(cc.sampleRate), nsamples))
    {
        addError("Unable to setup meta data");
        return false;
    }

    using loader_t = bool (Sample::*)(int, void *, unsigned int, unsigned int);
    loader_t loader{nullptr};
    switch (encoding)
    {
    case Encoding::INT_BE:
        loader = bytesPerSample == 1   ? &Sample::load_data_i8
                 : bytesPerSample == 2 ? &Sample::load_data_i16BE
                 : bytesPerSample == 3 ? &Sample::load_data_i24BE
                 : bytesPerSample == 4 ? &Sample::load_data_i32BE
                                       : nullptr;
        break;
    case Encoding::INT_LE:
        loader = bytesPerSample == 1   ? &Sample::load_data_i8
                 : bytesPerSample == 2 ? &Sample::load_data_i16
                 : bytesPerSample == 3 ? &Sample::load_data_i24
                 : bytesPerSample == 4 ? &Sample::load_data_i32
                                       : nullptr;
        break;
    case Encoding::FLOAT_BE:
        loader = bytesPerSample == 4 ? &Sample::load_data_f32BE : &Sample::load_data_f64BE;
        break;
    }

    bool loaded{loader != nullptr};
    if (loader)
    {
        for (int c = 0; c < channels && loaded; ++c)
            loaded = (this->*loader)(c, loaddata + c * bytesPerSample, nsamples, bytesPerFrame);
    }

    this->sample_loaded = loaded && (sampleData[0] != 0);
    if (!sample_loaded)
    {
        addError("Failed to load sample data - no supported sample/bitdepth combo found bd=" +
                 std::to_string(bitdepth));
        clear_data();
        return false;
    }

    // marker ids are arbitrary, often 1 based, so loops resolve by id not slot
    std::vector<std::pair<uint16_t, uint32_t>> markers;

    // read MARK chunk
    mf.SeekI(wr);
    if (mf.iff_descend('MARK', &datasize))
    {
        uint16_t markercount = sst::basic_blocks::mechanics::swap_endian_16(mf.ReadWORD());

        // cap the count to what the chunk can physically hold (each marker
        // is at least sizeof(aiff_marker) bytes) so a hostile count can't drive a
        // huge allocation; zero-init the arrays so an INST loop referencing an
        // absent marker id reads a defined 0 rather than uninitialized heap; and
        // bail on a short read instead of consuming garbage.
        size_t maxMarkers = mf.bytesRemaining() / sizeof(aiff_marker);
        if (markercount > maxMarkers)
            markercount = (uint16_t)maxMarkers;

        if (markercount > 0)
        {
            meta.slice_start = new int[markercount]();
            meta.slice_end = new int[markercount]();
            meta.n_slices = markercount;

            for (int i = 0; i < markercount; i++)
            {
                aiff_marker marker;
                if (!mf.Read(&marker, sizeof(marker)))
                    break;
                if (!mf.SkipPSTRING())
                    break;
                auto id = sst::basic_blocks::mechanics::swap_endian_16(marker.id);
                auto pos = sst::basic_blocks::mechanics::swap_endian_32(marker.pos);
                meta.slice_start[i] = (int)pos;
                meta.slice_end[i] = (int)pos;
                markers.emplace_back(id, pos);
            }
        }
    }

    // read INST chunk
    mf.SeekI(wr);
    if (mf.iff_descend('INST', &datasize))
    {
        aiff_INST_chunk INST;
        if (mf.Read(&INST, sizeof(INST)))
        {
            meta.key_root = INST.baseNote;
            meta.detune = (int8_t)INST.detune;
            meta.key_low = INST.lowNote;
            meta.key_high = INST.highNote;
            meta.vel_low = INST.lowvelocity;
            meta.vel_high = INST.highvelocity;
            meta.key_present = true;
            meta.rootkey_present = true;
            meta.vel_present = true;

            INST.sustainLoop.marker_start =
                sst::basic_blocks::mechanics::swap_endian_16(INST.sustainLoop.marker_start);
            INST.sustainLoop.marker_end =
                sst::basic_blocks::mechanics::swap_endian_16(INST.sustainLoop.marker_end);
            INST.sustainLoop.playmode =
                sst::basic_blocks::mechanics::swap_endian_16(INST.sustainLoop.playmode);

            if (INST.sustainLoop.playmode)
            {
                if (INST.sustainLoop.playmode == 2)
                    meta.playmode = pm_forward_loop_bidirectional;
                else
                    meta.playmode = pm_forward_loop;
                meta.loop_present = true;
                meta.playmode_present = true;
                auto markerPos = [&markers](uint16_t id) -> uint32_t {
                    for (auto &[mid, pos] : markers)
                        if (mid == id)
                            return pos;
                    return 0;
                };
                meta.loop_start = markerPos(INST.sustainLoop.marker_start);
                // SC wants the loop end point to be the first sample AFTER the loop
                meta.loop_end = markerPos(INST.sustainLoop.marker_end) + 1;
            }
        }
    }

    return true;
}
} // namespace scxt::sample