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

#include "catch2/catch2.hpp"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <string>
#include <vector>

#include "engine/engine.h"
#include "engine/part.h"
#include "engine/zone.h"
#include "messaging/messaging.h"
#include "voice/voice.h"

#include "sfz_test_support.h"
#include "test_utils.h"

// #2899: the report's smpl shape, a loop end in bytes and a cbSamplerData counting the loop

namespace fs = std::filesystem;
using namespace scxt::sfztest;

namespace
{
constexpr uint32_t frames{4096};

struct SmplShape
{
    uint32_t loopCount{1};
    bool writeLoopRecord{true};
    uint32_t loopStart{0};
    uint32_t loopEnd{(frames - 1) * 8}; // bytes, not frames
    uint32_t samplerData{24};           // the loop record's size, not the tail's
};

// stereo 32 bit float at 44.1k with an 18 byte fmt, as the report's file has
void writeBadSmplWav(const fs::path &p, const SmplShape &sh = {})
{
    std::vector<uint8_t> body;
    putTag(body, "WAVE");

    putTag(body, "fmt ");
    putU32(body, 18);
    putU16(body, 3); // IEEE float
    putU16(body, 2);
    putU32(body, 44100);
    putU32(body, 44100 * 8);
    putU16(body, 8);
    putU16(body, 32);
    putU16(body, 0);

    putTag(body, "smpl");
    putU32(body, 36 + (sh.writeLoopRecord ? 24 : 0));
    putU32(body, 0); // manufacturer
    putU32(body, 0); // product
    putU32(body, 1000000000 / 44100);
    putU32(body, 60);
    putU32(body, 0); // pitch fraction
    putU32(body, 0); // smpte format
    putU32(body, 0); // smpte offset
    putU32(body, sh.loopCount);
    putU32(body, sh.samplerData);
    if (sh.writeLoopRecord)
    {
        putU32(body, 0); // cue id
        putU32(body, 0); // forward
        putU32(body, sh.loopStart);
        putU32(body, sh.loopEnd);
        putU32(body, 0); // fraction
        putU32(body, 0); // play count
    }

    putTag(body, "data");
    putU32(body, frames * 8);
    for (uint32_t i = 0; i < frames * 2; ++i)
    {
        auto v = 0.25f * (float)((i / 2) % 64) / 64.f;
        uint32_t u;
        memcpy(&u, &v, sizeof(u));
        putU32(body, u);
    }

    std::vector<uint8_t> riff;
    putTag(riff, "RIFF");
    putU32(riff, (uint32_t)body.size());
    riff.insert(riff.end(), body.begin(), body.end());

    std::ofstream os(p, std::ios::binary);
    os.write((const char *)riff.data(), riff.size());
}

fs::path fixtureDir(const std::string &stem)
{
    auto dir = fs::temp_directory_path() / "scxt-sanitize-tests" / stem;
    fs::remove_all(dir);
    fs::create_directories(dir);
    return dir;
}

struct SanitizeFixture
{
    std::unique_ptr<scxt::engine::Engine> eng{makeEngine()};
    scxt::engine::Group *group{nullptr};
    fs::path wav;

    SanitizeFixture(const std::string &stem, const SmplShape &sh = {})
    {
        wav = fixtureDir(stem) / "bad_smpl.wav";
        writeBadSmplWav(wav, sh);

        auto &part = *eng->getPatch()->getPart(0);
        part.addGroup();
        group = part.getGroup(0).get();
    }

    scxt::engine::Zone *addZone(int32_t sir)
    {
        auto z = std::make_unique<scxt::engine::Zone>();
        z->initialize();
        group->addZone(z);
        auto *zone = group->getZone(group->getZones().size() - 1).get();

        auto bypass = eng->getMessageController()->threadingChecker.bypassChecksInScope();
        auto sid = eng->getSampleManager()->loadSampleByPath(wav);
        REQUIRE(sid.has_value());
        zone->variantData.variants[0].sampleID = *sid;
        zone->variantData.variants[0].active = true;
        REQUIRE(zone->attachToSample(*eng->getSampleManager(), 0, sir));

        // MAPPING read no key range from the file, so give the zone the keyboard
        zone->mapping.keyboardRange = {0, 127};
        zone->mapping.velocityRange = {0, 127};
        zone->mapping.rootKey = 60;
        return zone;
    }

