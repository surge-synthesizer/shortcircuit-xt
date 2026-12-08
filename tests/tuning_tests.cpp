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

#include <cmath>
#include <string>
#include <vector>

#include "engine/engine.h"
#include "tuning/midikey_retuner.h"
#include "tuning/scl_kbm.h"
#include "json/engine_traits.h"
#include "json/stream.h"
#include "messaging/client/enginestatus_messages.h"

#include "Tunings.h"

#include "console_harness.h"
#include "test_utils.h"

/*
 * SCL/KBM tuning. The retuner contract is "semitones to offset a 12-TET key by", so
 * every expectation here is expressed that way rather than in Hz.
 */

using RetuneTable = scxt::tuning::MidikeyRetuner::RetuneTable;

static float offsetAt(const RetuneTable &t, int midiNote)
{
    return t.semitones[midiNote + RetuneTable::midiOffset];
}

TEST_CASE("SCL/KBM - twelve tone equal temperament is a no-op", "[tuning]")
{
    RetuneTable table;
    std::string err;
    REQUIRE(scxt::tuning::buildRetuneTable(scxt::tuning::twelveTETSclText(), "", table, err));
    REQUIRE(err.empty());

    for (int k = 0; k < 128; ++k)
        REQUIRE(offsetAt(table, k) == Approx(0.f).margin(1e-4));

    REQUIRE(table.repetitionInterval == 12);
}

TEST_CASE("SCL/KBM - 19 EDO steps are 12/19 of a semitone", "[tuning]")
{
    RetuneTable table;
    std::string err;
    REQUIRE(scxt::tuning::buildRetuneTable(Tunings::evenDivisionOfSpanByM(2, 19).rawText, "", table,
                                           err));

    // The default mapping pins the scale to midi 60, so 60 is untouched
    REQUIRE(offsetAt(table, 60) == Approx(0.f).margin(1e-4));

    // and each key above it moves by one 19-EDO step rather than one semitone
    for (int i = 1; i < 12; ++i)
        REQUIRE(offsetAt(table, 60 + i) == Approx(i * 12.0 / 19.0 - i).margin(1e-4));

    REQUIRE(table.repetitionInterval == 19);
}

TEST_CASE("SCL/KBM - a KBM reference frequency shifts the whole keyboard", "[tuning]")
{
    RetuneTable table;
    std::string err;
    REQUIRE(scxt::tuning::buildRetuneTable(scxt::tuning::twelveTETSclText(),
                                           Tunings::tuneA69To(432.0).rawText, table, err));

    auto expected = 12.0 * std::log2(432.0 / 440.0);
    for (auto k : {24, 60, 69, 100})
        REQUIRE(offsetAt(table, k) == Approx(expected).margin(1e-4));

    // A KBM map size of zero is a linear mapping, so the keyboard still repeats on the scale
    REQUIRE(table.repetitionInterval == 12);
}

TEST_CASE("SCL/KBM - an explicit KBM size sets the repetition interval", "[tuning]")
{
    // Seven keys per repeat over a seven note scale, with one key deliberately unmapped.
    // Note the KBM grammar rejects trailing comments on value lines and spells an
    // unmapped key 'x'.
    std::string kbm = R"KBM(! Seven key mapping with a gap
7
0
127
60
60
261.6255653
7
0
1
2
x
3
4
5
)KBM";

    RetuneTable table;
    std::string err;
    REQUIRE(scxt::tuning::buildRetuneTable(Tunings::evenDivisionOfSpanByM(2, 7).rawText, kbm, table,
                                           err));

    REQUIRE(table.repetitionInterval == 7);

    // withSkippedNotesInterpolated means the unmapped key must still hold a sane
    // value; without it the retuner would smear nonsense across its neighbours.
    for (int k = 0; k < 128; ++k)
    {
        auto o = offsetAt(table, k);
        REQUIRE(std::isfinite(o));
        REQUIRE(std::fabs(o) < 128.f);
    }
}

TEST_CASE("SCL/KBM - a bad scale reports and changes nothing", "[tuning]")
{
    RetuneTable table;
    std::string err;
    REQUIRE(scxt::tuning::buildRetuneTable(Tunings::evenDivisionOfSpanByM(2, 6).rawText, "", table,
                                           err));
    auto before = table;

    REQUIRE(!scxt::tuning::buildRetuneTable("this is definitely not a scale", "", table, err));
    REQUIRE(!err.empty());
    REQUIRE(table.semitones == before.semitones);
    REQUIRE(table.repetitionInterval == before.repetitionInterval);

    // An empty scale is an error too, not a silent 12-TET
    err.clear();
    REQUIRE(!scxt::tuning::buildRetuneTable("", "", table, err));
    REQUIRE(!err.empty());
}

