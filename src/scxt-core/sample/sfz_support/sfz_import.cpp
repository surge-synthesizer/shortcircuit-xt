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

#include "sfz_import.h"
#include "sample/import_support/import_harness.h"
#include "sample/import_support/import_mapping.h"
#include "sample/import_support/import_envelope.h"
#include "sample/import_support/import_filter.h"
#include "sample/import_support/import_generator.h"
#include "sample/import_support/import_loop.h"
#include "sample/import_support/import_modulation.h"
#include "sample/import_support/import_numeric.h"
#include "sample/import_support/import_variant_fold.h"
#include "selection/selection_manager.h"
#include "sfz_parse.h"
#include "messaging/messaging.h"
#include "engine/engine.h"
#include "configuration.h"
#include <cctype>
#include <cmath>
#include <cstring>
#include <algorithm>
#include <optional>
#include <unordered_map>
#include <sstream>

namespace scxt::sfz_support
{
int parseMidiNote(const std::string &s, int offset)
{
    static constexpr int noteShift[7] = {-3, -1, 0, 2, 4, 5, 7};
    static constexpr int octShift[7] = {1, 1, 0, 0, 0, 0, 0};
    if ((s[0] >= 'a' && s[0] <= 'g') || (s[0] >= 'A' && s[0] <= 'G'))
    {
        auto bn = std::clamp((int)std::tolower(s[0]) - (int)'a', 0, 7);
        int oct = 4;
        auto diff = 0;
        if (s[1] == '#' || s[1] == 'b')
        {
            diff = s[1] == '#' ? 1 : 0;
            oct = std::atol(s.c_str() + 2);
        }
        else
        {
            oct = std::atol(s.c_str() + 1);
        }

        // C4 is 60 so
        auto nsv = noteShift[bn];
        oct += octShift[bn]; // so a4 is actually abve c4
        auto res = nsv + diff + (oct + 1 + offset) * 12;

        return res;
    }
    return std::atol(s.c_str());
}

using opCodeMap_t = std::map<std::string, std::pair<std::string, bool>>;

std::optional<std::string> consumeOpcode(opCodeMap_t &opCodes, const std::string &key)
{
    auto it = opCodes.find(key);
    if (it == opCodes.end())
        return std::nullopt;
    it->second.second = true;
    return it->second.first;
}

void zoneGeometry(std::unique_ptr<engine::Zone> &zn, opCodeMap_t &opCodes, int &loadInfo,
                  const std::function<void(const std::string &, const std::string &)> &onError,
                  int octaveOffset)
{
    auto &mp = zn->mapping;

    if (auto v = consumeOpcode(opCodes, "key"); v.has_value())
    {
        auto pmn = parseMidiNote(*v, octaveOffset);
        mp.rootKey = pmn;
        mp.keyboardRange.keyStart = pmn;
        mp.keyboardRange.keyEnd = pmn;
        loadInfo = loadInfo & ~engine::Zone::MAPPING;
    }

    if (auto v = consumeOpcode(opCodes, "pitch_keycenter"); v.has_value())
    {
        if (*v == "sample")
        {
            loadInfo = (loadInfo & ~engine::Zone::MAPPING) | engine::Zone::ROOTKEY_ONLY;
        }
        else
        {
            mp.rootKey = parseMidiNote(*v, octaveOffset);
            loadInfo = loadInfo & ~engine::Zone::MAPPING;
        }
    }

    // SFZ pitch_keytrack: cents/key, default 100 (full natural keytrack).
    // Maps directly to zone.mapping.tracking (1.0 = perfect keytrack, 0.0 =
    // none), so divide by 100.
    if (auto v = consumeOpcode(opCodes, "pitch_keytrack"); v.has_value())
        mp.tracking = (float)std::atof(v->c_str()) / 100.f;

    // both ends before checking, so key=60 lokey=62 hikey=70 isn't judged against key's hikey
    auto lk = consumeOpcode(opCodes, "lokey");
    auto hk = consumeOpcode(opCodes, "hikey");
    if (lk.has_value())
        mp.keyboardRange.keyStart = parseMidiNote(*lk, octaveOffset);
    if (hk.has_value())
        mp.keyboardRange.keyEnd = parseMidiNote(*hk, octaveOffset);
    if (lk.has_value() || hk.has_value())
    {
        loadInfo = loadInfo & ~engine::Zone::MAPPING;
        if (mp.keyboardRange.keyStart > mp.keyboardRange.keyEnd)
        {
            onError("SFZ Keyrange Error", "SFZ Keyrange Autofix for : lokey > hikey (" +
                                              std::to_string(mp.keyboardRange.keyStart) + " > " +
                                              std::to_string(mp.keyboardRange.keyEnd) + ")");
            std::swap(mp.keyboardRange.keyStart, mp.keyboardRange.keyEnd);
        }
    }

    if (auto v = consumeOpcode(opCodes, "lovel"); v.has_value())
    {
        mp.velocityRange.velStart = std::atol(v->c_str());
        loadInfo = loadInfo & ~engine::Zone::MAPPING;
        if (mp.velocityRange.velStart > mp.velocityRange.velEnd)
        {
            onError("SFZ Velocity Error", "SFZ Velocity Autifix for : lovel > hivel (" + *v +
                                              " > " + std::to_string(mp.velocityRange.velEnd) +
                                              ")");
            std::swap(mp.velocityRange.velStart, mp.velocityRange.velEnd);
        }
    }

    if (auto v = consumeOpcode(opCodes, "hivel"); v.has_value())
    {
        mp.velocityRange.velEnd = std::atol(v->c_str());
        loadInfo = loadInfo & ~engine::Zone::MAPPING;
        if (mp.velocityRange.velEnd < mp.velocityRange.velStart)
        {
            onError("SFZ Velocity Error", "SFZ Velocity Error AutoFix for : hivel < lovel (" + *v +
                                              " < " + std::to_string(mp.velocityRange.velStart) +
                                              ")");
            std::swap(mp.velocityRange.velStart, mp.velocityRange.velEnd);
        }
    }

    // OK so xfin_lovel xfin_hivel is how velocity fades occur but they
    // are distinct from the geometry so
    auto l = consumeOpcode(opCodes, "xfin_lovel");
    auto h = consumeOpcode(opCodes, "xfin_hivel");
    if (l.has_value() && h.has_value())
    {
        auto lv = std::atol(l->c_str());
        auto hv = std::atol(h->c_str());
        if (hv < lv)
        {
            onError("SFZ Velocity Error",
                    "SFZ Velocity Error AutoFix for : xfin_hivel < xfin_lovel (" + *h + " < " + *l +
                        ")");
            std::swap(lv, hv);
        }
        mp.velocityRange.velStart = lv;
        mp.velocityRange.fadeStart = hv - lv;
    }

    l = consumeOpcode(opCodes, "xfout_lovel");
    h = consumeOpcode(opCodes, "xfout_hivel");
    if (l.has_value() && h.has_value())
    {
        auto lv = std::atol(l->c_str());
        auto hv = std::atol(h->c_str());
        if (hv < lv)
        {
            onError("SFZ Velocity Error",
                    "SFZ Velocity Error AutoFix for : xfout_hivel < xfout_lovel (" + *h + " < " +
                        *l + ")");
            std::swap(lv, hv);
        }
        mp.velocityRange.velEnd = hv;
        mp.velocityRange.fadeEnd = hv - lv;
    }
    mp.velocityRange.normalize();
}

bool isAllDigits(const std::string &s)
{
    return !s.empty() &&
           std::all_of(s.begin(), s.end(), [](char c) { return c >= '0' && c <= '9'; });
}

// Based on the sfzformat.com aliases, rename known opcodes to their SFZ v2 spelling.
// Done while headers are merged, so a region's alias overrides its group's v2 spelling
std::string canonicalOpcodeName(const std::string &name)
{
    struct Alias
    {
        std::string from, to;
    };
    static const std::vector<Alias> ccAliases = [] {
        std::vector<Alias> res{
            {"gain_cc", "volume_oncc"},
            {"gain_oncc", "volume_oncc"},
            {"pan_cc", "pan_oncc"},
            {"tune_cc", "pitch_oncc"},
            {"tune_oncc", "pitch_oncc"},
            {"cutoff_cc", "cutoff_oncc"},
            {"resonance_cc", "resonance_oncc"},
            {"amplitude_cc", "amplitude_oncc"},
        };
        // Exclude envelope stages and keep reading the v1 spelling
        for (auto env : {"ampeg", "fileg"})
            for (auto stage : {"delay", "attack", "hold", "decay", "sustain", "release"})
                res.push_back({std::string(env) + "_" + stage + "_oncc",
                               std::string(env) + "_" + stage + "cc"});
        return res;
    }();

    for (const auto &a : ccAliases)
        if (name.size() > a.from.size() && name.compare(0, a.from.size(), a.from) == 0 &&
            isAllDigits(name.substr(a.from.size())))
            return a.to + name.substr(a.from.size());
    return name;
}

// This is for <control> set_ccN=0..127, set_hdccN=0..1 and set_realccN=0..1 (deprecated in
// favour of set_hdccN)
// Returns the CC number and its value scaled and clamped to 0 to 1
// nullopt if the opcode is unknown or the CC number is outside [0,127]
std::optional<std::pair<int, float>> parseSetCC(const std::string &name, const std::string &value)
{
    for (auto [prefix, scale] :
         {std::pair<const char *, float>{"set_cc", 127.f}, {"set_hdcc", 1.f}, {"set_realcc", 1.f}})
    {
        auto plen = std::strlen(prefix);
        if (name.size() > plen && name.compare(0, plen, prefix) == 0 &&
            isAllDigits(name.substr(plen)))
        {
            auto cc = std::atoi(name.c_str() + plen);
            if (cc < 0 || cc > 127)
                return std::nullopt;
            auto v = (float)std::atof(value.c_str()) / scale;
            return std::make_pair(cc, std::clamp(v, 0.f, 1.f));
        }
    }
    return std::nullopt;
}

// Based on sfzformat.com, amplitude=0 should silence a region since it is a percentage
// The region is not silent if any other amplitude opcode could raise it (CC, LFO, EG, ...)
bool regionIsSilent(std::initializer_list<const SFZParser::opCodes_t *> lists)
{
    std::optional<std::string> amp;
    auto raisable = false;
    for (const auto *l : lists)
        for (const auto &oc : *l)
        {
            if (oc.name == "amplitude")
                amp = oc.value;
            else if (oc.name.find("amplitude") != std::string::npos)
                raisable = true;
        }
    return amp.has_value() && std::atof(amp->c_str()) == 0.0 && !raisable;
}

void zonePlayback(std::unique_ptr<engine::Zone> &zn, opCodeMap_t &opCodes,
                  import_support::ImporterContext &ctx)
{
    auto &mp = zn->mapping;

    // volumes are all gains (dB) so they must be added
    float db{0.f};
    for (auto key : {"volume", "group_volume", "master_volume", "global_volume"})
        if (auto v = consumeOpcode(opCodes, key); v.has_value())
            db += (float)std::atof(v->c_str());

    // Handle amplitude as a percentage. A negative value inverts the signal, which is not
    // supported, so only its magnitude is used and it is reported
    if (auto v = opCodes.find("amplitude"); v != opCodes.end() && !v->second.second)
    {
        auto pct = (float)std::atof(v->second.first.c_str());
        if (pct != 0.f)
        {
            db += 20.f * std::log10(std::fabs(pct) / 100.f);
            v->second.second = true;
            if (pct < 0.f)
                ctx.unsupported("SFZ amplitude", "negative values (phase inversion)");
        }
    }
    mp.amplitude = db;

    if (auto v = consumeOpcode(opCodes, "pan"); v.has_value())
    {
        mp.pan = std::clamp((float)std::atof(v->c_str()) / 100.f, -1.f, 1.f);
    }

    // tune and transpose stack; pitch is the sfz2 spelling of tune
    float cents{0.f};
    if (auto v = consumeOpcode(opCodes, "pitch"); v.has_value())
        cents = (float)std::atof(v->c_str());
    if (auto v = consumeOpcode(opCodes, "tune"); v.has_value())
        cents = (float)std::atof(v->c_str());
    // Add the header-level tunings to the region
    for (auto key : {"group_tune", "master_tune", "global_tune"})
        if (auto v = consumeOpcode(opCodes, key); v.has_value())
            cents += (float)std::atof(v->c_str());
    int semis{0};
    if (auto v = consumeOpcode(opCodes, "transpose"); v.has_value())
        semis = std::atoi(v->c_str());

    mp.pitchOffset = semis + import_support::centsToSemitones(cents);
}

// SFZ lorand/hirand: every note-on draws one uniform value and a region sounds
// only inside its slice. Returns the slice width when the region claims less
// than the whole range, which means it alternates with its neighbours rather
// than layering on them.
std::optional<float> zoneRandSlice(opCodeMap_t &opCodes)
{
    float lo{0.f}, hi{1.f};
    bool any{false};

    if (auto v = consumeOpcode(opCodes, "lorand"); v.has_value())
    {
        lo = (float)std::atof(v->c_str());
        any = true;
    }

    if (auto v = consumeOpcode(opCodes, "hirand"); v.has_value())
    {
        hi = (float)std::atof(v->c_str());
        any = true;
    }

    if (!any || (lo <= 0.f && hi >= 1.f))
        return std::nullopt;

    return std::max(0.f, hi - lo);
}

bool addTriggerCondition(engine::Group &group, engine::GroupTriggerInstrumentState &gis,
                         engine::GroupTriggerID id, float a0, float a1)
{
    auto &tc = group.triggerConditions;
    for (int i = 0; i < triggerConditionsPerGroup; ++i)
    {
        if (tc.storage[i].id != engine::GroupTriggerID::NONE)
            continue;

        tc.storage[i].id = id;
        tc.storage[i].args[0] = a0;
        tc.storage[i].args[1] = a1;
        tc.active[i] = true;
        tc.setupOnUnstream(gis);
        return true;
    }
    return false;
}

/*
 * The same opcodes on a <group> header mean something else: they gate the whole group, whose
 * regions are usually a velocity split rather than alternatives to each other. So they become a
 * dice condition on the group, and are consumed from the group opcodes so the regions below
 * don't inherit them and fold themselves into a variant stack.
 */
std::optional<std::pair<float, float>> extractGroupDice(SFZParser::opCodes_t &groupOpcodes)
{
    float lo{0.f}, hi{1.f};
    bool any{false};
    for (const auto &oc : groupOpcodes)
    {
        if (oc.name == "lorand")
        {
            lo = (float)std::atof(oc.value.c_str());
            any = true;
        }
        if (oc.name == "hirand")
        {
            hi = (float)std::atof(oc.value.c_str());
            any = true;
        }
    }

    // The whole range gates nothing, and zoneRandSlice ignores it too, so leave it to be consumed
    if (!any || (lo <= 0.f && hi >= 1.f))
        return std::nullopt;

    groupOpcodes.erase(
        std::remove_if(groupOpcodes.begin(), groupOpcodes.end(),
                       [](const auto &oc) { return oc.name == "lorand" || oc.name == "hirand"; }),
        groupOpcodes.end());

    return std::make_pair(lo, hi);
}

// sfz2 spells each loop opcode two ways; the underscored name wins when both appear
std::optional<std::string> consumeEither(opCodeMap_t &opCodes, const std::string &key,
                                         const std::string &alias)
{
    auto a = consumeOpcode(opCodes, alias);
    auto k = consumeOpcode(opCodes, key);
    return k.has_value() ? k : a;
}

struct LoopParse
{
    import_support::LoopArgs args;
    bool oneShot{false};
};

// Parse SFZ loop_* opcodes into LoopArgs. Side-effect: masks engine::Zone::LOOP
// out of loadInfo if explicit bounds were given (so the later attach call won't
// overwrite them from sample meta).
LoopParse zoneLoopParse(opCodeMap_t &opCodes, import_support::ImporterContext &ctx, int &loadInfo)
{
    LoopParse res;
    auto &args = res.args;

    if (auto v = consumeEither(opCodes, "loop_start", "loopstart"); v.has_value())
    {
        args.startSamples = std::atol(v->c_str());
        loadInfo = loadInfo & ~engine::Zone::LOOP;
    }

    if (auto v = consumeEither(opCodes, "loop_end", "loopend"); v.has_value())
    {
        args.endSamples = std::atol(v->c_str());
        loadInfo = loadInfo & ~engine::Zone::LOOP;
    }

    if (auto v = consumeEither(opCodes, "loop_mode", "loopmode"); v.has_value())
    {
        if (*v == "loop_continuous")
        {
            args.active = true;
            args.mode = engine::Zone::LOOP_DURING_VOICE;
        }
        else if (*v == "loop_sustain")
        {
            args.active = true;
            args.mode = engine::Zone::LOOP_WHILE_GATED;
        }
        else if (*v == "no_loop")
        {
            // overrides a loop the sample file itself carries
            args.active = false;
        }
        else if (*v == "one_shot")
        {
            args.active = false;
            res.oneShot = true;
        }
        else
        {
            ctx.unsupported("SFZ loop_mode", *v);
        }
    }

    if (auto v = consumeOpcode(opCodes, "loop_type"); v.has_value())
    {
        if (*v == "forward")
            args.direction = engine::Zone::FORWARD_ONLY;
        else if (*v == "alternate")
            args.direction = engine::Zone::ALTERNATE_DIRECTIONS;
        else
            ctx.unsupported("SFZ loop_type", *v);
    }

    return res;
}

struct EndpointArgs
{
    std::optional<int64_t> offset;
    // sfz end is the last frame played, inclusive
    std::optional<int64_t> end;
    bool reverse{false};
};

EndpointArgs zoneEndpointParse(opCodeMap_t &opCodes, import_support::ImporterContext &ctx)
{
    EndpointArgs args;
    if (auto v = consumeOpcode(opCodes, "offset"); v.has_value())
        args.offset = std::atoll(v->c_str());
    if (auto v = consumeOpcode(opCodes, "end"); v.has_value())
        args.end = std::atoll(v->c_str());
    if (auto v = consumeOpcode(opCodes, "direction"); v.has_value())
    {
        if (*v == "reverse")
            args.reverse = true;
        else if (*v != "forward")
            ctx.unsupported("SFZ direction", *v);
    }
    return args;
}

void applyZoneEndpoints(engine::Zone &zone, import_support::ImporterContext &ctx, int variantIdx,
                        const EndpointArgs &a)
{
    auto &v = zone.variantData.variants[variantIdx];
    v.playReverse = a.reverse;
    auto len = v.endSample;
    if (len <= 1)
        return;

    if (a.end && *a.end < 0)
    {
        ctx.unsupported("SFZ end=-1", "regions disabled by a negative end still play");
    }
    else if (a.end)
    {
        v.endSample = std::clamp(*a.end + 1, (int64_t)1, len);
    }
    if (a.offset)
        v.startSample = std::clamp(*a.offset, (int64_t)0, v.endSample - 1);
}

void zoneEnvelope(std::unique_ptr<engine::Zone> &zn, import_support::ImporterContext &ctx,
                  opCodeMap_t &opCodes, int slot, const std::string &prefix)
{
    import_support::EnvelopeArgs args;

    if (auto v = consumeOpcode(opCodes, prefix + "_sustain"); v.has_value())
        args.sustainLevel = (float)(std::atof(v->c_str()) * 0.01);

    if (auto v = consumeOpcode(opCodes, prefix + "_delay"); v.has_value())
        args.delaySeconds = (float)std::atof(v->c_str());

    if (auto v = consumeOpcode(opCodes, prefix + "_attack"); v.has_value())
        args.attackSeconds = (float)std::atof(v->c_str());

    if (auto v = consumeOpcode(opCodes, prefix + "_decay"); v.has_value())
    {
        args.decaySeconds = (float)std::atof(v->c_str());
        args.decayShape = -1.f;
    }

    if (auto v = consumeOpcode(opCodes, prefix + "_hold"); v.has_value())
        args.holdSeconds = (float)std::atof(v->c_str());

    if (auto v = consumeOpcode(opCodes, prefix + "_release"); v.has_value())
    {
        args.releaseSeconds = (float)std::atof(v->c_str());
        args.releaseShape = -1.f;
    }

    import_support::importZoneEnvelope(*zn, ctx, slot, args);
}

// Returns the FilterHandle so the caller can wire CC/aftertouch mods onto
// it; FilterHandle{} (procSlot=-1) means no filter was installed. The
// `procSlot` argument lets the caller route the filter past a generator
// processor that already occupies slot 0 (see `installVirtualSample`).
import_support::FilterHandle zoneFilter(std::unique_ptr<engine::Zone> &zn,
                                        import_support::ImporterContext &ctx, opCodeMap_t &opCodes,
                                        std::set<std::string> &reportedFilTypes, int procSlot = 0)
{
    auto cutoffOpc = consumeOpcode(opCodes, "cutoff");
    auto resoOpc = consumeOpcode(opCodes, "resonance");
    auto typeOpc = consumeOpcode(opCodes, "fil_type");

    // Quick scan: also install a filter if any cutoff/resonance mod opcode
    // is present, so the mod has somewhere to land. (Don't consume here —
    // zoneFilterMods will do that.)
    bool hasFilterMod = false;
    for (const auto &[name, val] : opCodes)
    {
        if (val.second)
            continue;
        if (name.rfind("cutoff_", 0) == 0 || name.rfind("resonance_", 0) == 0)
        {
            hasFilterMod = true;
            break;
        }
    }

    // No filter opcodes set → don't install a filter at all.
    if (!cutoffOpc.has_value() && !resoOpc.has_value() && !typeOpc.has_value() && !hasFilterMod)
        return {};

    // SFZ defaults from the spec.
    float cutoffHz = cutoffOpc.has_value() ? (float)std::atof(cutoffOpc->c_str()) : 22050.f;
    float resoDb = resoOpc.has_value() ? (float)std::atof(resoOpc->c_str()) : 0.f;
    std::string filTypeStr = typeOpc.value_or("lpf_2p");

    static const std::unordered_map<std::string, import_support::FilterType> typeMap{
        {"lpf_1p", import_support::FilterType::LP6},
        {"lpf_2p", import_support::FilterType::LP12},
        {"lpf_2p_sv", import_support::FilterType::LP12},
        {"lpf_4p", import_support::FilterType::LP24},
        {"lpf_6p", import_support::FilterType::LP36},
        {"hpf_1p", import_support::FilterType::HP6},
        {"hpf_2p", import_support::FilterType::HP12},
        {"hpf_2p_sv", import_support::FilterType::HP12},
        {"hpf_4p", import_support::FilterType::HP24},
        {"hpf_6p", import_support::FilterType::HP36},
        {"bpf_1p", import_support::FilterType::BP6},
        {"bpf_2p", import_support::FilterType::BP12},
        {"bpf_2p_sv", import_support::FilterType::BP12},
        {"brf_1p", import_support::FilterType::Notch12},
        {"brf_2p", import_support::FilterType::Notch12},
        {"brf_2p_sv", import_support::FilterType::Notch12},
        {"apf_1p", import_support::FilterType::Allpass},
        {"pkf_2p", import_support::FilterType::Peak},
        {"comb", import_support::FilterType::Comb},
    };

    auto fType = import_support::FilterType::Other;
    if (auto it = typeMap.find(filTypeStr); it != typeMap.end())
    {
        fType = it->second;
    }
    else if (reportedFilTypes.insert(filTypeStr).second)
    {
        ctx.unsupported("SFZ fil_type", filTypeStr + " (using bypassed LP)");
    }

    // cutoff: SFZ Hz → SCXT semitones from MIDI 69 (A4=440Hz)
    float cutoffSemis = (cutoffHz > 1.f) ? 12.f * std::log2(cutoffHz / 440.f) : -69.f;
    cutoffSemis = std::clamp(cutoffSemis, -69.f, 70.f);

    // resonance: SFZ 0..40 dB → SCXT 0..1 (crude linear)
    float resonance = std::clamp(resoDb / 40.f, 0.f, 1.f);

    return import_support::importZoneFilter(*zn, ctx, procSlot,
                                            {
                                                .type = fType,
                                                .cutoff = cutoffSemis,
                                                .resonance = resonance,
                                            });
}

// Resolve an SFZ source-suffix opcode name into an ImportedSource. Handles:
//   <prefix>_oncc<N> → MidiCC(N) (or ModWheel for N==1)
//   <prefix>_chanaft → ChannelAT
//   <prefix>_polyaft → PolyAT (skipped; voice_matrix has a stale identifier)
// Returns nullopt if `name` doesn't match these forms.
std::optional<import_support::ImportedSource>
sfzSourceForSuffix(const std::string &name, const std::string &prefix,
                   import_support::ImporterContext &ctx)
{
    if (name.rfind(prefix + "_oncc", 0) == 0)
    {
        const auto rest = name.substr(prefix.size() + 5);
        if (rest.empty() ||
            !std::all_of(rest.begin(), rest.end(), [](char c) { return c >= '0' && c <= '9'; }))
            return std::nullopt;
        int cc = std::atoi(rest.c_str());
        if (cc < 0 || cc > 127)
            return std::nullopt;
        if (cc == 1)
            return import_support::ImportedSource::modWheel();
        return import_support::ImportedSource::midiCC(cc);
    }
    if (name == prefix + "_chanaft")
        return import_support::ImportedSource::channelAT();
    if (name == prefix + "_polyaft")
    {
        ctx.unsupported("SFZ polyaft", prefix);
        return std::nullopt;
    }
    return std::nullopt;
}

// SFZ <prefix>_keytrack / <prefix>_keycenter (e.g. fil_keytrack, amp_keytrack,
// pan_keytrack). Emits a KeyTrack→target mod route. `perKeyToDepth(v)` maps
// the SFZ per-key value into the target-native depth at one octave above
// rootKey (where SCXT's KeyTrack source = 1.0). keycenter defaults to 60;
// SCXT's KeyTrack is rooted at the zone's rootKey, so non-default keycenters
// that differ from rootKey are flagged as unsupported.
void zoneParamKeytrack(opCodeMap_t &opCodes, import_support::ImporterContext &ctx, engine::Zone &zn,
                       const std::string &prefix,
                       const std::function<import_support::ImportedTarget()> &targetMaker,
                       const std::function<float(float)> &perKeyToDepth)
{
    auto ktOpc = consumeOpcode(opCodes, prefix + "_keytrack");
    auto kcOpc = consumeOpcode(opCodes, prefix + "_keycenter");

    if (!ktOpc.has_value())
        return;

    float perKey = (float)std::atof(ktOpc->c_str());
    if (perKey == 0.f)
        return;

    if (kcOpc.has_value())
    {
        int kc = parseMidiNote(*kcOpc, 0);
        if (kc != zn.mapping.rootKey)
        {
            ctx.unsupported("SFZ " + prefix + "_keycenter",
                            "differs from zone rootKey; tracking centered on rootKey");
        }
    }

    import_support::addImportedModRoute(zn, ctx,
                                        {
                                            .source = import_support::ImportedSource::keyTrack(),
                                            .target = targetMaker(),
                                            .depth = perKeyToDepth(perKey),
                                        });
}

// Generic loop for the four "simple" mod-bearing SFZ params: cutoff,
// resonance, volume, pan, pitch. Scans opCodes for <prefix>_oncc<N>,
// _chanaft, _polyaft; converts the SFZ value to SCXT depth via `valueToDepth`
// (a value-in-SFZ-units → depth-in-target-units function); emits a mod route
// per match. Consumes any matched opcodes.
void zoneParamMods(opCodeMap_t &opCodes, import_support::ImporterContext &ctx, engine::Zone &zn,
                   const std::string &prefix,
                   const std::function<import_support::ImportedTarget()> &targetMaker,
                   const std::function<float(float)> &valueToDepth)
{
    std::vector<std::string> matchedKeys;
    for (const auto &[name, val] : opCodes)
    {
        if (val.second)
            continue;
        if (name.rfind(prefix + "_oncc", 0) == 0 || name == prefix + "_chanaft" ||
            name == prefix + "_polyaft")
            matchedKeys.push_back(name);
    }
    for (const auto &name : matchedKeys)
    {
        auto valOpt = consumeOpcode(opCodes, name);
        if (!valOpt)
            continue;
        auto src = sfzSourceForSuffix(name, prefix, ctx);
        if (!src)
            continue;
        float raw = (float)std::atof(valOpt->c_str());
        float depth = valueToDepth(raw);
        import_support::addImportedModRoute(zn, ctx,
                                            {
                                                .source = *src,
                                                .target = targetMaker(),
                                                .depth = depth,
                                            });
    }
}

// 25-second exponential envelope time mapping (matches as25SecondExpTime in
// ParamMetadata). seconds = (exp(A + norm*(B-A)) - 2)/1000.
static constexpr float kEgA = 0.6931471824646f;
static constexpr float kEgB = 10.1267113685608f;
inline float egNormToSeconds(float norm)
{
    return (std::exp(kEgA + norm * (kEgB - kEgA)) - 2.f) / 1000.f;
}
inline float egSecondsToNorm(float secs)
{
    return (std::log(std::max(0.f, secs) * 1000.f + 2.f) - kEgA) / (kEgB - kEgA);
}
// SFZ envelope mods describe a *seconds delta at full source*. SCXT's
// envelope time param is normalized 0..1 with exponential mapping, so the
// linear mod-matrix addition (norm += depth) doesn't map linearly to a
// seconds delta. We invert: at full source, the time should land at
// (base + deltaSec); depth = norm(base + deltaSec) - norm(base).
inline float egSecondsDeltaToDepth(float baseNorm, float deltaSec)
{
    float baseSec = egNormToSeconds(baseNorm);
    return egSecondsToNorm(baseSec + deltaSec) - baseNorm;
}

// Handles ampeg_/fileg_ envelope time CC and velocity mods. Pattern is
// different from the params above: `<env>_attackcc<N>=secs`, and
// `<env>_vel2attack=secs`. Time-shape mods (delay/hold/decay/sustain/release)
// follow the same shape.
void zoneEnvelopeMods(opCodeMap_t &opCodes, import_support::ImporterContext &ctx, engine::Zone &zn,
                      const std::string &prefix, int egSlot)
{
    const auto &eg = zn.egStorage[egSlot];

    struct Stage
    {
        const char *suffix; // e.g. "attack"
        import_support::EGWhich which;
        bool isTime;      // false = level (sustain), true = exp-time
        float baseNorm;   // base normalized value (for time-delta inversion)
        float levelScale; // level path: SFZ value * scale → depth
    };
    const Stage stages[] = {
        {"delay", import_support::EGWhich::Delay, true, eg.dly, 0.f},
        {"attack", import_support::EGWhich::Attack, true, eg.a, 0.f},
        {"hold", import_support::EGWhich::Hold, true, eg.h, 0.f},
        {"decay", import_support::EGWhich::Decay, true, eg.d, 0.f},
        // sustain: SFZ value is percent (0..100); target is 0..1 level.
        {"sustain", import_support::EGWhich::Sustain, false, eg.s, 0.01f},
        {"release", import_support::EGWhich::Release, true, eg.r, 0.f},
    };

    auto depthFor = [&](const Stage &st, float rawValue) {
        return st.isTime ? egSecondsDeltaToDepth(st.baseNorm, rawValue) : rawValue * st.levelScale;
    };

    for (const auto &st : stages)
    {
        auto target = import_support::ImportedTarget::egTime(egSlot, st.which);

        // <env>_vel2<stage>: velocity → stage, seconds (or percent for sustain)
        const std::string velKey = prefix + "_vel2" + st.suffix;
        if (auto v = consumeOpcode(opCodes, velKey))
        {
            float raw = (float)std::atof(v->c_str());
            import_support::addImportedModRoute(
                zn, ctx,
                {
                    .source = import_support::ImportedSource::velocity(),
                    .target = target,
                    .depth = depthFor(st, raw),
                });
        }

        // <env>_<stage>cc<N>: CC<N> → stage
        const std::string ccPrefix = prefix + "_" + st.suffix + "cc";
        std::vector<std::string> ccKeys;
        for (const auto &[name, val] : opCodes)
        {
            if (val.second)
                continue;
            if (name.rfind(ccPrefix, 0) == 0)
                ccKeys.push_back(name);
        }
        for (const auto &name : ccKeys)
        {
            const auto rest = name.substr(ccPrefix.size());
            if (rest.empty() ||
                !std::all_of(rest.begin(), rest.end(), [](char c) { return c >= '0' && c <= '9'; }))
                continue;
            int cc = std::atoi(rest.c_str());
            if (cc < 0 || cc > 127)
                continue;
            auto v = consumeOpcode(opCodes, name);
            if (!v)
                continue;
            float raw = (float)std::atof(v->c_str());
            auto src = (cc == 1) ? import_support::ImportedSource::modWheel()
                                 : import_support::ImportedSource::midiCC(cc);
            import_support::addImportedModRoute(zn, ctx,
                                                {
                                                    .source = src,
                                                    .target = target,
                                                    .depth = depthFor(st, raw),
                                                });
        }
    }
}

// The lorand/hirand regions of one group, held back until the file is read.
// A group commonly holds one stack per velocity layer, so the dice are only
// comparable within a single key and velocity range.
struct RandStack
{
    std::vector<import_support::FoldableZone> zones;
    std::map<std::tuple<int, int, int, int>, float> widthByRange;
    bool uneven{false};

