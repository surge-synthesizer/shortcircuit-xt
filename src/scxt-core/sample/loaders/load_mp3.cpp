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

#include "sample/sample.h"

#if SCXT_USE_MP3
#define MINIMP3_IMPLEMENTATION

#include <fstream>

// arm64ec defines __ARM_ARCH but not _M_ARM64, so minimp3 takes its armv6 gcc asm path
#if defined(_M_ARM64EC)
#pragma push_macro("__ARM_ARCH")
#undef __ARM_ARCH
#endif
#include "minimp3.h"
#include "minimp3_ex.h"
#if defined(_M_ARM64EC)
#pragma pop_macro("__ARM_ARCH")
#endif
namespace scxt::sample
{
bool Sample::parseMP3(const uint8_t *data, size_t len)
{
    try
    {
        fs::path tf = fs::temp_directory_path();
        auto rf = rand() % 1000000;
        auto ff = tf / (std::string("scxt_mp3_temp_") + std::to_string(rf) + ".mp3");

        while (fs::exists(ff))
        {
            rf = rand() % 1000000;
            ff = tf / (std::string("scxt_mp3_temp_") + std::to_string(rf) + ".mpe");
        }

        std::ofstream outFile(ff, std::ios::binary);
        if (!outFile)
        {
            return false;
        }
        outFile.write((const char *)data, len);
        outFile.close();

        auto res = parseMP3(ff);

        fs::remove(ff);
        return res;
    }
    catch (fs::filesystem_error &e)
    {
        SCLOG_IF(warnings, "Unable to load MP# temp file " << e.what());
        return false;
    }
}

bool Sample::parseMP3(const fs::path &p)
{
    mp3dec_t mp3d;
    mp3dec_file_info_t info;
#if WIN32
    int count =
        MultiByteToWideChar(CP_UTF8, 0, p.u8string().c_str(), p.u8string().length(), NULL, 0);
    std::wstring wstr(count, 0);
    MultiByteToWideChar(CP_UTF8, 0, p.u8string().c_str(), p.u8string().length(), &wstr[0], count);
    if (mp3dec_load_w(&mp3d, &wstr[0], &info, nullptr, nullptr))
    {
        addError("Failed to parse MP3");
        return false;
    }
#else
    if (mp3dec_load(&mp3d, p.u8string().c_str(), &info, nullptr, nullptr))
    {
        addError("Failed to parse MP3");
        return false;
    }
#endif

    if (info.channels < 1 || info.channels > 2)
    {
        addError("Unable to load " + std::to_string(info.channels) + " channel MP3");
        return false;
    }

    sample_rate = info.hz;
    channels = info.channels;
    sampleLengthPerChannel = info.samples / info.channels;
    bitDepth = BD_I16;

    if (channels == 1)
    {
        if (!allocateI16(0, sampleLengthPerChannel))
        {
            addError("Unable to allocate MP3 sample data");
            free(info.buffer);
            return false;
        }
        auto *dat = GetSamplePtrI16(0);
        memcpy(dat, info.buffer, sampleLengthPerChannel * sizeof(mp3d_sample_t));
    }
    else
    {
        if (!allocateI16(0, sampleLengthPerChannel) || !allocateI16(1, sampleLengthPerChannel))
        {
            addError("Unable to allocate MP3 sample data");
            free(info.buffer);
            return false;
        }

        auto *dat0 = GetSamplePtrI16(0);
        auto *dat1 = GetSamplePtrI16(1);

        // de-interleave by hand I guess
        for (int i = 0; i < sampleLengthPerChannel; ++i)
        {
            dat0[i] = info.buffer[i * 2];
            dat1[i] = info.buffer[i * 2 + 1];
        }
    }

    free(info.buffer);

    return true;
}
} // namespace scxt::sample
#else
namespace scxt::sample
{
bool Sample::parseMP3(const fs::path &p)
{
    addError("This version of ShortCircuit has no MP3 support");
    return false;
}
bool Sample::parseMP3(const uint8_t *data, size_t len)
{
    addError("This version of ShortCircuit has no MP3 support");
    return false;
}
} // namespace scxt::sample
#endif