TEST_CASE("SCL/KBM - the retuner clamps out of range keys", "[tuning]")
{
    RetuneTable table;
    std::string err;
    REQUIRE(scxt::tuning::buildRetuneTable(Tunings::evenDivisionOfSpanByM(2, 6).rawText, "", table,
                                           err));

    scxt::tuning::MidikeyRetuner retuner;
    retuner.setSCLKBMTable(table);
    retuner.setTuningMode(scxt::tuning::MidikeyRetuner::SCL_KBM);

    // retuningForRemappedKeyWithInterpolation reaches for ik+1 with pitch bend applied,
    // so the table has to answer well outside 0..127
    for (auto k : {-4000, -300, -1, 0, 127, 128, 400, 4000})
        REQUIRE(std::isfinite(retuner.offsetKeyBy(0, k)));

    REQUIRE(retuner.getRepetitionInterval() == 6);
}

TEST_CASE("SCL/KBM - with no table loaded the retuner is transparent", "[tuning]")
{
    scxt::tuning::MidikeyRetuner retuner;
    retuner.setTuningMode(scxt::tuning::MidikeyRetuner::SCL_KBM);

    REQUIRE(!retuner.hasSCLKBM());
    REQUIRE(retuner.offsetKeyBy(0, 60) == Approx(0.f));
    REQUIRE(retuner.getRepetitionInterval() == 12);
}

TEST_CASE("SCL/KBM - a stretched scale remaps the key used for zone lookup", "[tuning]")
{
    // 6-EDO: every scale step is two semitones, so the sixth key above middle C
    // lands a full octave up.
    RetuneTable table;
    std::string err;
    REQUIRE(scxt::tuning::buildRetuneTable(Tunings::evenDivisionOfSpanByM(2, 6).rawText, "", table,
                                           err));

    scxt::tuning::MidikeyRetuner retuner;
    retuner.setSCLKBMTable(table);
    retuner.setTuningMode(scxt::tuning::MidikeyRetuner::SCL_KBM);

    REQUIRE(retuner.remapKeyTo(0, 60) == 60);
    REQUIRE(retuner.remapKeyTo(0, 61) == 62);
    REQUIRE(retuner.remapKeyTo(0, 66) == 72);

    // Clearing drops us straight back to an identity map
    retuner.clearSCLKBM();
    REQUIRE(retuner.remapKeyTo(0, 66) == 66);
}

TEST_CASE("SCL/KBM - the mode demotes to 12-TET with no scale behind it", "[tuning]")
{
    std::unique_ptr<scxt::engine::Engine> eng(makeEngine());

    eng->runtimeConfig.tuningMode = scxt::engine::Engine::TuningMode::SCL_KBM;
    eng->resetTuningFromRuntimeConfig();

    REQUIRE(eng->runtimeConfig.tuningMode == scxt::engine::Engine::TuningMode::TWELVE_TET);
    REQUIRE(eng->midikeyRetuner.tuningMode == scxt::tuning::MidikeyRetuner::TWELVE_TET);
}

TEST_CASE("MTS-ESP presence reaches the shared UI state", "[tuning]")
{
    /*
     * The tuning menu says whether there is a source to talk to, and it reads that from
     * the shared state rather than from a message, so the poll has to be what fills it in.
     * There is no MTS master in a test run, so both answers are no - what is pinned here is
     * that they are the same answer and that the poll is the thing that writes it.
     */
    std::unique_ptr<scxt::engine::Engine> eng(makeEngine());
    auto bg = eng->getMessageController()->threadingChecker.bypassChecksInScope();

    eng->sharedUIMemoryState.mtsSourceAvailable = true;
    eng->pollMTSStatus();
    REQUIRE(eng->sharedUIMemoryState.mtsSourceAvailable == eng->midikeyRetuner.hasMTSSource());
}

TEST_CASE("SCL/KBM - a loaded scale keeps the mode", "[tuning]")
{
    std::unique_ptr<scxt::engine::Engine> eng(makeEngine());
    auto bg = eng->getMessageController()->threadingChecker.bypassChecksInScope();

    eng->dawExtraState.sclContents = Tunings::evenDivisionOfSpanByM(2, 6).rawText;
    std::string err;
    REQUIRE(eng->applySclKbmFromDawExtraState(err));

    eng->runtimeConfig.tuningMode = scxt::engine::Engine::TuningMode::SCL_KBM;
    eng->resetTuningFromRuntimeConfig();

    REQUIRE(eng->runtimeConfig.tuningMode == scxt::engine::Engine::TuningMode::SCL_KBM);
    REQUIRE(eng->midikeyRetuner.remapKeyTo(0, 66) == 72);

    // Clearing the scale text takes the mode with it
    eng->dawExtraState.sclContents = "";
    REQUIRE(eng->applySclKbmFromDawExtraState(err));
    eng->resetTuningFromRuntimeConfig();
    REQUIRE(eng->runtimeConfig.tuningMode == scxt::engine::Engine::TuningMode::TWELVE_TET);
}