    // longer than the sample, so a loop end past the data would be reached
    void playAndCheckBounds(scxt::engine::Zone *zone)
    {
        auto len = (int32_t)frames;
        eng->processNoteOnEvent(0, 0, 60, -1, 1.f, 0.f);
        bool sawVoice{false};
        for (int blk = 0; blk < (int)(3 * frames / scxt::blockSize); ++blk)
        {
            eng->processAudio();
            for (int k = 0; k < (int)scxt::maxVoices; ++k)
            {
                auto *v = zone->voiceWeakPointers[k];
                if (!v || !v->isVoiceAssigned)
                    continue;
                sawVoice = true;
                REQUIRE(v->GD[0].loopUpperBound <= len);
                REQUIRE(v->GD[0].playbackUpperBound <= len);
                REQUIRE(v->GD[0].samplePos >= 0);
                REQUIRE(v->GD[0].samplePos <= len);
            }
        }
        REQUIRE(sawVoice);
    }
};
} // namespace

TEST_CASE("A smpl loop end past the audio is clamped at load", "[sample][sanitize]")
{
    auto wav = fixtureDir("load") / "bad_smpl.wav";

    SECTION("A loop end in bytes is pulled back to the last frame")
    {
        writeBadSmplWav(wav);
        scxt::sample::Sample s;
        REQUIRE(s.load(wav));
        REQUIRE(s.getSampleLength() == frames);
        REQUIRE(s.meta.loop_present);
        REQUIRE(s.meta.loop_start == 0);
        REQUIRE(s.meta.loop_end == frames);

        // the misfit cbSamplerData is ignored rather than read as tuning
        REQUIRE(s.meta.key_root == 60);
        REQUIRE(s.meta.detune == 0.f);
    }

    SECTION("A loop end of 0xFFFFFFFF does not wrap to an empty loop")
    {
        writeBadSmplWav(wav, {.loopEnd = 0xFFFFFFFF});
        scxt::sample::Sample s;
        REQUIRE(s.load(wav));
        REQUIRE(s.meta.loop_present);
        REQUIRE(s.meta.loop_end == frames);
    }

    SECTION("A loop starting past the audio is dropped")
    {
        writeBadSmplWav(wav, {.loopStart = frames * 2, .loopEnd = frames * 3});
        scxt::sample::Sample s;
        REQUIRE(s.load(wav));
        REQUIRE(!s.meta.loop_present);
    }

    SECTION("A loop count with no loop record loads without a loop")
    {
        writeBadSmplWav(wav, {.writeLoopRecord = false});
        scxt::sample::Sample s;
        REQUIRE(s.load(wav));
        REQUIRE(!s.meta.loop_present);
    }
}

TEST_CASE("A voice on a bad smpl loop stays inside the sample", "[sample][sanitize]")
{
    SECTION("The loop from the file")
    {
        SanitizeFixture f("voice-file");
        auto *zone = f.addZone(scxt::engine::Zone::ALL);
        REQUIRE(zone->variantData.variants[0].loopActive);
        f.playAndCheckBounds(zone);
    }

    SECTION("Markers stored past the sample, as an old patch has them")
    {
        SanitizeFixture f("voice-patch");
        auto *zone = f.addZone(scxt::engine::Zone::ALL);
        auto &v = zone->variantData.variants[0];
        v.endSample = frames * 8;
        v.endLoop = frames * 8;
        f.playAndCheckBounds(zone);
    }

    SECTION("A loop with its markers the wrong way round")
    {
        SanitizeFixture f("voice-inverted");
        auto *zone = f.addZone(scxt::engine::Zone::ALL);
        auto &v = zone->variantData.variants[0];
        v.startLoop = frames - 100;
        v.endLoop = 100;

        f.eng->processNoteOnEvent(0, 0, 60, -1, 1.f, 0.f);
        f.eng->processAudio();
        bool sawVoice{false};
        for (int k = 0; k < (int)scxt::maxVoices; ++k)
        {
            auto *vc = zone->voiceWeakPointers[k];
            if (vc && vc->isVoiceAssigned)
            {
                sawVoice = true;
                REQUIRE(vc->GD[0].loopUpperBound >= vc->GD[0].loopLowerBound);
            }
        }
        REQUIRE(sawVoice);
    }
}

TEST_CASE("Patch markers past the end of their sample are clamped", "[sample][sanitize]")
{
    SanitizeFixture f("unstream");
    auto *zone = f.addZone(scxt::engine::Zone::ENDPOINTS);
    auto &v = zone->variantData.variants[0];
    v.endSample = frames * 8;
    v.startLoop = 10;
    v.endLoop = frames * 8;

    zone->clampVariantToSample(0);
    REQUIRE(v.endSample == frames);
    REQUIRE(v.startLoop == 10);
    REQUIRE(v.endLoop == frames);
}
