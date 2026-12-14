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

#ifndef SCXT_SRC_SCXT_CORE_SAMPLE_LOADERS_SMPL_MANUFACTURER_H
#define SCXT_SRC_SCXT_CORE_SAMPLE_LOADERS_SMPL_MANUFACTURER_H

#include <cstddef>
#include <cstdint>

#include "riff_wave.h"

/*
 * A WAV smpl chunk ends with cbSamplerData bytes whose layout belongs to the
 * manufacturer named in dwManufacturer. Some samplers keep their real root and
 * tune there rather than in the standard fields. Each maker gets one decoder
 * that takes the standard unity/fraction tuning and returns it adjusted, or
 * unchanged when its bytes don't fit what we know.
 *
 * To add a maker: one decoder below, one case in smplManufacturerTuning.
 */
namespace scxt::sample::loaders
{
// mma ids: top byte is the id length, low bytes the id; 0 unless a one-byte id
inline uint8_t mmaOneByteId(int32_t manufacturer)
{
    auto m = (uint32_t)manufacturer;
    // some writers leave the length byte at 0
    if ((m >> 24) > 1 || (m & 0x00FFFF00))
        return 0;
    return m & 0xFF;
}

static constexpr uint8_t mmaAkai{0x47};

/*
 * Akai S5000/S6000, 18 bytes:
 *   0-1  02 00
 *   2    root key
 *   3    semitone tune, signed
 *   4    fine tune in cents, signed
 *   6    02 looped, 00 not (unused here)
 *   14   frame count - 1, 32 bit (unused here)
 * the hardware plays recorded pitch + (key - root) + semi + fine cents.
 * dwMIDIUnityNote is written as root + semi, so it is not the root.
 */
inline SmplTuning akaiSmplTuning(const SamplerChunk &c, const uint8_t *data, size_t len,
                                 SmplTuning standard)
{
    if (!data || len < 5 || data[2] > 127)
        return standard;

    auto root = (int)data[2];
    auto semi = (int)(int8_t)data[3];
    auto fine = (int)(int8_t)data[4];

    // a block that disagrees with unity is some other layout under akai's id
    if (c.dwMIDIUnityNote != root + semi)
        return standard;

    SmplTuning res;
    res.rootKey = root;
    res.cents = standard.cents + semi * 100.f + fine;
    return res;
}

// data and len are the cbSamplerData bytes at the end of the smpl chunk
inline SmplTuning smplManufacturerTuning(const SamplerChunk &c, const uint8_t *data, size_t len,
                                         SmplTuning standard)
{
    switch (mmaOneByteId(c.dwManufacturer))
    {
    case mmaAkai:
        return akaiSmplTuning(c, data, len, standard);
    default:
        return standard;
    }
}
} // namespace scxt::sample::loaders

#endif // SCXT_SRC_SCXT_CORE_SAMPLE_LOADERS_SMPL_MANUFACTURER_H