TEST_CASE("SCL/KBM - the scale round-trips through daw extra state", "[tuning]")
{
    auto scl = Tunings::evenDivisionOfSpanByM(2, 6).rawText;
    auto kbm = Tunings::tuneA69To(432.0).rawText;

    std::string saved;
    {
        std::unique_ptr<scxt::engine::Engine> eng(makeEngine());
        auto bg = eng->getMessageController()->threadingChecker.bypassChecksInScope();

        eng->dawExtraState.sclContents = scl;
        eng->dawExtraState.kbmContents = kbm;
        std::string err;
        REQUIRE(eng->applySclKbmFromDawExtraState(err));
        eng->runtimeConfig.tuningMode = scxt::engine::Engine::TuningMode::SCL_KBM;
        eng->resetTuningFromRuntimeConfig();

        auto sg = scxt::engine::Engine::StreamGuard(scxt::engine::Engine::FOR_DAW);
        saved = scxt::json::streamEngineState(*eng);
    }

    std::unique_ptr<scxt::engine::Engine> reloaded(makeEngine());
    {
        auto bg = reloaded->getMessageController()->threadingChecker.bypassChecksInScope();
        scxt::json::unstreamEngineState(*reloaded, saved);
    }

    REQUIRE(reloaded->dawExtraState.sclContents == scl);
    REQUIRE(reloaded->dawExtraState.kbmContents == kbm);
    REQUIRE(reloaded->runtimeConfig.tuningMode == scxt::engine::Engine::TuningMode::SCL_KBM);
    REQUIRE(reloaded->midikeyRetuner.hasSCLKBM());

    // and it retunes identically to a table built straight from the same text
    RetuneTable expected;
    std::string err;
    REQUIRE(scxt::tuning::buildRetuneTable(scl, kbm, expected, err));
    for (int k = 0; k < 128; ++k)
        REQUIRE(reloaded->midikeyRetuner.offsetKeyBy(0, k) == Approx(offsetAt(expected, k)));
}

TEST_CASE("SCL/KBM - a multi without the scale falls back rather than sounding untuned", "[tuning]")
{
    // The mode streams with a multi but the scale does not, so a multi saved in
    // SCL/KBM has to land on 12-TET rather than in a mode with nothing behind it.
    std::string saved;
    {
        std::unique_ptr<scxt::engine::Engine> eng(makeEngine());
        auto bg = eng->getMessageController()->threadingChecker.bypassChecksInScope();

        eng->dawExtraState.sclContents = Tunings::evenDivisionOfSpanByM(2, 6).rawText;
        std::string err;
        REQUIRE(eng->applySclKbmFromDawExtraState(err));
        eng->runtimeConfig.tuningMode = scxt::engine::Engine::TuningMode::SCL_KBM;
        eng->resetTuningFromRuntimeConfig();

        auto sg = scxt::engine::Engine::StreamGuard(scxt::engine::Engine::FOR_MULTI);
        saved = scxt::json::streamEngineState(*eng);
    }

    std::unique_ptr<scxt::engine::Engine> reloaded(makeEngine());
    {
        auto bg = reloaded->getMessageController()->threadingChecker.bypassChecksInScope();
        scxt::json::unstreamEngineState(*reloaded, saved);
    }

    REQUIRE(reloaded->dawExtraState.sclContents.empty());
    REQUIRE(!reloaded->midikeyRetuner.hasSCLKBM());
    REQUIRE(reloaded->runtimeConfig.tuningMode == scxt::engine::Engine::TuningMode::TWELVE_TET);
}