    void add(std::unique_ptr<engine::Zone> zn, float width)
    {
        const auto &mp = zn->mapping;
        auto range = std::make_tuple(mp.keyboardRange.keyStart, mp.keyboardRange.keyEnd,
                                     mp.velocityRange.velStart, mp.velocityRange.velEnd);

        auto [it, fresh] = widthByRange.try_emplace(range, width);
        if (!fresh && std::fabs(width - it->second) > 1e-4)
            uneven = true;

        zones.push_back({std::move(zn)});
    }
};

// the value an opcode has for a region, innermost header first
std::optional<std::string>
inheritedOpcode(const std::initializer_list<const SFZParser::opCodes_t *> &outerToInner,
                const std::string &name)
{
    std::optional<std::string> res;
    for (const auto *l : outerToInner)
        for (const auto &oc : *l)
            if (oc.name == name)
                res = oc.value;
    return res;
}

// scxt chokes are mutual, so each connected set of sfz group/off_by numbers is one exclusive id
struct ChokeClasses
{
    std::map<int, int> parent;
    std::map<int, int32_t> idByRoot;
    bool oneWay{false}, offByDefaultGroup{false};

    int find(int g)
    {
        while (parent[g] != g)
            g = parent[g] = parent[parent[g]];
        return g;
    }

