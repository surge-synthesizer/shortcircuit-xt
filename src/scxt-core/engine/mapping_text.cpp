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

#include "mapping_text.h"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <regex>
#include <vector>

#include "datamodel/metadata.h"
#include "zone.h"

namespace scxt::engine::mapping_text
{
namespace
{
// the tokens, or nothing if anything but separators sits between them
std::optional<std::vector<std::string>> tokens(const std::string &s, const std::regex &re)
{
    std::vector<std::string> res;
    auto isSeparator = [](char c) { return c == ' ' || c == '\t' || c == '-' || c == ','; };
    size_t pos{0};
    for (auto it = std::sregex_iterator(s.begin(), s.end(), re); it != std::sregex_iterator(); ++it)
    {
        auto gap = s.substr(pos, it->position() - pos);
        if (!std::all_of(gap.begin(), gap.end(), isSeparator))
            return std::nullopt;
        res.push_back(it->str());
        pos = it->position() + it->length();
    }
    auto tail = s.substr(pos);
    if (!std::all_of(tail.begin(), tail.end(), isSeparator))
        return std::nullopt;
    return res;
}

std::optional<int16_t> number(const std::string &t, int lo, int hi)
{
    if (t.empty() || t.size() > 3)
        return std::nullopt;
    auto v = std::stoi(t);
    if (v < lo || v > hi)
        return std::nullopt;
    return (int16_t)v;
}

std::optional<int16_t> keyToken(std::string t)
{
    if (t.empty())
        return std::nullopt;
    if (std::isdigit((unsigned char)t[0]))
        return number(t, 0, 127);

    t[0] = (char)std::toupper((unsigned char)t[0]);
    std::string err;
    auto v = datamodel::pmd().asMIDINote().valueFromString(t, err);
    if (!v.has_value())
        return std::nullopt;
    auto k = (int)std::round(*v);
    if (k < 0 || k > 127)
        return std::nullopt;
    return (int16_t)k;
}

const std::regex &keyRegex()
{
    static const std::regex re("[A-Ga-g][#b]?-?[0-9]+|[0-9]+");
    return re;
}

std::optional<std::pair<int16_t, int16_t>> ordered(std::optional<int16_t> a,
                                                   std::optional<int16_t> b)
{
    if (!a.has_value() || !b.has_value())
        return std::nullopt;
    return std::make_pair(std::min(*a, *b), std::max(*a, *b));
}
} // namespace

std::string keyName(int key)
{
    return datamodel::pmd().asMIDINote().valueToString(key).value_or(std::to_string(key));
}

std::optional<int16_t> parseKey(const std::string &s)
{
    auto t = tokens(s, keyRegex());
    if (!t.has_value() || t->size() != 1)
        return std::nullopt;
    return keyToken((*t)[0]);
}

std::optional<std::pair<int16_t, int16_t>> parseKeyRange(const std::string &s)
{
    auto t = tokens(s, keyRegex());
    if (!t.has_value() || t->empty() || t->size() > 2)
        return std::nullopt;
    auto a = keyToken(t->front());
    return ordered(a, t->size() == 2 ? keyToken(t->back()) : a);
}

std::optional<std::pair<int16_t, int16_t>> parseVelocityRange(const std::string &s)
{
    static const std::regex re("[0-9]+");
    auto t = tokens(s, re);
    if (!t.has_value() || t->empty() || t->size() > 2)
        return std::nullopt;
    auto lo = VelocityRange::lowestVelocity, hi = VelocityRange::highestVelocity;
    auto a = number(t->front(), lo, hi);
    return ordered(a, t->size() == 2 ? number(t->back(), lo, hi) : a);
}

std::optional<int16_t> parseVelocity(const std::string &s)
{
    auto r = parseVelocityRange(s);
    if (!r.has_value() || r->first != r->second)
        return std::nullopt;
    return r->first;
}

Bounds withBound(const Bounds &b, Bound which, int16_t v)
{
    auto res = b;
    switch (which)
    {
    case Bound::KEY_START:
        res.kr.keyStart = v;
        res.kr.keyEnd = std::max(res.kr.keyEnd, v);
        break;
    case Bound::KEY_END:
        res.kr.keyEnd = v;
        res.kr.keyStart = std::min(res.kr.keyStart, v);
        break;
    case Bound::ROOT:
        res.rootKey = v;
        break;
    case Bound::VEL_START:
        res.vr.velStart = v;
        res.vr.velEnd = std::max(res.vr.velEnd, v);
        break;
    case Bound::VEL_END:
        res.vr.velEnd = v;
        res.vr.velStart = std::min(res.vr.velStart, v);
        break;
    }
    return res;
}

std::vector<std::pair<std::ptrdiff_t, int16_t>> boundWrites(const Bounds &from, const Bounds &toIn)
{
    Zone::ZoneMappingData m{};
    std::vector<std::pair<std::ptrdiff_t, int16_t>> res;
    auto put = [&m, &res](const int16_t &field, int16_t was, int16_t now) {
        if (was != now)
            res.emplace_back((const uint8_t *)&field - (const uint8_t *)&m, now);
    };

    // fades shrink to fit a narrower range, and go first so they never overhang it
    auto to = toIn;
    auto fit = [](int16_t &fs, int16_t &fe, int width) {
        width = std::max(width, 0);
        fs = (int16_t)std::min<int>(fs, width);
        fe = (int16_t)std::min<int>(fe, width - fs);
    };
    fit(to.kr.fadeStart, to.kr.fadeEnd, to.kr.keyEnd - to.kr.keyStart);
    fit(to.vr.fadeStart, to.vr.fadeEnd, to.vr.velEnd - to.vr.velStart);

    auto &mk = m.keyboardRange;
    auto &mv = m.velocityRange;
    put(mk.fadeStart, from.kr.fadeStart, to.kr.fadeStart);
    put(mk.fadeEnd, from.kr.fadeEnd, to.kr.fadeEnd);
    put(mv.fadeStart, from.vr.fadeStart, to.vr.fadeStart);
    put(mv.fadeEnd, from.vr.fadeEnd, to.vr.fadeEnd);

    if (to.kr.keyStart > from.kr.keyEnd)
    {
        put(mk.keyEnd, from.kr.keyEnd, to.kr.keyEnd);
        put(mk.keyStart, from.kr.keyStart, to.kr.keyStart);
    }
    else
    {
        put(mk.keyStart, from.kr.keyStart, to.kr.keyStart);
        put(mk.keyEnd, from.kr.keyEnd, to.kr.keyEnd);
    }

    if (to.vr.velStart > from.vr.velEnd)
    {
        put(mv.velEnd, from.vr.velEnd, to.vr.velEnd);
        put(mv.velStart, from.vr.velStart, to.vr.velStart);
    }
    else
    {
        put(mv.velStart, from.vr.velStart, to.vr.velStart);
        put(mv.velEnd, from.vr.velEnd, to.vr.velEnd);
    }

    put(m.rootKey, from.rootKey, to.rootKey);
    return res;
}
} // namespace scxt::engine::mapping_text