TEST_CASE("SCL/KBM - SetSclKbm applies through the real message pipe", "[tuning]")
{
    // The engine-level tests poke the retuner directly; this one goes over the wire so
    // the payload serialization and the audio-thread handoff are covered too.
    scxt::clients::console_ui::ConsoleHarness th;
    REQUIRE(th.start());
    REQUIRE(th.engine);

    auto scl = Tunings::evenDivisionOfSpanByM(2, 6).rawText;
    th.sendToSerialization(scxt::messaging::client::SetSclKbm({scl, ""}));
    th.sync();

    REQUIRE(th.engine->dawExtraState.sclContents == scl);
    REQUIRE(th.engine->midikeyRetuner.hasSCLKBM());
    REQUIRE(th.engine->runtimeConfig.tuningMode == scxt::engine::Engine::TuningMode::SCL_KBM);
    REQUIRE(th.engine->midikeyRetuner.remapKeyTo(0, 66) == 72);

    // A scale which does not parse leaves the live tuning exactly as it was
    th.sendToSerialization(scxt::messaging::client::SetSclKbm({"not a scale at all", ""}));
    th.sync();

    REQUIRE(th.engine->dawExtraState.sclContents == scl);
    REQUIRE(th.engine->runtimeConfig.tuningMode == scxt::engine::Engine::TuningMode::SCL_KBM);
    REQUIRE(th.engine->midikeyRetuner.remapKeyTo(0, 66) == 72);

    // and clearing it takes the mode back to 12-TET
    th.sendToSerialization(scxt::messaging::client::SetSclKbm({"", ""}));
    th.sync();

    REQUIRE(th.engine->dawExtraState.sclContents.empty());
    REQUIRE(!th.engine->midikeyRetuner.hasSCLKBM());
    REQUIRE(th.engine->runtimeConfig.tuningMode == scxt::engine::Engine::TuningMode::TWELVE_TET);
    REQUIRE(th.engine->midikeyRetuner.remapKeyTo(0, 66) == 66);
}

TEST_CASE("Tuning awareness - pitch bend and MPE glides toggle independently", "[tuning]")
{
    scxt::clients::console_ui::ConsoleHarness th;
    REQUIRE(th.start());
    REQUIRE(th.engine);

    auto &rc = th.engine->runtimeConfig;
    REQUIRE(rc.tuningAwarePitchBends);
    REQUIRE(rc.tuningAwareMPEGlides);

    th.sendToSerialization(scxt::messaging::client::SetPitchBendTuningAwareness(false));
    th.sync();
    REQUIRE(!rc.tuningAwarePitchBends);
    REQUIRE(rc.tuningAwareMPEGlides);

    th.sendToSerialization(scxt::messaging::client::SetMpeTuningAwareness(false));
    th.sync();
    REQUIRE(!rc.tuningAwarePitchBends);
    REQUIRE(!rc.tuningAwareMPEGlides);

    th.sendToSerialization(scxt::messaging::client::SetPitchBendTuningAwareness(true));
    th.sync();
    REQUIRE(rc.tuningAwarePitchBends);
    REQUIRE(!rc.tuningAwareMPEGlides);
}

TEST_CASE("SCL/KBM - a mapping with no scale means 12-TET, not no tuning", "[tuning]")
{
    // "Put A4 at 432" needs a KBM but no custom scale, so the scale gets filled in
    scxt::clients::console_ui::ConsoleHarness th;
    REQUIRE(th.start());
    REQUIRE(th.engine);

    th.sendToSerialization(
        scxt::messaging::client::SetSclKbm({"", Tunings::tuneA69To(432.0).rawText}));
    th.sync();

    REQUIRE(th.engine->dawExtraState.sclContents == scxt::tuning::twelveTETSclText());
    REQUIRE(th.engine->midikeyRetuner.hasSCLKBM());
    REQUIRE(th.engine->runtimeConfig.tuningMode == scxt::engine::Engine::TuningMode::SCL_KBM);

    auto expected = 12.0 * std::log2(432.0 / 440.0);
    REQUIRE(th.engine->midikeyRetuner.offsetKeyBy(0, 69) == Approx(expected).margin(1e-4));
}

TEST_CASE("SCL/KBM - the editor's seed mapping never moves the pitch", "[tuning]")
{
    /*
     * The editor fills an empty KBM box so there is something to edit. Applying an
     * untouched seed must be inaudible against ANY scale, or opening the editor and
     * pressing Apply becomes destructive. A 69-at-440 seed would fail this for
     * anything but 12-TET.
     */
    auto seed = scxt::tuning::defaultKbmText();

    for (const auto &scl :
         {scxt::tuning::twelveTETSclText(), Tunings::evenDivisionOfSpanByM(2, 19).rawText,
          Tunings::evenDivisionOfSpanByM(3, 13).rawText})
    {
        RetuneTable seeded, bare;
        std::string err;
        REQUIRE(scxt::tuning::buildRetuneTable(scl, seed, seeded, err));
        REQUIRE(scxt::tuning::buildRetuneTable(scl, "", bare, err));
        for (int k = 0; k < 128; ++k)
            REQUIRE(offsetAt(seeded, k) == Approx(offsetAt(bare, k)).margin(1e-4));
    }
}

