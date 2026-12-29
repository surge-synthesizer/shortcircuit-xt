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

#include "fx_presets.h"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <optional>
#include <sstream>
#include <variant>

#include <tao/json/to_string.hpp>
#include <tao/json/from_string.hpp>
#include <tao/json/contrib/traits.hpp>

#include "sst/effects/EffectsPresetSupport.h"
#include "sst/voice-effects/VoiceEffectsPresetSupport.h"
#include "sst/plugininfra/strnatcmp.h"

#include "engine/lifted_processor_effect.h"
#include "json/scxt_traits.h"
#include "json/engine_traits.h"
#include "utils.h"

namespace scxt::browser::fx_presets
{
namespace dproc = dsp::processor;
using json::scxt_value;
using proc_t = dproc::ProcessorStorage;
using bus_t = engine::BusEffectStorage;

namespace
{
static constexpr int envelopeVersion{1};
static constexpr const char *versionKey{"scxtEffectPreset"};
static constexpr const char *procKey{"processor"};
static constexpr const char *busKey{"busEffect"};

struct PresetError : std::runtime_error
{
    using std::runtime_error::runtime_error;
};

std::string wrap(const char *key, scxt_value v)
{
    // these belong to the slot, not the sound
    for (auto k : {"isActive", "pitchControl", "procTypeConsistent", "out"})
        v.get_object().erase(k);

    scxt_value res = tao::json::empty_object;
    res.insert({{versionKey, envelopeVersion}});
    res.insert({{key, v}});
    return tao::json::to_string(res, 2);
}

/*
 * The old XML formats. These only build the same envelope a save would, so remapping and
 * checking happen in one place.
 */
template <typename Storage> struct LegacyReceiver
{
    static constexpr bool isProc{std::is_same_v<Storage, proc_t>};

    Storage s;
    std::string error;

    bool canReceiveForStreamingName(const std::string &n)
    {
        if constexpr (isProc)
            s.type = dproc::fromProcessorStreamingName(n).value_or(dproc::proct_none);
        else
            s.type = engine::fromStringAvailableBusEffects(n);
        return (int)s.type != 0;
    }
    bool receiveStreamingVersion(int v)
    {
        s.streamingVersion = (int16_t)v;
        return v > 0 && v <= std::numeric_limits<int16_t>::max();
    }
    bool receiveFloatParam(size_t i, float f)
    {
        if constexpr (isProc)
            return put(s.floatParams, i, f);
        else
            return put(s.params, i, f);
    }
    bool receiveIntParam(size_t i, int v)
    {
        if constexpr (isProc)
            return put(s.intParams, i, v);
        else
            return put(s.params, i, v);
    }
    bool receiveDeactivated(size_t i, bool b)
    {
        if constexpr (isProc)
            return put(s.deactivated, i, b);
        else
            return put(s.deact, i, b);
    }
    bool receiveExtended(size_t, bool) { return true; }
    // .busfx never stored it, so what the reader reports is only its default
    bool receiveTemposync(size_t, bool) { return true; }
    bool receiveTemposync(bool b)
    {
        if constexpr (isProc)
            s.isTemposynced = b;
        return true;
    }
    bool receiveKeytrack(bool b)
    {
        if constexpr (isProc)
            s.isKeytracked = b;
        return true;
    }
    void onError(const std::string &e)
    {
        if (error.empty())
            error = e;
    }

  private:
    template <typename A, typename V> static bool put(A &a, size_t i, V v)
    {
        if (i >= a.size())
            return false;
        a[i] = v;
        return true;
    }
};

scxt_value importLegacy(const std::string &content)
{
    scxt_value res = tao::json::empty_object;
    res.insert({{versionKey, envelopeVersion}});

    if (content.find("<sst-voice-effect") != std::string::npos)
    {
        LegacyReceiver<proc_t> r;
        if (!sst::voice_effects::presets::fromPreset(content, r))
            throw PresetError(r.error);
        scxt_value v = r.s;
        v.get_object().erase("mix");
        res.insert({{procKey, v}});
    }
    else
    {
        LegacyReceiver<bus_t> r;
        if (!sst::effects::presets::fromPreset(content, r))
            throw PresetError(r.error);
        scxt_value v = r.s;
        v.get_object().erase("temposync");
        res.insert({{busKey, v}});
    }
    return res;
}

scxt_value parse(const std::string &content)
{
    auto p = content.find_first_not_of(" \t\r\n");
    if (p != std::string::npos && content[p] == '<')
        return importLegacy(content);

    tao::json::events::transformer<tao::json::events::to_basic_value<json::scxt_traits>> consumer;
    tao::json::events::from_string(consumer, content);
    return std::move(consumer.value);
}

bool isNewer(proc_t const &, int streamed, int current) { return streamed > current; }
bool isNewer(const bus_t &s, int streamed, int current)
{
    // a lifted version is the lift's in the high byte and the processor's in the low
    if (engine::isLiftedBusEffect(s.type))
        return (streamed >> 8) > (current >> 8) || (streamed & 0xFF) > (current & 0xFF);
    return streamed > current;
}

int currentVersion(dproc::ProcessorType t) { return dproc::getProcessorStreamingVersion(t); }
int currentVersion(engine::AvailableBusEffects t)
{
    return engine::getBusEffectStreamingVersion(t);
}

template <typename Storage> struct Loaded
{
    Storage s;
    bool hasMix{false}, hasTemposync{false};
};
using AnyLoaded = std::variant<Loaded<proc_t>, Loaded<bus_t>>;

template <typename Storage> Storage typeOnly(const scxt_value &v)
{
    Storage s;
    std::string t;
    json::findIf(v, {"t", "type"}, t);
    if constexpr (std::is_same_v<Storage, proc_t>)
        s.type = dproc::fromProcessorStreamingName(t).value_or(dproc::proct_none);
    else
        s.type = engine::fromStringAvailableBusEffects(t);
    if ((int)s.type == 0)
        throw PresetError("This preset is for an effect this version doesn't have: " + t);
    return s;
}

template <typename Storage> Loaded<Storage> unstream(const scxt_value &v)
{
    // check before converting, since the remaps only go forwards
    auto probe = typeOnly<Storage>(v);
    int sv{-1};
    json::findIf(v, "streamingVersion", sv);
    if (sv <= 0)
        throw PresetError("This preset has no effect version");
    if (isNewer(probe, sv, currentVersion(probe.type)))
        throw PresetError("This preset was saved by a newer version of Shortcircuit XT");
    if constexpr (std::is_same_v<Storage, bus_t>)
    {
        if (!v.find("p"))
            throw PresetError("This preset has no parameters");
    }

    Loaded<Storage> res;
    v.to(res.s);
    res.hasMix = v.find("mix") != nullptr;
    res.hasTemposync = v.find("temposync") || v.find("isTemposynced");
    return res;
}

void checkEnvelope(const scxt_value &v)
{
    int ev{0};
    if (!v.is_object() || !json::findIf(v, versionKey, ev) || ev <= 0)
        throw PresetError("This is not a Shortcircuit XT effect preset");
    if (ev > envelopeVersion)
        throw PresetError("This preset was saved by a newer version of Shortcircuit XT");
}

AnyLoaded read(const std::string &content)
{
    auto v = parse(content);
    checkEnvelope(v);
    if (auto p = v.find(procKey))
        return unstream<proc_t>(*p);
    if (auto b = v.find(busKey))
        return unstream<bus_t>(*b);
    throw PresetError("This preset holds no effect");
}

const LevelMap *mapFor(dproc::ProcessorType p, engine::AvailableBusEffects b)
{
    for (const auto &m : levelMaps())
        if (m.proc == p && m.bus == b)
            return &m;
    return nullptr;
}

std::string nameOf(const proc_t &s) { return dproc::getProcessorName(s.type); }
std::string nameOf(const bus_t &s) { return engine::getBusEffectDisplayName(s.type); }

template <typename A, typename B> [[noreturn]] void refuse(const A &preset, const B &slot)
{
    if ((int)slot.type == 0)
        throw PresetError("Choose an effect before loading a preset");
    throw PresetError("This preset is for " + nameOf(preset) + ", and this slot holds " +
                      nameOf(slot));
}

void apply(const Loaded<proc_t> &from, proc_t &to)
{
    if (from.s.type != to.type)
        refuse(from.s, to);
    to.floatParams = from.s.floatParams;
    to.intParams = from.s.intParams;
    to.deactivated = from.s.deactivated;
    to.isKeytracked = from.s.isKeytracked;
    to.streamingVersion = from.s.streamingVersion;
    if (from.hasTemposync)
        to.isTemposynced = from.s.isTemposynced;
    if (from.hasMix)
        to.mix = from.s.mix;
}

void apply(const Loaded<bus_t> &from, bus_t &to)
{
    if (from.s.type != to.type)
        refuse(from.s, to);
    to.params = from.s.params;
    to.deact = from.s.deact;
    to.streamingVersion = from.s.streamingVersion;
    if (from.hasTemposync)
        to.isTemposync = from.s.isTemposync;
}

void apply(const Loaded<proc_t> &from, bus_t &to)
{
    auto m = mapFor(from.s.type, to.type);
    if (!m)
        refuse(from.s, to);
    for (size_t i = 0; i < m->floats.size(); ++i)
    {
        to.params[m->floats[i]] = from.s.floatParams[i];
        to.deact[m->floats[i]] = from.s.deactivated[i];
    }
    for (size_t j = 0; j < m->ints.size(); ++j)
        to.params[m->ints[j]] = (float)from.s.intParams[j];
    if (from.hasMix && m->mix >= 0)
        to.params[m->mix] = from.s.mix;
    if (from.hasTemposync)
        to.isTemposync = from.s.isTemposynced;
}

void apply(const Loaded<bus_t> &from, proc_t &to)
{
    auto m = mapFor(to.type, from.s.type);
    if (!m)
        refuse(from.s, to);
    for (size_t i = 0; i < m->floats.size(); ++i)
    {
        to.floatParams[i] = from.s.params[m->floats[i]];
        to.deactivated[i] = from.s.deact[m->floats[i]];
    }
    for (size_t j = 0; j < m->ints.size(); ++j)
        to.intParams[j] = (int32_t)std::round(from.s.params[m->ints[j]]);
    if (m->mix >= 0)
        to.mix = from.s.params[m->mix];
    if (from.hasTemposync)
        to.isTemposynced = from.s.isTemposync;
    // a bus has no pitch, so its frequencies are absolute
    to.isKeytracked = false;
}

template <typename Storage> Result loadInto(const std::string &content, Storage &into)
{
    try
    {
        auto res = into;
        std::visit([&res](const auto &l) { apply(l, res); }, read(content));
        into = res;
        return {};
    }
    catch (const PresetError &e)
    {
        return {e.what()};
    }
    catch (const std::exception &e)
    {
        return {std::string("This preset can't be read: ") + e.what()};
    }
}

template <typename Type>
std::vector<fs::path> scan(const fs::path &root, Type type, const std::string &folder)
{
    std::vector<fs::path> res;
    std::error_code ec;
    for (auto it = fs::directory_iterator(root / fs::path(folder), ec);
         !ec && it != fs::directory_iterator(); it.increment(ec))
    {
        if (!extensionMatches(it->path(), extension))
            continue;
        std::ifstream f(it->path(), std::ios::binary);
        std::ostringstream oss;
        oss << f.rdbuf();

        std::conditional_t<std::is_same_v<Type, dproc::ProcessorType>, proc_t, bus_t> slot;
        slot.type = type;
        if (load(oss.str(), slot).ok())
            res.push_back(it->path());
    }
    std::sort(res.begin(), res.end(), [](const auto &a, const auto &b) {
        return strnatcasecmp(a.filename().u8string().c_str(), b.filename().u8string().c_str()) < 0;
    });
    return res;
}
} // namespace

std::string save(const proc_t &s)
{
    if (s.type == dproc::proct_none)
        return {};
    auto c = s;
    c.streamingVersion = dproc::getProcessorStreamingVersion(s.type);
    return wrap(procKey, c);
}

std::string save(const bus_t &s)
{
    if (s.type == engine::AvailableBusEffects::none)
        return {};
    auto c = s;
    c.streamingVersion = engine::getBusEffectStreamingVersion(s.type);
    return wrap(busKey, c);
}

Result load(const std::string &content, proc_t &into) { return loadInto(content, into); }
Result load(const std::string &content, bus_t &into) { return loadInto(content, into); }

Needed effectNeeded(const std::string &content)
{
    Needed res;
    try
    {
        std::visit(
            [&res](const auto &l) {
                res.name = nameOf(l.s);
                if constexpr (std::is_same_v<std::decay_t<decltype(l.s)>, proc_t>)
                    res.proc = l.s.type;
                else
                    res.bus = l.s.type;
            },
            read(content));
        for (const auto &m : levelMaps())
        {
            if (m.proc == res.proc)
                res.bus = m.bus;
            else if (m.bus == res.bus)
                res.proc = m.proc;
        }
    }
    catch (const PresetError &e)
    {
        res.error = e.what();
    }
    catch (const std::exception &e)
    {
        res.error = std::string("This preset can't be read: ") + e.what();
    }
    return res;
}

Result loadChangingType(const std::string &content, proc_t &into)
{
    auto need = effectNeeded(content);
    if (!need.ok())
        return {need.error};
    if (need.proc == dproc::proct_none)
        return {need.name + " only runs on parts and busses"};

    auto res = into;
    res.type = need.proc;
    res.mix = dproc::getProcessorDefaultMix(need.proc);
    res.floatParams.fill(0.f);
    res.intParams.fill(0);
    res.deactivated.fill(false);
    res.isTemposynced = false;
    res.streamingVersion = dproc::getProcessorStreamingVersion(need.proc);
    auto r = load(content, res);
    if (r.ok())
        into = res;
    return r;
}

std::string folderFor(dproc::ProcessorType t) { return dproc::getProcessorName(t); }
std::string folderFor(engine::AvailableBusEffects t)
{
    for (const auto &m : levelMaps())
        if (m.bus == t)
            return folderFor(m.proc);
    return engine::getBusEffectDisplayName(t);
}

std::vector<fs::path> userPresets(const fs::path &root, dproc::ProcessorType t)
{
    return scan(root, t, folderFor(t));
}
std::vector<fs::path> userPresets(const fs::path &root, engine::AvailableBusEffects t)
{
    return scan(root, t, folderFor(t));
}

const std::vector<LevelMap> &levelMaps()
{
    static const auto maps = []() {
        using abe = engine::AvailableBusEffects;
        std::vector<LevelMap> res{
            // reverb 1's shape is an int on the processor and sits second on the bus
            {dproc::proct_lifted_reverb1, abe::reverb1, {0, 2, 3, 4, 5, 6, 7, 8}, {1}, 9},
            {dproc::proct_lifted_reverb2, abe::reverb2, {0, 1, 2, 3, 4, 5, 6, 7}, {}, 9},
            {dproc::proct_lifted_delay, abe::delay, {0, 1, 2, 3, 4, 5, 6, 7}, {}, 10},
        };
        for (int i = 0; i <= engine::LastAvailableBusEffect; ++i)
        {
            auto b = (abe)i;
            if (!engine::isLiftedBusEffect(b))
                continue;
            LevelMap m;
            m.bus = b;
            m.proc = engine::getLiftedProcessorType(b);
            auto nf = dproc::getProcessorFloatParamCount(m.proc);
            for (int f = 0; f < nf; ++f)
                m.floats.push_back(f);
            for (int j = 0; j < dproc::getProcessorIntParamCount(m.proc); ++j)
                m.ints.push_back(nf + j);
            if (engine::getLiftedWithMix(b))
                m.mix = engine::LiftedProcessorEffect::mixSlot;
            res.push_back(m);
        }
        return res;
    }();
    return maps;
}

} // namespace scxt::browser::fx_presets