    void unite(int a, int b)
    {
        parent.try_emplace(a, a);
        parent.try_emplace(b, b);
        parent[find(a)] = find(b);
    }

    void scan(const SFZParser::document_t &doc)
    {
        SFZParser::opCodes_t glob, mast, grp;
        for (const auto &[h, list] : doc)
        {
            switch (h.type)
            {
            case SFZParser::Header::global:
                glob = list;
                mast.clear();
                grp.clear();
                break;
            case SFZParser::Header::master:
                mast = list;
                grp.clear();
                break;
            case SFZParser::Header::group:
                grp = list;
                break;
            case SFZParser::Header::region:
            {
                auto g = inheritedOpcode({&glob, &mast, &grp, &list}, "group");
                auto o = inheritedOpcode({&glob, &mast, &grp, &list}, "off_by");
                if (!o)
                    break;
                auto gi = g ? std::atoi(g->c_str()) : 0;
                auto oi = std::atoi(o->c_str());
                if (gi == 0)
                {
                    offByDefaultGroup = true;
                    break;
                }
                if (oi == 0)
                    break;
                if (gi != oi)
                    oneWay = true;
                unite(gi, oi);
            }
            break;
            default:
                break;
            }
        }
    }

    void assignIds(int32_t &lastId)
    {
        for (auto &[g, p] : parent)
        {
            auto [it, isNew] = idByRoot.try_emplace(find(g), 0);
            if (isNew)
                it->second = ++lastId;
        }
    }