TEST_CASE("SCL/KBM - resetting to no scale clears the mapping too", "[tuning]")
{
    // "Reset to No SCL/KBM" has to leave the engine as if the session never had one
    scxt::clients::console_ui::ConsoleHarness th;
    REQUIRE(th.start());
    REQUIRE(th.engine);

    th.sendToSerialization(scxt::messaging::client::SetSclKbm(
        {Tunings::evenDivisionOfSpanByM(2, 6).rawText, Tunings::tuneA69To(432.0).rawText}));
    th.sync();
    REQUIRE(!th.engine->dawExtraState.sclContents.empty());
    REQUIRE(!th.engine->dawExtraState.kbmContents.empty());

    th.sendToSerialization(scxt::messaging::client::SetSclKbm({"", ""}));
    th.sync();

    REQUIRE(th.engine->dawExtraState.sclContents.empty());
    REQUIRE(th.engine->dawExtraState.kbmContents.empty());
    REQUIRE(!th.engine->midikeyRetuner.hasSCLKBM());
    REQUIRE(th.engine->runtimeConfig.tuningMode == scxt::engine::Engine::TuningMode::TWELVE_TET);
    REQUIRE(th.engine->midikeyRetuner.offsetKeyBy(0, 60) == Approx(0.f));
}

TEST_CASE("SCL/KBM - the tuning mode round-trips as a string", "[tuning]")
{
    auto s = scxt::engine::Engine::toStringTuningMode(scxt::engine::Engine::TuningMode::SCL_KBM);
    REQUIRE(s != "err");
    REQUIRE(scxt::engine::Engine::fromStringTuningMode(s) ==
            scxt::engine::Engine::TuningMode::SCL_KBM);
}

namespace
{
/*
 * One part, one group, one blank zone over the whole keyboard, with a scale loaded. Blank
 * zones still make voices, and a voice computes its pitch whether or not a sample is under
 * it, so this is enough to ask what a key sounds at.
 */
struct RetunedGroup
{
    std::unique_ptr<scxt::engine::Engine> eng;
    scxt::engine::Group *group{nullptr};

    RetunedGroup(scxt::engine::Group::PlayMode pm, const std::string &scl,
                 const std::string &kbm = "")
    {
        eng.reset(makeEngine());

        RetuneTable table;
        std::string err;
        REQUIRE(scxt::tuning::buildRetuneTable(scl, kbm, table, err));
        eng->midikeyRetuner.setSCLKBMTable(table);
        eng->midikeyRetuner.setTuningMode(scxt::tuning::MidikeyRetuner::SCL_KBM);
        eng->runtimeConfig.tuningMode = scxt::engine::Engine::TuningMode::SCL_KBM;

        auto &part = *eng->getPatch()->getPart(0);
        part.addGroup();
        group = part.getGroup(0).get();
        addBlankZoneToGroup(part, 0, 0, 127);
        group->outputInfo.playMode = pm;
        group->outputInfo.notePriority = scxt::engine::Group::NotePriority::LATEST;
        group->resetPolyAndPlaymode(*eng);
    }

    void resolveZonesByKey()
    {
        eng->runtimeConfig.tuningZoneResolution =
            scxt::engine::Engine::TuningZoneResolution::RESOLVE_KEY;
        eng->resetTuningFromRuntimeConfig();
    }

    void noteOn(int key) { eng->processNoteOnEvent(0, 0, key, -1, 1.f, 0.f); }
    void noteOff(int key) { eng->processNoteOffEvent(0, 0, key, -1, 0.f); }

    // The newest voice - a released voice is still assigned while it rings, so "the one
    // this note made" is the most recently created rather than the first one found.
    scxt::voice::Voice *soleVoice() const
    {
        scxt::voice::Voice *res{nullptr};
        for (const auto &z : group->getZones())
            for (int i = 0; i < (int)scxt::maxVoices; ++i)
            {
                auto *v = z->voiceWeakPointers[i];
                if (v && v->isVoiceAssigned && (!res || v->voiceCreationId > res->voiceCreationId))
                    res = v;
            }
        return res;
    }

    // What the engine will actually sound for this key, in 12-TET semitones
    float pitchFor(int key)
    {
        noteOn(key);
        auto *v = soleVoice();
        REQUIRE(v != nullptr);
        return v->pitchFloat;
    }
};
} // namespace

/*
 * A legato move gets only the raw key, so it has to run the tuning's remap itself. It used
 * to carry the remap of whatever key the phrase opened on forward instead, which sounds a
 * different degree of the scale on every note after the first. 12-TET hides this (nothing
 * is remapped) and so does any scale gentler than half a semitone (remapKeyTo rounds it
 * away), which is why it took a very stretched scale to surface. GH #2715.
 *
 * 6-EDO is the smallest scale that shows it: every step is two semitones, so key k sounds
 * at 2k - 60 and remapKeyTo moves whole keys.
 */
static std::string stretchedScale() { return Tunings::evenDivisionOfSpanByM(2, 6).rawText; }
static float sixEdoPitch(int key) { return 2.f * key - 60.f; }

