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

// #include "resampling.h"
#include "sample/sample.h"
// #include <windows.h>
// #include <mmreg.h>
#include "riff_memfile.h"
#include "riff_wave.h"
#include "smpl_manufacturer.h"
// #include "sampler_state.h"
#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>

#define ADD_ERROR_MESSAGE(...)                                                                     \
    {                                                                                              \
        std::ostringstream oss;                                                                    \
        oss << __VA_ARGS__;                                                                        \
        addError(oss.str());                                                                       \
    }

namespace scxt::sample
{
// TODO [prior] parse INAM etc etc metadata
bool Sample::parse_riff_wave(void *data, size_t filesize, bool skip_riffchunk)
{
    size_t datasize;
    scxt::sample::loaders::RIFFMemFile mf(data, filesize);
    if (!skip_riffchunk && !mf.riff_descend_RIFF_or_LIST('WAVE', &datasize))
    {
        ADD_ERROR_MESSAGE("Failed to load wave: not a WAVE LIST");
        return false;
    }

    loaders::wavheader wh{};
    off_t wr = mf.TellI();
    if (!mf.riff_descend('fmt ', &datasize))
    {
        ADD_ERROR_MESSAGE("Failed to load wav: No 'fmt ' chunk found");
        return false;
    }

    // cbSize is optional, so a plain PCM fmt is two bytes short of wavheader
    if (datasize < sizeof(loaders::wavheader) - sizeof(wh.cbSize) ||
        !mf.Read(&wh, std::min(datasize, sizeof(loaders::wavheader))))
    {
        ADD_ERROR_MESSAGE("Failed to load wav: 'fmt ' chunk is " << datasize << " bytes");
        return false;
    }

    if (!wh.nSamplesPerSec)
    {
        ADD_ERROR_MESSAGE("Failed to load wav: header samples per second == 0");
        return false;
    }
    if (!wh.nChannels)
    {
        ADD_ERROR_MESSAGE("Failed to load wav: channels == 0");
        return false;
    }
    if (!wh.wBitsPerSample)
    {
        ADD_ERROR_MESSAGE("Failed to load wav: bits per sample == 0");
        return false;
    }

    // if the wav file is in EXTENSIBLE format, read the subformat
    loaders::GUID SubFormat{};
    if (wh.wFormatTag == WAVE_FORMAT_EXTENSIBLE)
    {
        if (datasize < sizeof(loaders::wavheader) + 6 + sizeof(loaders::GUID))
        {
            ADD_ERROR_MESSAGE("Failed to load wav: extensible 'fmt ' chunk is " << datasize
                                                                                << " bytes");
            return false;
        }
        mf.ReadWORD();  // Samples
        mf.ReadDWORD(); // dwChannelMask
        mf.Read(&SubFormat, sizeof(loaders::GUID));
    }

    bool isPCM = wh.wFormatTag == WAVE_FORMAT_PCM ||
                 (wh.wFormatTag == WAVE_FORMAT_EXTENSIBLE && SubFormat == KSDATAFORMAT_SUBTYPE_PCM);
    // PCM depths like 12 bit are stored left-justified in the next whole byte
    int containerBits = (uint16_t)wh.wBitsPerSample;
    if (isPCM)
        containerBits = ((containerBits + 7) / 8) * 8;

    mf.SeekI(wr);
    if (!mf.riff_descend('data', &datasize))
    {
        ADD_ERROR_MESSAGE("Failed to load wav: no 'data' chunk");
        return false;
    }

    size_t WaveDataSize = datasize;
    if (!WaveDataSize)
    {
        ADD_ERROR_MESSAGE("Failed to load wav: datasize is zero");
        return false;
    }
    // 64-bit intermediate: 8 * WaveDataSize overflows int32 for a data chunk over
    // 256MB (a few minutes of hi-res stereo).
    unsigned int WaveDataSamples =
        (unsigned int)((uint64_t)8 * WaveDataSize /
                       ((uint64_t)containerBits * (uint16_t)wh.nChannels));

    /* get pointer to the sampledata */

    unsigned char *loaddata = (unsigned char *)mf.ReadPtr(WaveDataSize);
    if (!loaddata)
    {
        ADD_ERROR_MESSAGE("Failed to load wav: read of " << WaveDataSize << " returned a null");
        return false;
    }
    if (!SetMeta(wh.nChannels, wh.nSamplesPerSec, WaveDataSamples))
    {
        ADD_ERROR_MESSAGE("Failed to load wav: setMeta failed with "
                          << SCD(wh.nChannels) << SCD(wh.nSamplesPerSec) << SCD(WaveDataSamples));
        return false;
    }

    bool loaded{false};
    if (isPCM)
    {
        if (containerBits == 8)
        {
            if (channels == 2)
            {
                loaded = load_data_ui8(0, loaddata, WaveDataSamples, 2) &&
                         load_data_ui8(1, loaddata + 1, WaveDataSamples, 2);
            }
            else
                loaded = load_data_ui8(0, loaddata, WaveDataSamples, 1);
        }
        else if (containerBits == 16)
        {
            if (channels == 2)
            {
                loaded = load_data_i16(0, loaddata, WaveDataSamples, 4) &&
                         load_data_i16(1, loaddata + 2, WaveDataSamples, 4);
            }
            else
                loaded = load_data_i16(0, loaddata, WaveDataSamples, 2);
        }
        else if (containerBits == 24)
        {
            if (channels == 2)
            {
                loaded = load_data_i24(0, loaddata, WaveDataSamples, 6) &&
                         load_data_i24(1, loaddata + 3, WaveDataSamples, 6);
            }
            else
                loaded = load_data_i24(0, loaddata, WaveDataSamples, 3);
        }
        else if (containerBits == 32)
        {
            if (channels == 2)
            {
                loaded = load_data_i32(0, loaddata, WaveDataSamples, 8) &&
                         load_data_i32(1, loaddata + 4, WaveDataSamples, 8);
            }
            else
                loaded = load_data_i32(0, loaddata, WaveDataSamples, 4);
        }
        else
        {
            ADD_ERROR_MESSAGE("Failed to load: " << SCD(wh.wBitsPerSample)
                                                 << " must be at most 32 for PCM");
            return false;
        }
    }
    else if (wh.wFormatTag == WAVE_FORMAT_IEEE_FLOAT ||
             (wh.wFormatTag == WAVE_FORMAT_EXTENSIBLE &&
              SubFormat == KSDATAFORMAT_SUBTYPE_IEEE_FLOAT))
    {
        if (wh.wBitsPerSample == 32)
        {
            if (channels == 2)
            {
                loaded = load_data_f32(0, loaddata, WaveDataSamples, 8) &&
                         load_data_f32(1, loaddata + 4, WaveDataSamples, 8);
            }
            else
                loaded = load_data_f32(0, loaddata, WaveDataSamples, 4);
        }
        else if (wh.wBitsPerSample == 64)
        {
            if (channels == 2)
            {
                loaded = load_data_f64(0, loaddata, WaveDataSamples, 16) &&
                         load_data_f64(1, loaddata + 8, WaveDataSamples, 16);
            }
            else
                loaded = load_data_f64(0, loaddata, WaveDataSamples, 8);
        }
        else
        {
            ADD_ERROR_MESSAGE("Failed to load wav: " << SCD(wh.wBitsPerSample)
                                                     << " must be 32 or 64 for FLOAT wav");
            return false;
        }
    }
    else
    {
        ADD_ERROR_MESSAGE("Failed to load wav: Format Tag 0x"
                          << std::hex << std::setw(4) << std::setfill('0') << wh.wFormatTag
                          << " must be IEEE FLOAT (0x" << std::hex << std::setw(4)
                          << std::setfill('0') << WAVE_FORMAT_IEEE_FLOAT << ") or PCM (0x"
                          << std::hex << std::setw(4) << std::setfill('0') << WAVE_FORMAT_PCM
                          << ")");
        return false;
    }
    if (!loaded)
    {
        ADD_ERROR_MESSAGE("Failed to load wav: unable to allocate " << WaveDataSamples
                                                                    << " samples");
        return false;
    }
    this->sample_loaded = true;

    // read smpl chunk
    mf.SeekI(wr, scxt::sample::loaders::mf_FromStart);
    bool smplTuned{false};
    loaders::SamplerChunk smpl_chunk{};
    if (mf.riff_descend('smpl', &datasize) && datasize >= sizeof(loaders::SamplerChunk) &&
        mf.Read(&smpl_chunk, sizeof(loaders::SamplerChunk)))
    {
        loaders::SampleLoop smpl_loop{};

        auto chunkStart = mf.TellI() - sizeof(loaders::SamplerChunk);
        auto tuning = loaders::smplTuning(smpl_chunk);

        auto loops = (uint64_t)(uint32_t)smpl_chunk.cSampleLoops;
        auto cb = (uint64_t)(uint32_t)smpl_chunk.cbSamplerData;

        // akai writes a loop record even at a count of none, so find the data from the end;
        // some writers put the loop size in cbSamplerData, which only shows as a misfit
        if (cb > 0 &&
            sizeof(loaders::SamplerChunk) + loops * sizeof(loaders::SampleLoop) + cb <= datasize)
        {
            auto afterHeader = mf.TellI();
            mf.SeekI(chunkStart + datasize - cb);
            auto *tail = (const uint8_t *)mf.ReadPtr(cb);
            if (tail)
                tuning = loaders::smplManufacturerTuning(smpl_chunk, tail, cb, tuning);
            mf.SeekI(afterHeader);
        }

        meta.key_root = tuning.rootKey;
        meta.detune = tuning.cents;
        meta.rootkey_present = true;
        smplTuned = true;

        if (loops > 0 && sizeof(loaders::SamplerChunk) + sizeof(loaders::SampleLoop) <= datasize &&
            mf.Read(&smpl_loop, sizeof(loaders::SampleLoop)))
        {
            meta.loop_present = true;
            // SC wants the end as the first frame after the loop; saturate so 0xFFFFFFFF stays big
            meta.loop_start = (uint32_t)smpl_loop.dwStart;
            meta.loop_end = (unsigned int)std::min<uint64_t>(
                (uint64_t)(uint32_t)smpl_loop.dwEnd + 1, UINT32_MAX);
            if (smpl_loop.dwType == 1)
                meta.playmode = pm_forward_loop_bidirectional;
            else
                meta.playmode = pm_forward_loop;
        }
    }

    // read inst chunk
    mf.SeekI(wr);
    loaders::wave_inst_chunk INST{};
    if (mf.riff_descend('inst', &datasize) && datasize >= sizeof(INST) &&
        mf.Read(&INST, sizeof(INST)))
    {
        meta.key_low = INST.key_low;
        meta.key_high = INST.key_high;
        meta.vel_low = INST.vel_low;
        meta.vel_high = INST.vel_high;
        meta.key_present = true;
        meta.vel_present = true;
        // smpl is the more common carrier of the unity note, so it wins when both are there
        if (!smplTuned)
        {
            meta.key_root = INST.key_root;
            meta.detune = (int8_t)INST.detune_cents;
            meta.rootkey_present = true;
        }
    }

    // read acid chunk
    mf.SeekI(wr);
    loaders::wave_acid_chunk ACID{};
    if (mf.riff_descend('acid', &datasize) && datasize >= sizeof(ACID) &&
        mf.Read(&ACID, sizeof(ACID)))
    {
        if (!(ACID.type & 0x01))
            meta.n_beats = ACID.n_beats;
    }

    // read LIST:INFO chunk & subchunks
    mf.SeekI(wr);
    if (mf.RIFFDescendSearch('INFO'))
    {
        size_t chunksize;
        int tag;
        while (mf.RIFFPeekChunk(&tag, &chunksize))
        {
            switch (tag)
            {
            case 'INAM':
            {
                // RIFFReadChunk can return null; chunk data isn't NUL-terminated
                // and may be longer than name[], so copy bounded and terminate.
                size_t inamLen = 0;
                auto *inam = (char *)mf.RIFFReadChunk(nullptr, &inamLen);
                if (inam)
                {
                    size_t n = std::min(inamLen, sizeof(name) - 1);
                    memcpy(name, inam, n);
                    name[n] = 0;
                }
            }
            break;
            default:
                mf.RIFFSkipChunk();
                break;
            };
        }
        mf.RIFFAscend(true);
    }

    // read cuepoints (as slices)
    mf.SeekI(wr);
    if (mf.riff_descend('cue ', &datasize))
    {
        int32_t cuepoints = mf.ReadDWORD();

        if (cuepoints > 1)
        {
            // Don't trust the count: a hostile file can request a giant alloc.
            // Cap to the cue points the file can actually contain.
            size_t maxCue = mf.bytesRemaining() / sizeof(loaders::CuePoint);
            if ((size_t)cuepoints > maxCue)
                cuepoints = (int32_t)maxCue;
        }

        if (cuepoints > 1)
        {
            // zero-init so a truncated read leaves 0, not uninitialized slices
            meta.slice_start = new int[cuepoints]();
            meta.slice_end = new int[cuepoints]();
            meta.slice_end[cuepoints - 1] = sampleLengthPerChannel;
            meta.n_slices = cuepoints;
            meta.playmode = pm_forward_hitpoints;
            meta.playmode_present = true;

            for (int i = 0; i < cuepoints; i++)
            {
                loaders::CuePoint cp;
                if (!mf.Read(&cp, sizeof(loaders::CuePoint)))
                    break;
                meta.slice_start[i] = cp.dwSampleOffset;
                if (i)
                    meta.slice_end[i - 1] = cp.dwSampleOffset;
            }
        }
    }
    else
    {
        // read acidpoints (as slices)
        mf.SeekI(wr);
        if (mf.riff_descend('strc', &datasize))
        {
            loaders::wave_strc_header header;
            // audio is already loaded; slices are optional, so a truncated strc
            // chunk just means "no slices", not a failed sample load
            if (!mf.Read(&header, sizeof(header)))
                return true;
            int32_t subchunks = header.subchunks - 1; // first entry seem different

            if (subchunks > 1)
            {
                // Cap by what the file holds: one skipped first entry + subchunks.
                size_t maxEntries = mf.bytesRemaining() / sizeof(loaders::wave_strc_entry);
                size_t cap = (maxEntries > 0) ? (maxEntries - 1) : 0;
                if ((size_t)subchunks > cap)
                    subchunks = (int32_t)cap;
            }

            if (subchunks > 1)
            {
                // zero-init so a truncated read leaves 0, not uninitialized slices
                meta.slice_start = new int[subchunks]();
                meta.slice_end = new int[subchunks]();
                meta.slice_end[subchunks - 1] = sampleLengthPerChannel;
                meta.n_slices = subchunks;
                meta.playmode = pm_forward_hitpoints;
                meta.playmode_present = true;

                mf.SeekI(sizeof(loaders::wave_strc_entry),
                         scxt::sample::loaders::mf_FromCurrent); // skip first entry

                for (int i = 0; i < subchunks; i++)
                {
                    loaders::wave_strc_entry entry;
                    if (!mf.Read(&entry, sizeof(loaders::wave_strc_entry)))
                        break;
                    meta.slice_start[i] = entry.spos1;
                    if (i)
                        meta.slice_end[i - 1] = entry.spos1;
                }
            }
        }
    }

    return true;
}
} // namespace scxt::sample