    int32_t idFor(int g)
    {
        if (g == 0 || parent.find(g) == parent.end())
            return 0;
        return idByRoot[find(g)];
    }
};

// what sfz sets per region but scxt per group; regions differing on it get sibling groups
struct GroupRoute
{
    int header{0};
    engine::VoiceCreationMode creation{engine::VoiceCreationMode::ON_NOTE_ON};
    engine::GroupTriggerID keySwitchKind{engine::GroupTriggerID::NONE};
    int keySwitchKey{-1};
    int32_t choke{0};
    // scxt never chokes within a group, so choked regions also split by key
    int chokeKeyStart{-1}, chokeKeyEnd{-1};
    int roundRobinSet{-1}, roundRobinOrdinal{0};

    auto tie() const
    {
        return std::tie(header, creation, keySwitchKind, keySwitchKey, choke, chokeKeyStart,
                        chokeKeyEnd, roundRobinSet, roundRobinOrdinal);
    }
    bool operator<(const GroupRoute &o) const { return tie() < o.tie(); }
};

bool importSFZ(const fs::path &sfzPath, engine::Engine &e)
{
    // Make the .sfz path absolute, so the sample paths built from it are too and can always
    // use the case-ignoring fallback
    std::error_code ec;
    auto f = fs::absolute(sfzPath, ec);
    if (ec)
        f = sfzPath;

    int octaveOffset{0};
    import_support::ImporterContext ctx(e, "Loading SFZ '" + f.filename().u8string() + "'");

    SFZParser parser;
    parser.onError = [&ctx](const auto &s) { ctx.raise("SFZ Import Error", s); };

    auto doc = parser.parse(f);
    auto rootDir = f.parent_path();
    auto sampleDir = rootDir;

    int regionCount{0};
    // SFZ opcode inheritance runs global -> master -> group -> region, innermost wins
    SFZParser::opCodes_t currentGlobalOpcodes;
    SFZParser::opCodes_t currentMasterOpcodes;
    SFZParser::opCodes_t currentGroupOpcodes;

    // each header starts a fresh set of scxt groups for the regions under it
    int headerIdx{0};
    std::optional<std::pair<float, float>> headerDice;
    std::map<GroupRoute, int> groupForRoute;
    std::map<int, int> roundRobinSetForLength;
    bool anyKeySwitch{false};
    std::optional<int> defaultKeySwitch;

    ChokeClasses chokes;
    chokes.scan(doc);
    chokes.assignIds(ctx.getPart().configuration.numExclusiveGroups);
    if (chokes.oneWay)
        ctx.unsupported("SFZ off_by", "one way chokes import as mutual");
    if (chokes.offByDefaultGroup)
        ctx.unsupported("SFZ off_by", "regions outside a choke group can't be choked");

    auto groupFor = [&](const GroupRoute &rt, const std::string &label) {
        if (auto it = groupForRoute.find(rt); it != groupForRoute.end())
            return it->second;

        auto gid = ctx.addGroup(label);
        auto &g = *ctx.getPart().getGroup(gid);
        auto &gis = ctx.getPart().groupTriggerInstrumentState;
        auto add = [&](engine::GroupTriggerID id, float a0, float a1) {
            if (!addTriggerCondition(g, gis, id, a0, a1))
                ctx.unsupported("SFZ group triggers", "more conditions than a group holds");
        };
        if (headerDice)
            add(engine::GroupTriggerID::DICE, headerDice->first, headerDice->second);
        if (rt.keySwitchKind != engine::GroupTriggerID::NONE)
            add(rt.keySwitchKind, (float)rt.keySwitchKey, 0.f);
        if (rt.roundRobinSet >= 0)
            add(engine::GroupTriggerID::ROUND_ROBIN_CYCLE, (float)rt.roundRobinSet,
                (float)rt.roundRobinOrdinal);
        g.triggerConditions.voiceCreationMode = rt.creation;
        g.outputInfo.exclusiveGroup = rt.choke;

        groupForRoute.emplace(rt, gid);
        return gid;
    };
    // Captures (opcode -> first observed value) across all regions; flushed
    // to ctx.recordUnusedItem at the end of the import.
    std::map<std::string, std::string> unusedZoneOpcodes;
    std::set<std::string> reportedSfzFilTypes;
    std::map<int, RandStack> randStacks;
    for (const auto &[r, list] : doc)
    {
        if (r.type != SFZParser::Header::region)
        {
            SCLOG_IF(sampleCompoundParsers,
                     "Header ----- <" << r.name << "> (" << list.size() << " opcodes) -------");
        }
        switch (r.type)
        {
        case SFZParser::Header::global:
        {
            // A new <global> starts a fresh hierarchy, so any group opcodes
            // still in flight from the previous one stop applying.
            currentGlobalOpcodes = list;
            currentMasterOpcodes.clear();
            currentGroupOpcodes.clear();
            headerIdx++;
            headerDice.reset();
        }
        break;
        case SFZParser::Header::master:
        {
            currentMasterOpcodes = list;
            currentGroupOpcodes.clear();
            headerIdx++;
            headerDice.reset();
        }
        break;
        case SFZParser::Header::group:
        {
            currentGroupOpcodes = list;
            headerIdx++;
            headerDice = extractGroupDice(currentGroupOpcodes);
        }
        break;
        case SFZParser::Header::region:
        {
            regionCount++;

            // Find the sample. Default to `*silence` so regions without a
            // `sample=` opcode (e.g. SFZ files that author only effects, or
            // stray empty `<region>` headers) come through as silent generator
            // zones rather than a sample-load failure.
            std::string sampleFileString =
                inheritedOpcode(
                    {&currentGlobalOpcodes, &currentMasterOpcodes, &currentGroupOpcodes, &list},
                    "sample")
                    .value_or("*silence");

            if (!scxt::isValidUtf(sampleFileString))
            {
                SCLOG_IF(warnings, "Original file name is `" << sampleFileString << "`");
                return ctx.fail("SFZ Import Error",
                                "Sample filename in region " + std::to_string(regionCount) +
                                    " contains invalid UTF-8 sequence. Stopping SFZ import");
            }

            // A region at amplitude=0 that nothing can raise never sounds. SCXT's zone
            // level only reaches -36dB, so leave it out rather than let it play.
            if (regionIsSilent(
                    {&currentGlobalOpcodes, &currentMasterOpcodes, &currentGroupOpcodes, &list}))
            {
                SCLOG_IF(sampleCompoundParsers,
                         "Skipping region " << regionCount << ": amplitude=0");
                break;
            }

            // SFZ magic generator names (`*sine`, `*saw`, `*square`, `*triangle`,
            // `*tri`, `*noise`, `*silence`) skip the sample-loading path entirely;
            // the zone is built around a synthetic silent sample plus a generator
            // processor — see installVirtualSample.
            const bool isVirtual = import_support::isVirtualSampleName(sampleFileString);

            // fs always works with / and on windows also works with back. Quotes are
            // stripped by the parser now
            std::replace(sampleFileString.begin(), sampleFileString.end(), '\\', '/');
            auto sampleFile = fs::path{sampleFileString};
            auto samplePath = (sampleDir / sampleFile).lexically_normal();

            SampleID sid;
            if (!isVirtual)
            {
                auto lsid = ctx.loadSampleFromDisk({samplePath, sampleFile});
                if (!lsid)
                {
                    // TODO: this should trigger a missing-sample resolution flow
                    // (prompt the user to locate the file) rather than raising +
                    // skipping the region. Same shape applies to a load failure on
                    // a path that DID exist (e.g. a corrupt WAV). For now: raise a
                    // user-visible error and skip this region; the rest of the SFZ
                    // continues to import.
                    ctx.raise("SFZ Import Error", "Unable to load sample '" +
                                                      samplePath.u8string() + "' or '" +
                                                      sampleFile.u8string() + "'");
                    break;
                }
                sid = *lsid;
            }

            auto zn =
                isVirtual ? std::make_unique<engine::Zone>() : std::make_unique<engine::Zone>(sid);
            zn->engine = &e; // required by setProcessorType in zoneFilter / virtual
            if (isVirtual)
            {
                if (!import_support::installVirtualSample(*zn, ctx, sampleFileString))
                {
                    ctx.raise("SFZ Import Error",
                              "Unknown virtual sample name '" + sampleFileString + "'");
                    break;
                }
            }
            // SFZ default mapping (gets overwritten by zoneGeometry once opcodes are parsed).
            import_support::importZoneMapping(*zn, ctx,
                                              {
                                                  .rootKey = 60,
                                                  .keyStart = 0,
                                                  .keyEnd = 127,
                                                  .velStart = 0,
                                                  .velEnd = 127,
                                              });

            auto loadInfo = engine::Zone::LOOP | engine::Zone::ENDPOINTS | engine::Zone::MAPPING;

            opCodeMap_t mergedOpcodes;
            for (const auto *l : std::initializer_list<const SFZParser::opCodes_t *>{
                     &currentGlobalOpcodes, &currentMasterOpcodes, &currentGroupOpcodes, &list})
                for (const auto &oc : *l)
                    mergedOpcodes[canonicalOpcodeName(oc.name)] = {oc.value, false};

            // Already used
            consumeOpcode(mergedOpcodes, "sample");
            auto seqPosition = consumeOpcode(mergedOpcodes, "seq_position");
            auto seqLength = consumeOpcode(mergedOpcodes, "seq_length");

            // zoneGeometry only uses the callback for non-fatal auto-fixes
            // (key/velocity range swaps); route them through ctx.warn so they
            // don't drown headless scanners in pseudo-errors.
            auto onAutofix = [&ctx](const std::string &title, const std::string &msg) {
                ctx.warn(title, msg);
            };
            zoneGeometry(zn, mergedOpcodes, loadInfo, onAutofix, octaveOffset);

            GroupRoute route;
            route.header = headerIdx;

            if (auto v = consumeOpcode(mergedOpcodes, "trigger"); v.has_value())
            {
                if (*v == "release" || *v == "release_key")
                    route.creation = engine::VoiceCreationMode::ON_NOTE_OFF;
                else if (*v != "attack")
                    ctx.unsupported("SFZ trigger", *v);
            }

            auto swLast = consumeOpcode(mergedOpcodes, "sw_last");
            auto swDown = consumeOpcode(mergedOpcodes, "sw_down");
            if (swLast || swDown)
            {
                route.keySwitchKind = swLast ? engine::GroupTriggerID::KEYSWITCH_LATCH
                                             : engine::GroupTriggerID::KEYSWITCH_MOMENTARY;
                route.keySwitchKey = parseMidiNote(swLast ? *swLast : *swDown, octaveOffset);
                anyKeySwitch = true;
            }
            for (auto op : {"sw_up", "sw_previous", "sw_lolast", "sw_hilast"})
                if (consumeOpcode(mergedOpcodes, op))
                    ctx.unsupported("SFZ keyswitch", op);
            // the switch keys' own range; scxt keyswitch keys never sound anyway
            consumeOpcode(mergedOpcodes, "sw_lokey");
            consumeOpcode(mergedOpcodes, "sw_hikey");
            if (auto v = consumeOpcode(mergedOpcodes, "sw_default"); v && !defaultKeySwitch)
                defaultKeySwitch = parseMidiNote(*v, octaveOffset);
            auto swLabel = consumeOpcode(mergedOpcodes, "sw_label");

            consumeOpcode(mergedOpcodes, "off_by");
            if (auto v = consumeOpcode(mergedOpcodes, "group"); v.has_value())
            {
                route.choke = chokes.idFor(std::atoi(v->c_str()));
                if (route.choke)
                {
                    route.chokeKeyStart = zn->mapping.keyboardRange.keyStart;
                    route.chokeKeyEnd = zn->mapping.keyboardRange.keyEnd;
                }
            }

            // a header-level position cycles whole groups; one on the region folds into variants
            int roundRobinPosition{-1};
            auto regionHasSeq = std::any_of(
                list.begin(), list.end(), [](const auto &oc) { return oc.name == "seq_position"; });
            if (seqPosition && regionHasSeq)
            {
                auto pos = std::atoi(seqPosition->c_str());
                if (pos > 1)
                    roundRobinPosition = pos;
            }
            else if (seqPosition)
            {
                auto len = seqLength ? std::atoi(seqLength->c_str()) : 0;
                auto [it, isNew] =
                    roundRobinSetForLength.try_emplace(len, (int)roundRobinSetForLength.size());
                if (it->second >= scxt::maxRoundRobinSets)
                {
                    ctx.unsupported("SFZ seq_length",
                                    "more distinct lengths than round robin sets");
                    it->second = scxt::maxRoundRobinSets - 1;
                }
                route.roundRobinSet = it->second;
                route.roundRobinOrdinal =
                    std::clamp(std::atoi(seqPosition->c_str()), 1, (int)scxt::maxRoundRobinOrdinal);
            }

            std::string label;
            if (auto v = consumeOpcode(mergedOpcodes, "group_label"); v.has_value())
                label = *v;
            if (auto v = consumeOpcode(mergedOpcodes, "name"); v.has_value())
                label = *v;
            if (label.empty() && swLabel)
                label = *swLabel;
            if (!label.empty() && route.creation == engine::VoiceCreationMode::ON_NOTE_OFF)
                label += " Release";

            auto groupId = groupFor(route, label);
            auto &group = ctx.getPart().getGroup(groupId);

            if (auto v = consumeOpcode(mergedOpcodes, "amp_veltrack"); v.has_value())
            {
                // SCXT velocity sensitivity is a group-level scalar; SFZ
                // amp_veltrack can sit on either group or region. Apply
                // last-seen value; (veltrack/127)^2 is the SCXT-side calibration.
                float vt = (float)std::atof(v->c_str()) / 127.f;
                group->outputInfo.velocitySensitivity = vt * vt;
            }

            zonePlayback(zn, mergedOpcodes, ctx);
            auto randSlice = zoneRandSlice(mergedOpcodes);
            if (randSlice && headerDice)
            {
                // SFZ would have the region's range replace the group's; we end up with both,
                // which narrows rather than overrides
                ctx.unsupported("SFZ lorand/hirand nesting",
                                "a region range inside a group that already has one");
            }
            auto loopParse = zoneLoopParse(mergedOpcodes, ctx, loadInfo);
            auto &loopArgs = loopParse.args;
            auto endpointArgs = zoneEndpointParse(mergedOpcodes, ctx);
            zoneEnvelope(zn, ctx, mergedOpcodes, 0, "ampeg");
            zoneEnvelope(zn, ctx, mergedOpcodes, 1, "fileg");
            if (loopParse.oneShot)
                zn->egStorage[0].gateMode =
                    modulation::modulators::AdsrStorage::GateMode::SAMPLE_GATED;
            // Virtual generator zones occupy proc slot 0 with the oscillator;
            // route the filter to slot 1 so both can live in the same chain.
            int filterSlot = isVirtual ? 1 : 0;
            auto filterHandle = zoneFilter(zn, ctx, mergedOpcodes, reportedSfzFilTypes, filterSlot);

            // Envelope CC/velocity mods
            zoneEnvelopeMods(mergedOpcodes, ctx, *zn, "ampeg", 0);
            zoneEnvelopeMods(mergedOpcodes, ctx, *zn, "fileg", 1);

            // Filter cutoff/resonance mods (cents and dB respectively)
            auto cutoffTarget = [&]() {
                return import_support::ImportedTarget::filter(filterHandle,
                                                              import_support::FilterParam::Cutoff);
            };
            if (filterHandle.procSlot >= 0)
            {
                zoneParamMods(mergedOpcodes, ctx, *zn, "cutoff", cutoffTarget,
                              [](float v) { return v / 100.f; }); // cents → semitones
                zoneParamMods(
                    mergedOpcodes, ctx, *zn, "resonance",
                    [&]() {
                        return import_support::ImportedTarget::filter(
                            filterHandle, import_support::FilterParam::Resonance);
                    },
                    [](float v) { return v / 40.f; }); // dB → 0..1

                // fil_keytrack: KeyTrack → cutoff. SFZ value is cents/key;
                // depth at one octave = 12 * cents/100 = cents * 0.12 semis.
                zoneParamKeytrack(mergedOpcodes, ctx, *zn, "fil", cutoffTarget,
                                  [](float v) { return v * 0.12f; });

                // fil_veltrack: the cutoff change, in cents, at full velocity
                if (auto v = consumeOpcode(mergedOpcodes, "fil_veltrack"); v.has_value())
                {
                    float cents = (float)std::atof(v->c_str());
                    if (cents != 0.f)
                    {
                        import_support::addImportedModRoute(
                            *zn, ctx,
                            {
                                .source = import_support::ImportedSource::velocity(),
                                .target = cutoffTarget(),
                                .depth = cents / 100.f,
                            });
                    }
                }
            }

            // Volume / pan / pitch mods
            auto volTarget = []() { return import_support::ImportedTarget::zoneAmplitude(); };
            auto panTarget = []() { return import_support::ImportedTarget::zonePan(); };
            zoneParamMods(mergedOpcodes, ctx, *zn, "volume", volTarget,
                          [](float v) { return v; }); // SFZ dB → SCXT dB
            zoneParamMods(mergedOpcodes, ctx, *zn, "pan", panTarget,
                          [](float v) { return v / 100.f; }); // % → -1..1
            zoneParamMods(
                mergedOpcodes, ctx, *zn, "pitch",
                []() { return import_support::ImportedTarget::pitch(); },
                [](float v) { return v / 100.f; }); // cents → semitones

            // amp_keytrack / pan_keytrack. SFZ pitch_keytrack is intentionally
            // NOT handled here — SCXT applies natural pitch keytrack via sample
            // playback rate, so an explicit KeyTrack→Pitch mod would stack.
            zoneParamKeytrack(mergedOpcodes, ctx, *zn, "amp", volTarget,
                              [](float v) { return v * 12.f; }); // dB/key → dB/oct
            zoneParamKeytrack(mergedOpcodes, ctx, *zn, "pan", panTarget,
                              [](float v) { return v * 0.12f; }); // %/key → unit/oct

            // pitch_veltrack: velocity → pitch, cents at vel=127
            if (auto v = consumeOpcode(mergedOpcodes, "pitch_veltrack"); v.has_value())
            {
                float depth = (float)std::atof(v->c_str()) / 100.f;
                import_support::addImportedModRoute(
                    *zn, ctx,
                    {
                        .source = import_support::ImportedSource::velocity(),
                        .target = import_support::ImportedTarget::pitch(),
                        .depth = depth,
                    });
            }

            for (auto &[n, m] : mergedOpcodes)
            {
                if (m.second)
                    continue;
                unusedZoneOpcodes.emplace(n, m.first);
            }
            int variantIndex{-1};
            engine::Zone *variantZone{zn.get()};
            if (isVirtual)
            {
                // installVirtualSample already attached the silent sample; just
                // record the variant index so the loop/etc. plumbing below works.
                variantIndex = 0;
            }
            else if (roundRobinPosition > 0)
            {
                bool attached{false};
                int idx = roundRobinPosition - 1;

                if (idx >= scxt::maxVariantsPerZone)
                {
                    // SCXT zones have a fixed cap on round-robin variants
                    // (scxt::maxVariantsPerZone). Anything past that would
                    // OOB-write into Zone::variantData; warn + skip.
                    ctx.warn("SFZ Round Robin",
                             "SCXT only supports " + std::to_string(scxt::maxVariantsPerZone) +
                                 " variations in round robin; seq_position=" +
                                 std::to_string(roundRobinPosition) + " dropped.");
                    break;
                }

                for (const auto &z : *group)
                {
                    if (z->mapping.rootKey == zn->mapping.rootKey &&
                        z->mapping.keyboardRange == zn->mapping.keyboardRange &&
                        z->mapping.velocityRange == zn->mapping.velocityRange)
                    {
                        variantIndex = idx;
                        variantZone = z.get();
                        z->attachToSampleAtVariation(*e.getSampleManager(), sid, idx, loadInfo);
                        attached = true;
                        break;
                    }
                }
                if (!attached)
                {
                    ctx.raise("Mis-mapped SFZ Round Robin",
                              std::string("Unable to locate zone for sample ") +
                                  sampleFile.u8string());
                }
            }
            else
            {
                variantIndex = 0;
                zn->attachToSample(*e.getSampleManager(), 0, loadInfo);
            }

            if (variantIndex >= 0)
            {
                // Apply SFZ's clamp/swap normalization to whatever bounds were
                // gathered before handing them to importZoneLoop.
                if (loopArgs.startSamples || loopArgs.endSamples)
                {
                    int64_t ls = loopArgs.startSamples.value_or(-1);
                    int64_t le = loopArgs.endSamples.value_or(-1);
                    loopArgs.startSamples = std::max((int64_t)0, ls);
                    loopArgs.endSamples = std::max({(int64_t)0, ls + 1, le});
                }
                import_support::importZoneLoop(*variantZone, ctx, variantIndex, loopArgs);
                if (!isVirtual)
                    applyZoneEndpoints(*variantZone, ctx, variantIndex, endpointArgs);
            }

            if (roundRobinPosition <= 0)
            {
                if (randSlice.has_value())
                    randStacks[groupId].add(std::move(zn), *randSlice);
                else
                    ctx.addZoneToGroup(groupId, std::move(zn));
            }
        }
        break;
        case SFZParser::Header::control:
        {
            for (const auto &oc : list)
            {
                if (oc.name == "default_path")
                {
                    auto vv = oc.value;
                    std::replace(vv.begin(), vv.end(), '\\', '/');
                    sampleDir = rootDir / vv;
                    SCLOG_IF(sampleCompoundParsers,
                             "Control: Resetting sample dir to " << sampleDir);
                }
                else if (oc.name == "octave_offset")
                {
                    octaveOffset = std::atoi(oc.value.c_str());
                }
                else if (auto initialCC = parseSetCC(oc.name, oc.value); initialCC.has_value())
                {
                    // Starting CC values (set_ccN 0..127; set_hdccN and its deprecated
                    // alias set_realccN 0..1), so CC-driven levels and filters begin where
                    // the instrument expects. The part keeps them until the host sends that
                    // CC; they are runtime state and are not saved with the patch.
                    ctx.getPart().midiCCValues[initialCC->first] = initialCC->second;
                }
                else
                {
                    SCLOG_IF(sampleCompoundParsers,
                             "    Skipped OpCode <control>: " << oc.name << " -> " << oc.value);
                }
            }
        }
        break;
        default:
        {
            SCLOG_IF(sampleCompoundParsers,
                     "Ignoring SFZ Header " << r.name << " with " << list.size() << " keywords");
            for (const auto &oc : list)
            {
                SCLOG_IF(sampleCompoundParsers, "  " << oc.name << " -> |" << oc.value << "|");
            }
        }
        break;
        }
    }
    // a rand stack is only complete once the file is, so it folds and places
    // after the walk rather than as each region is read
    for (auto &[gid, stack] : randStacks)
    {
        if (stack.uneven)
        {
            ctx.unsupported("SFZ lorand/hirand weighting",
                            "ranges of unequal width import as evenly picked variants");
        }

        auto fits = stack.zones.size() <= (size_t)scxt::maxVariantsPerZone;
        auto folded = import_support::foldZonesToVariants(
            ctx, std::move(stack.zones), engine::Zone::VariantPlaybackMode::TRUE_RANDOM);

        // several zones out of one stack is just a stack per velocity layer, the
        // ordinary shape. A zone holding a lone variant is the loss: that region
        // was meant to sound on its slice of the dice and now sounds on every note
        auto stranded = std::any_of(folded.begin(), folded.end(), [](const auto &z) {
            return !z->variantData.variants[1].active;
        });

        if (fits && stranded)
        {
            ctx.warn("SFZ Random Round Robin",
                     "A region chosen by lorand/hirand shares its key and velocity range "
                     "with no other, so it will sound on every note rather than on its "
                     "share of the random draw. Check the mapping.");
        }

        for (auto &z : folded)
            ctx.addZoneToGroup(gid, std::move(z));
    }

    if (anyKeySwitch)
    {
        if (defaultKeySwitch)
            ctx.getPart().configuration.defaultKeySwitchKey = (int16_t)*defaultKeySwitch;
        ctx.getPart().guaranteeKeyswitchLatchCoherence(e);
    }

    for (auto &[k, v] : unusedZoneOpcodes)
        ctx.recordUnusedItem("sfz", k, v);

    return ctx.finish();
}
} // namespace scxt::sfz_support