TEST_CASE("SCL/KBM - a legato phrase sounds the pitches the same notes sound poly",
          "[tuning][legato]")
{
    // Opens on 61, which the scale moves a whole key, so the voice carries a nonzero remap
    // into every move that follows.
    const std::vector<int> phrase{61, 66, 63, 70, 58};

    RetunedGroup poly{scxt::engine::Group::PlayMode::POLY, stretchedScale()};
    RetunedGroup legato{scxt::engine::Group::PlayMode::LEGATO, stretchedScale()};

    for (auto k : phrase)
    {
        auto polyPitch = poly.pitchFor(k);
        poly.noteOff(k);

        REQUIRE(polyPitch == Approx(sixEdoPitch(k)).margin(1e-3));
        CHECK(legato.pitchFor(k) == Approx(polyPitch).margin(1e-3));
    }
}

TEST_CASE("SCL/KBM - a legato move keeps the voice and still retunes it", "[tuning][legato]")
{
    RetunedGroup legato{scxt::engine::Group::PlayMode::LEGATO, stretchedScale()};

    REQUIRE(legato.pitchFor(61) == Approx(sixEdoPitch(61)).margin(1e-3));
    auto id = legato.soleVoice()->voiceCreationId;

    // Slurred under a held key - the moveVoice path
    CHECK(legato.pitchFor(66) == Approx(sixEdoPitch(66)).margin(1e-3));
    REQUIRE(legato.soleVoice()->voiceCreationId == id);

    // and with the keys up, into the release tail - moveAndRetriggerVoice, same voice again
    legato.noteOff(66);
    legato.noteOff(61);
    CHECK(legato.pitchFor(63) == Approx(sixEdoPitch(63)).margin(1e-3));
    REQUIRE(legato.soleVoice()->voiceCreationId == id);
}

TEST_CASE("SCL/KBM - a part transpose survives a legato move", "[tuning][legato]")
{
    // The transpose is applied to the key before the scale sees it, so it has to be put
    // back on both of the voice's keys - exactly as a note-on does.
    constexpr int transpose{5};

    RetunedGroup poly{scxt::engine::Group::PlayMode::POLY, stretchedScale()};
    poly.eng->getPatch()->getPart(0)->configuration.transpose = transpose;
    auto polyPitch = poly.pitchFor(66);
    REQUIRE(polyPitch == Approx(sixEdoPitch(66 + transpose)).margin(1e-3));

    RetunedGroup legato{scxt::engine::Group::PlayMode::LEGATO, stretchedScale()};
    legato.eng->getPatch()->getPart(0)->configuration.transpose = transpose;

    legato.pitchFor(61);
    legato.pitchFor(66);

    auto *v = legato.soleVoice();
    REQUIRE(v != nullptr);
    CHECK((int)v->originalMidiKey == 66 + transpose);
    CHECK(v->pitchFloat == Approx(polyPitch).margin(1e-3));
}

// GH #1971
TEST_CASE("Skip tuning for part - the part sounds 12-TET under a scale", "[tuning]")
{
    RetunedGroup tuned{scxt::engine::Group::PlayMode::POLY, stretchedScale()};
    RetunedGroup skipped{scxt::engine::Group::PlayMode::POLY, stretchedScale()};
    skipped.eng->getPatch()->getPart(0)->configuration.force12TET = true;

    for (auto k : {58, 61, 66, 70})
    {
        REQUIRE(tuned.pitchFor(k) == Approx(sixEdoPitch(k)).margin(1e-3));
        tuned.noteOff(k);

        skipped.noteOn(k);
        auto *v = skipped.soleVoice();
        REQUIRE(v != nullptr);
        CHECK((int)v->key == k);
        CHECK(v->pitchFloat == Approx(k).margin(1e-3));
        skipped.noteOff(k);
    }
}

TEST_CASE("Skip tuning for part - a legato move stays 12-TET", "[tuning][legato]")
{
    RetunedGroup legato{scxt::engine::Group::PlayMode::LEGATO, stretchedScale()};
    legato.eng->getPatch()->getPart(0)->configuration.force12TET = true;

    REQUIRE(legato.pitchFor(61) == Approx(61).margin(1e-3));
    CHECK(legato.pitchFor(66) == Approx(66).margin(1e-3));
}

TEST_CASE("Skip tuning for part - other parts keep the engine tuning", "[tuning]")
{
    RetunedGroup tuned{scxt::engine::Group::PlayMode::POLY, stretchedScale()};
    tuned.eng->getPatch()->getPart(1)->configuration.force12TET = true;

    REQUIRE(tuned.pitchFor(66) == Approx(sixEdoPitch(66)).margin(1e-3));
}

TEST_CASE("Skip tuning for part - survives a stream round trip", "[tuning]")
{
    std::unique_ptr<scxt::engine::Engine> eng(makeEngine());
    eng->getPatch()->getPart(2)->configuration.force12TET = true;

    auto saved = scxt::json::streamEngineState(*eng);

    std::unique_ptr<scxt::engine::Engine> reloaded(makeEngine());
    {
        auto bg = reloaded->getMessageController()->threadingChecker.bypassChecksInScope();
        scxt::json::unstreamEngineState(*reloaded, saved);
    }
    REQUIRE(reloaded->getPatch()->getPart(2)->configuration.force12TET);
    REQUIRE(!reloaded->getPatch()->getPart(0)->configuration.force12TET);
}

TEST_CASE("Skip tuning for part - retuner ignores the scale when forced", "[tuning]")
{
    scxt::tuning::MidikeyRetuner retuner;
    RetuneTable table;
    std::string err;
    REQUIRE(scxt::tuning::buildRetuneTable(stretchedScale(), "", table, err));
    retuner.setSCLKBMTable(table);
    retuner.setTuningMode(scxt::tuning::MidikeyRetuner::SCL_KBM);

    REQUIRE(retuner.remapKeyTo(0, 66) == 72);
    REQUIRE(retuner.remapKeyTo(0, 66, true) == 66);
    REQUIRE(retuner.offsetKeyBy(0, 66, true) == Approx(0.f));
    REQUIRE(retuner.getRepetitionInterval() == 6);
    REQUIRE(retuner.getRepetitionInterval(true) == 12);
}

/*
 * GH #468. Under 6-EDO key 66 sounds 72. Resolving by tuned pitch plays the zone on 72
 * barely retuned; resolving by key plays the zone on 66 retuned up a whole six semitones.
 * Either way the same pitch comes out.
 */
namespace
{
struct SplitAt66And72 : RetunedGroup
{
    scxt::engine::Zone *zoneOn66{nullptr}, *zoneOn72{nullptr};

    SplitAt66And72() : RetunedGroup(scxt::engine::Group::PlayMode::POLY, stretchedScale())
    {
        auto &part = *eng->getPatch()->getPart(0);
        group->getZone(0)->mapping.keyboardRange = {66, 66};
        addBlankZoneToGroup(part, 0, 72, 72);
        zoneOn66 = group->getZone(0).get();
        zoneOn72 = group->getZone(1).get();
    }
};
} // namespace

TEST_CASE("Zone resolution - by default the tuned pitch picks the zone", "[tuning]")
{
    SplitAt66And72 t;
    REQUIRE(t.eng->runtimeConfig.tuningZoneResolution ==
            scxt::engine::Engine::TuningZoneResolution::RESOLVE_TUNED_PITCH);

    t.noteOn(66);
    auto *v = t.soleVoice();
    REQUIRE(v != nullptr);
    CHECK(v->zone == t.zoneOn72);
    CHECK((int)v->key == 72);
    CHECK(v->pitchFloat == Approx(sixEdoPitch(66)).margin(1e-3));
}

TEST_CASE("Zone resolution - by key the played key picks the zone", "[tuning]")
{
    SplitAt66And72 t;
    t.resolveZonesByKey();

    t.noteOn(66);
    auto *v = t.soleVoice();
    REQUIRE(v != nullptr);
    CHECK(v->zone == t.zoneOn66);
    CHECK((int)v->key == 66);
    CHECK(v->pitchFloat == Approx(sixEdoPitch(66)).margin(1e-3));

    // 72 is now its own key, sounding 84, and the zone on 72 is the one that plays it
    t.noteOff(66);
    t.noteOn(72);
    v = t.soleVoice();
    REQUIRE(v != nullptr);
    CHECK(v->zone == t.zoneOn72);
    CHECK(v->pitchFloat == Approx(sixEdoPitch(72)).margin(1e-3));
}

TEST_CASE("Zone resolution - by key sounds the same pitches as by tuned pitch", "[tuning]")
{
    RetunedGroup byPitch{scxt::engine::Group::PlayMode::POLY, stretchedScale()};
    RetunedGroup byKey{scxt::engine::Group::PlayMode::POLY, stretchedScale()};
    byKey.resolveZonesByKey();

    for (auto k : {48, 58, 61, 66, 70, 75})
    {
        INFO("key " << k);
        CHECK(byPitch.pitchFor(k) == Approx(sixEdoPitch(k)).margin(1e-3));
        byPitch.noteOff(k);

        CHECK(byKey.pitchFor(k) == Approx(sixEdoPitch(k)).margin(1e-3));
        CHECK((int)byKey.soleVoice()->key == k);
        byKey.noteOff(k);
    }
}

TEST_CASE("Zone resolution - a 12-TET part ignores it", "[tuning]")
{
    RetunedGroup t{scxt::engine::Group::PlayMode::POLY, stretchedScale()};
    t.eng->getPatch()->getPart(0)->configuration.force12TET = true;
    t.resolveZonesByKey();

    CHECK(t.pitchFor(66) == Approx(66).margin(1e-3));
    CHECK((int)t.soleVoice()->key == 66);
}

TEST_CASE("Zone resolution - a legato move stays on the played key", "[tuning][legato]")
{
    RetunedGroup legato{scxt::engine::Group::PlayMode::LEGATO, stretchedScale()};
    legato.resolveZonesByKey();

    const std::vector<int> phrase{61, 66, 63, 70, 58};
    for (auto k : phrase)
    {
        INFO("key " << k);
        CHECK(legato.pitchFor(k) == Approx(sixEdoPitch(k)).margin(1e-3));
        CHECK((int)legato.soleVoice()->key == k);
    }
}

TEST_CASE("Zone resolution - a legato glide starts from the tuned pitch", "[tuning][legato]")
{
    // by key the move from 61 to 66 is five keys but ten semitones; the glide must span ten
    for (auto byKey : {false, true})
    {
        INFO("byKey " << byKey);
        RetunedGroup legato{scxt::engine::Group::PlayMode::LEGATO, stretchedScale()};
        if (byKey)
            legato.resolveZonesByKey();
        legato.group->outputInfo.glideTime = 0.3f;
        legato.eng->processAudio();

        legato.noteOn(61);
        auto *v = legato.soleVoice();
        REQUIRE(v != nullptr);
        REQUIRE(v->pitchFloat == Approx(sixEdoPitch(61)).margin(1e-3));

        legato.noteOn(66);
        REQUIRE(legato.soleVoice() == v);
        REQUIRE(v->inGlide);
        CHECK(v->glideSemitones == Approx(sixEdoPitch(61) - sixEdoPitch(66)).margin(1e-3));
    }
}

TEST_CASE("Zone resolution - applies through the real message pipe", "[tuning]")
{
    using TZ = scxt::engine::Engine::TuningZoneResolution;
    scxt::clients::console_ui::ConsoleHarness th;
    REQUIRE(th.start());
    REQUIRE(th.engine);

    th.sendToSerialization(scxt::messaging::client::SetSclKbm({stretchedScale(), ""}));
    th.sync();
    REQUIRE(th.engine->midikeyRetuner.remapKeyTo(0, 66) == 72);

    th.sendToSerialization(scxt::messaging::client::SetTuningMode(
        {scxt::engine::Engine::TuningMode::SCL_KBM, TZ::RESOLVE_KEY}));
    th.sync();
    REQUIRE(th.engine->runtimeConfig.tuningZoneResolution == TZ::RESOLVE_KEY);
    REQUIRE(th.engine->midikeyRetuner.remapKeyTo(0, 66) == 66);
    REQUIRE(th.engine->midikeyRetuner.offsetKeyBy(0, 66) == Approx(6.f).margin(1e-4));

    th.sendToSerialization(scxt::messaging::client::SetTuningMode(
        {scxt::engine::Engine::TuningMode::SCL_KBM, TZ::RESOLVE_TUNED_PITCH}));
    th.sync();
    REQUIRE(th.engine->midikeyRetuner.remapKeyTo(0, 66) == 72);
}

TEST_CASE("Zone resolution - survives a DAW state round trip", "[tuning]")
{
    using TZ = scxt::engine::Engine::TuningZoneResolution;
    std::string saved;
    {
        std::unique_ptr<scxt::engine::Engine> eng(makeEngine());
        auto bg = eng->getMessageController()->threadingChecker.bypassChecksInScope();

        eng->dawExtraState.sclContents = stretchedScale();
        std::string err;
        REQUIRE(eng->applySclKbmFromDawExtraState(err));
        eng->runtimeConfig.tuningMode = scxt::engine::Engine::TuningMode::SCL_KBM;
        eng->runtimeConfig.tuningZoneResolution = TZ::RESOLVE_KEY;
        eng->resetTuningFromRuntimeConfig();

        auto sg = scxt::engine::Engine::StreamGuard(scxt::engine::Engine::FOR_DAW);
        saved = scxt::json::streamEngineState(*eng);
    }

    std::unique_ptr<scxt::engine::Engine> reloaded(makeEngine());
    {
        auto bg = reloaded->getMessageController()->threadingChecker.bypassChecksInScope();
        scxt::json::unstreamEngineState(*reloaded, saved);
    }

    REQUIRE(reloaded->runtimeConfig.tuningZoneResolution == TZ::RESOLVE_KEY);
    REQUIRE(reloaded->midikeyRetuner.remapKeyTo(0, 66) == 66);
    REQUIRE(reloaded->midikeyRetuner.offsetKeyBy(0, 66) == Approx(6.f).margin(1e-4));
}
