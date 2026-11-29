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

#include "automap.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <regex>
#include <set>

#include "configuration.h"
#include "engine/engine.h"
#include "engine/patch.h"
#include "engine/part.h"
#include "engine/group.h"
#include "engine/zone.h"
#include "sample/sample_manager.h"

namespace scxt::engine::automap
{
const char *delimiterLabel(int index)
{
    static constexpr const char *labels[numDelimiters]{"Space", "-",   "_",   ",",
                                                       ".",     "( )", "[ ]", "{ }"};
    if (index < 0 || index >= numDelimiters)
        return "";
    return labels[index];
}

const char *roleName(TokenRole r)
{
    switch (r)
    {
    case TokenRole::IGNORED:
        return "Ignore";
    case TokenRole::SINGLE_KEY:
        return "Single Key";
    case TokenRole::ROOT_KEY:
        return "Root Key";
    case TokenRole::ROOT_KEY_SPREAD:
        return "Root Key, Spread";
    case TokenRole::LOW_KEY:
        return "Low Key";
    case TokenRole::HIGH_KEY:
        return "High Key";
    case TokenRole::LOW_VELOCITY:
        return "Low Velocity";
    case TokenRole::HIGH_VELOCITY:
        return "High Velocity";
    case TokenRole::VELOCITY_LAYER:
        return "Velocity Layer";
    case TokenRole::VARIANT:
        return "Variant";
    case TokenRole::GROUP_NAME:
        return "Group Name";
    case TokenRole::NUM_ROLES:
        break;
    }
    return "";
}

std::string sampleStem(const std::string &filename)
{
    auto p = filename.find_last_of('.');
    // a leading dot is a hidden file, not an extension
    if (p == std::string::npos || p == 0)
        return filename;
    auto ext = filename.substr(p + 1);
    if (ext.empty() || ext.size() > 5 ||
        !std::all_of(ext.begin(), ext.end(), [](unsigned char c) { return std::isalnum(c); }))
        return filename;
    return filename.substr(0, p);
}

namespace
{
std::string lower(std::string s)
{
    std::transform(s.begin(), s.end(), s.begin(),
                   [](unsigned char c) { return (char)std::tolower(c); });
    return s;
}

bool isDelimiter(char c, uint32_t d)
{
    switch (c)
    {
    case ' ':
    case '\t':
        return d & SPACE;
    case '-':
        return d & DASH;
    case '_':
        return d & UNDERSCORE;
    case ',':
        return d & COMMA;
    case '.':
        return d & DOT;
    case '(':
    case ')':
        return d & PARENS;
    case '[':
    case ']':
        return d & BRACKETS;
    case '{':
    case '}':
        return d & BRACES;
    default:
        return false;
    }
}

bool isNoteStem(const std::string &t)
{
    if (t.empty() || t.size() > 2)
        return false;
    auto c = std::tolower((unsigned char)t[0]);
    if (c < 'a' || c > 'g')
        return false;
    return t.size() == 1 || t[1] == '#' || t[1] == 'b';
}

struct Tokenizer
{
    const Config &cfg;
    std::optional<std::regex> re;
    std::string error;

    Tokenizer(const Config &c) : cfg(c)
    {
        if (cfg.regex.empty())
            return;
        try
        {
            re = std::regex(cfg.regex, std::regex::ECMAScript);
        }
        catch (const std::regex_error &e)
        {
            error = std::string("Invalid regex: ") + e.what();
        }
    }

    Tokens operator()(const std::string &name) const
    {
        Tokens res;
        if (!error.empty())
        {
            res.error = error;
            return res;
        }
        if (re.has_value())
        {
            std::smatch m;
            if (!std::regex_search(name, m, *re))
            {
                res.error = "Regex does not match";
                return res;
            }
            if (m.size() == 1)
                res.tokens.push_back(m[0].str());
            for (size_t i = 1; i < m.size(); ++i)
                res.tokens.push_back(m[i].str());
            return res;
        }

        std::string cur;
        for (size_t i = 0; i < name.size(); ++i)
        {
            auto c = name[i];
            // C-1 is a note, not C then 1
            auto negativeOctave = c == '-' && isNoteStem(cur) && i + 1 < name.size() &&
                                  std::isdigit((unsigned char)name[i + 1]);
            if (isDelimiter(c, cfg.delimiters) && !negativeOctave)
            {
                if (!cur.empty())
                    res.tokens.push_back(cur);
                cur.clear();
            }
            else
            {
                cur += c;
            }
        }
        if (!cur.empty())
            res.tokens.push_back(cur);
        return res;
    }
};

// dynamics, then numbers, then plain text, which ranks a whole column consistently
std::map<std::string, int> rankValues(const std::set<std::string> &values)
{
    std::vector<std::string> v(values.begin(), values.end());
    auto allOf = [&v](auto f) { return std::all_of(v.begin(), v.end(), f); };
    if (allOf([](const auto &s) { return dynamicsRank(s).has_value(); }))
    {
        std::stable_sort(v.begin(), v.end(), [](const auto &a, const auto &b) {
            return *dynamicsRank(a) < *dynamicsRank(b);
        });
    }
    else if (allOf([](const auto &s) { return parseTrailingNumber(s).has_value(); }))
    {
        std::stable_sort(v.begin(), v.end(), [](const auto &a, const auto &b) {
            return *parseTrailingNumber(a) < *parseTrailingNumber(b);
        });
    }
    else
    {
        std::stable_sort(v.begin(), v.end(),
                         [](const auto &a, const auto &b) { return lower(a) < lower(b); });
    }
    std::map<std::string, int> res;
    int r{0};
    for (const auto &s : v)
    {
        if (res.find(s) == res.end())
            res[s] = r++;
    }
    return res;
}

bool isVariantLike(const std::string &t)
{
    auto l = lower(t);
    for (auto pfx : {"rr", "rnd", "rob", "var", "take", "seq"})
    {
        auto n = std::string(pfx);
        if (l.size() > n.size() && l.compare(0, n.size(), n) == 0 &&
            std::all_of(l.begin() + n.size(), l.end(),
                        [](unsigned char c) { return std::isdigit(c); }))
            return true;
    }
    return false;
}

bool isVelocityLike(const std::string &t)
{
    if (dynamicsRank(t).has_value())
        return true;
    auto l = lower(t);
    for (auto pfx : {"velocity", "vel", "vl", "v", "l", "layer"})
    {
        auto n = std::string(pfx);
        if (l.size() > n.size() && l.compare(0, n.size(), n) == 0 &&
            std::all_of(l.begin() + n.size(), l.end(),
                        [](unsigned char c) { return std::isdigit(c); }))
            return true;
    }
    return false;
}

std::pair<int16_t, int16_t> velocityLayer(int rank, int count)
{
    // the band ends a drop velocity split uses, so both read alike
    using vr = VelocityRange;
    auto endOf = [count](int i) {
        if (i < 0)
            return 0;
        if (i >= count - 1)
            return (int)vr::highestVelocity;
        return std::clamp((int)std::round(127.0 * (i + 1) / count), 1, 127);
    };
    auto hi = endOf(rank);
    auto lo = std::min(std::max(endOf(rank - 1) + 1, (int)vr::lowestVelocity), hi);
    return {(int16_t)lo, (int16_t)hi};
}
} // namespace

Tokens tokenize(const std::string &name, const Config &cfg) { return Tokenizer(cfg)(name); }

std::vector<Tokens> tokenizeAll(const std::vector<Source> &sources, const Config &cfg)
{
    Tokenizer tz(cfg);
    std::vector<Tokens> res;
    res.reserve(sources.size());
    for (const auto &s : sources)
        res.push_back(tz(s.sampleName));
    return res;
}

std::optional<int> parseNoteName(const std::string &token, int octaveOffset)
{
    static constexpr int pitchClass[7]{9, 11, 0, 2, 4, 5, 7}; // a..g
    if (token.size() < 2)
        return std::nullopt;
    auto c = std::tolower((unsigned char)token[0]);
    if (c < 'a' || c > 'g')
        return std::nullopt;
    size_t i{1};
    int acc{0};
    if (token[i] == '#')
    {
        acc = 1;
        ++i;
    }
    else if (token[i] == 'b' && i + 1 < token.size() &&
             (token[i + 1] == '-' || std::isdigit((unsigned char)token[i + 1])))
    {
        acc = -1;
        ++i;
    }
    bool neg{false};
    if (i < token.size() && token[i] == '-')
    {
        neg = true;
        ++i;
    }
    if (i >= token.size() || token.size() - i > 2)
        return std::nullopt;
    int oct{0};
    for (; i < token.size(); ++i)
    {
        if (!std::isdigit((unsigned char)token[i]))
            return std::nullopt;
        oct = oct * 10 + (token[i] - '0');
    }
    if (neg)
        oct = -oct;
    auto res = pitchClass[c - 'a'] + acc + (oct + 1 - octaveOffset) * 12;
    if (res < 0 || res > 127)
        return std::nullopt;
    return res;
}

std::optional<int> parseTrailingNumber(const std::string &token)
{
    if (token.empty() || !std::isdigit((unsigned char)token.back()))
        return std::nullopt;
    auto s = token.size();
    while (s > 0 && std::isdigit((unsigned char)token[s - 1]))
        --s;
    if (std::any_of(token.begin(), token.begin() + s,
                    [](unsigned char c) { return std::isdigit(c); }))
        return std::nullopt;
    if (token.size() - s > 6)
        return std::nullopt;
    return std::stoi(token.substr(s));
}

std::optional<int> parseKey(const std::string &token, int octaveOffset)
{
    if (auto n = parseNoteName(token, octaveOffset))
        return n;
    auto n = parseTrailingNumber(token);
    if (n.has_value() && *n >= 0 && *n <= 127)
        return n;
    return std::nullopt;
}

std::optional<int> dynamicsRank(const std::string &token)
{
    // a bare m sits between mp and mf
    static constexpr const char *dyn[]{"ppp", "pp", "p", "mp", "m", "mf", "f", "ff", "fff"};
    auto l = lower(token);
    for (int i = 0; i < (int)std::size(dyn); ++i)
        if (l == dyn[i])
            return i;
    return std::nullopt;
}

std::vector<TokenRole> guessRoles(const std::vector<Source> &sources, const Config &cfg)
{
    Tokenizer tz(cfg);
    std::vector<std::vector<std::string>> toks;
    size_t width{0};
    for (const auto &s : sources)
    {
        auto t = tz(s.sampleName);
        width = std::max(width, t.tokens.size());
        toks.push_back(std::move(t.tokens));
    }

    // a stray sample or two should not hide what a column is
    auto mostly = [](size_t hit, size_t of) { return of > 0 && hit * 4 >= of * 3; };

    std::vector<TokenRole> res(width, TokenRole::IGNORED);
    std::vector<size_t> keyColumns;
    for (size_t p = 0; p < width; ++p)
    {
        std::set<std::string> vals;
        size_t n{0}, notes{0}, vel{0}, variant{0};
        for (const auto &t : toks)
        {
            if (p >= t.size())
                continue;
            n++;
            vals.insert(t[p]);
            notes += parseNoteName(t[p], cfg.octaveOffset).has_value();
            vel += isVelocityLike(t[p]);
            variant += isVariantLike(t[p]);
        }
        if (vals.size() < 2)
            continue;
        if (mostly(notes, n))
            keyColumns.push_back(p);
        else if (mostly(variant, n))
            res[p] = TokenRole::VARIANT;
        else if (mostly(vel, n))
            res[p] = TokenRole::VELOCITY_LAYER;
    }

    // which ordering of the key columns keeps every root inside its range
    auto fits = [&](size_t lo, size_t hi, std::optional<size_t> root) {
        for (const auto &t : toks)
        {
            auto key = [&t, &cfg](size_t p) -> std::optional<int> {
                return p < t.size() ? parseNoteName(t[p], cfg.octaveOffset) : std::nullopt;
            };
            auto l = key(lo), h = key(hi);
            if (!l || !h)
                continue;
            if (*l > *h)
                return false;
            if (root)
            {
                auto r = key(*root);
                if (r && (*r < *l || *r > *h))
                    return false;
            }
        }
        return true;
    };

    const auto &k = keyColumns;
    switch (k.size())
    {
    case 0:
        break;
    case 2:
        if (fits(k[0], k[1], std::nullopt))
        {
            res[k[0]] = TokenRole::LOW_KEY;
            res[k[1]] = TokenRole::HIGH_KEY;
        }
        else
        {
            res[k[0]] = TokenRole::HIGH_KEY;
            res[k[1]] = TokenRole::LOW_KEY;
        }
        break;
    case 3:
    {
        // lo hi root, root lo hi, then lo root hi
        std::array<std::array<size_t, 3>, 3> orders{
            {{k[0], k[1], k[2]}, {k[1], k[2], k[0]}, {k[0], k[2], k[1]}}};
        auto o = orders[0];
        for (const auto &c : orders)
        {
            if (fits(c[0], c[1], c[2]))
            {
                o = c;
                break;
            }
        }
        res[o[0]] = TokenRole::LOW_KEY;
        res[o[1]] = TokenRole::HIGH_KEY;
        res[o[2]] = TokenRole::ROOT_KEY;
    }
    break;
    default:
        res[k[0]] = TokenRole::ROOT_KEY_SPREAD;
        break;
    }
    return res;
}

Result compute(const std::vector<Source> &sources, const Config &cfg)
{
    Result res;
    Tokenizer tz(cfg);
    if (!tz.error.empty())
    {
        res.error = tz.error;
        return res;
    }

    std::vector<Tokens> toks;
    for (const auto &s : sources)
        toks.push_back(tz(s.sampleName));

    auto roleAt = [&cfg](size_t p) {
        return p < cfg.roles.size() ? cfg.roles[p] : TokenRole::IGNORED;
    };
    auto hasRole = [&cfg](TokenRole r) {
        return std::find(cfg.roles.begin(), cfg.roles.end(), r) != cfg.roles.end();
    };

    std::map<size_t, std::map<std::string, int>> ranks;
    for (size_t p = 0; p < cfg.roles.size(); ++p)
    {
        auto r = cfg.roles[p];
        if (r != TokenRole::VELOCITY_LAYER && r != TokenRole::VARIANT)
            continue;
        std::set<std::string> vals;
        for (const auto &t : toks)
            if (p < t.tokens.size())
                vals.insert(t.tokens[p]);
        ranks[p] = rankValues(vals);
    }

    struct Partial
    {
        ResultZone z;
        bool spreadable{false};
        int variantRank{0};
        std::string mergeKey;
    };
    std::vector<Partial> parts(sources.size());

    for (size_t si = 0; si < sources.size(); ++si)
    {
        const auto &s = sources[si];
        auto &pz = parts[si];
        auto &z = pz.z;
        z.sources = {si};
        z.rootKey = s.rootKey;
        z.keyStart = s.keyStart;
        z.keyEnd = s.keyEnd;
        z.velStart = s.velStart;
        z.velEnd = s.velEnd;

        const auto &t = toks[si];
        if (!t.error.empty())
        {
            z.problems.push_back(t.error);
            pz.mergeKey = "\x01" + std::to_string(si);
            continue;
        }

        auto key = [&](size_t p, auto onKey) {
            const auto &tk = t.tokens[p];
            if (auto k = parseKey(tk, cfg.octaveOffset))
                onKey((int16_t)*k);
            else
                z.problems.push_back("'" + tk + "' is not a key");
        };
        auto vel = [&](size_t p, auto onVel) {
            const auto &tk = t.tokens[p];
            if (auto v = parseTrailingNumber(tk); v.has_value() && *v >= 0 && *v <= 127)
                onVel((int16_t)std::max(*v, (int)VelocityRange::lowestVelocity));
            else
                z.problems.push_back("'" + tk + "' is not a velocity");
        };

        // single key first so an explicit low, high or root can refine it
        std::vector<size_t> order;
        for (size_t p = 0; p < cfg.roles.size(); ++p)
            if (cfg.roles[p] == TokenRole::SINGLE_KEY)
                order.push_back(p);
        for (size_t p = 0; p < cfg.roles.size(); ++p)
            if (cfg.roles[p] != TokenRole::SINGLE_KEY && cfg.roles[p] != TokenRole::IGNORED)
                order.push_back(p);

        for (auto p : order)
        {
            auto role = roleAt(p);
            if (p >= t.tokens.size())
            {
                z.problems.push_back(std::string("no token for ") + roleName(role));
                continue;
            }
            const auto &tk = t.tokens[p];
            switch (role)
            {
            case TokenRole::SINGLE_KEY:
                key(p, [&z](int16_t k) { z.rootKey = z.keyStart = z.keyEnd = k; });
                break;
            case TokenRole::ROOT_KEY:
                key(p, [&z](int16_t k) { z.rootKey = k; });
                break;
            case TokenRole::ROOT_KEY_SPREAD:
                key(p, [&z, &pz](int16_t k) {
                    z.rootKey = k;
                    pz.spreadable = true;
                });
                break;
            case TokenRole::LOW_KEY:
                key(p, [&z](int16_t k) { z.keyStart = k; });
                break;
            case TokenRole::HIGH_KEY:
                key(p, [&z](int16_t k) { z.keyEnd = k; });
                break;
            case TokenRole::LOW_VELOCITY:
                vel(p, [&z](int16_t v) { z.velStart = v; });
                break;
            case TokenRole::HIGH_VELOCITY:
                vel(p, [&z](int16_t v) { z.velEnd = v; });
                break;
            case TokenRole::VELOCITY_LAYER:
            {
                const auto &rk = ranks[p];
                auto [lo, hi] = velocityLayer(rk.at(tk), (int)rk.size());
                z.velStart = lo;
                z.velEnd = hi;
            }
            break;
            case TokenRole::VARIANT:
                pz.variantRank = ranks[p].at(tk);
                break;
            case TokenRole::GROUP_NAME:
                z.groupName = tk;
                break;
            case TokenRole::IGNORED:
            case TokenRole::NUM_ROLES:
                break;
            }
        }

        // zones meet as variants when everything but the variant token agrees
        auto &mk = pz.mergeKey;
        mk = std::to_string(s.address.part) + "\x1f";
        if (hasRole(TokenRole::GROUP_NAME))
            mk += "n" + z.groupName;
        else
            mk += "g" + std::to_string(s.address.group);
        for (size_t p = 0; p < cfg.roles.size() && p < t.tokens.size(); ++p)
        {
            auto r = cfg.roles[p];
            if (r != TokenRole::IGNORED && r != TokenRole::VARIANT && r != TokenRole::GROUP_NAME)
                mk += "\x1f" + t.tokens[p];
        }
        if (!hasRole(TokenRole::VARIANT))
            mk += "\x01" + std::to_string(si);
    }

    // first appearance order keeps the table in the order the sources came
    std::vector<std::string> keyOrder;
    std::map<std::string, std::vector<size_t>> byKey;
    for (size_t si = 0; si < parts.size(); ++si)
    {
        auto &v = byKey[parts[si].mergeKey];
        if (v.empty())
            keyOrder.push_back(parts[si].mergeKey);
        v.push_back(si);
    }

    std::vector<bool> spreadable;
    for (const auto &k : keyOrder)
    {
        auto members = byKey[k];
        std::stable_sort(members.begin(), members.end(), [&parts](auto a, auto b) {
            return parts[a].variantRank < parts[b].variantRank;
        });
        auto z = parts[members[0]].z;
        z.sources = members;
        for (size_t i = 1; i < members.size(); ++i)
        {
            for (const auto &pr : parts[members[i]].z.problems)
                z.problems.push_back(sources[members[i]].sampleName + ": " + pr);
        }
        if (members.size() > maxVariantsPerZone)
            z.problems.push_back(std::to_string(members.size()) + " variants; at most " +
                                 std::to_string(maxVariantsPerZone) + " fit");
        if (members.size() > 1)
        {
            for (auto m : members)
                if (sources[m].variantCount > 1)
                    z.problems.push_back(sources[m].sampleName + " already has " +
                                         std::to_string(sources[m].variantCount) + " variants");
        }
        spreadable.push_back(parts[members[0]].spreadable);
        res.zones.push_back(std::move(z));
    }

    // each group and velocity layer spreads across the keyboard on its own
    if (hasRole(TokenRole::ROOT_KEY_SPREAD))
    {
        std::map<std::string, std::vector<size_t>> lanes;
        for (size_t i = 0; i < res.zones.size(); ++i)
        {
            if (!spreadable[i])
                continue;
            const auto &z = res.zones[i];
            const auto &lead = sources[z.sources[0]];
            auto lk = std::to_string(lead.address.part) + "\x1f" +
                      (z.groupName.empty() ? "g" + std::to_string(lead.address.group)
                                           : "n" + z.groupName) +
                      "\x1f" + std::to_string(z.velStart) + "\x1f" + std::to_string(z.velEnd);
            lanes[lk].push_back(i);
        }
        for (auto &[lk, idx] : lanes)
        {
            std::vector<int16_t> roots;
            for (auto i : idx)
                roots.push_back(res.zones[i].rootKey);
            std::sort(roots.begin(), roots.end());
            roots.erase(std::unique(roots.begin(), roots.end()), roots.end());
            for (auto i : idx)
            {
                auto &z = res.zones[i];
                auto j = std::lower_bound(roots.begin(), roots.end(), z.rootKey) - roots.begin();
                // a key midway between two roots goes to the upper one
                auto lastBelow = [](int lo, int hi) { return (int16_t)((lo + hi - 1) / 2); };
                z.keyStart = j == 0 ? 0 : (int16_t)(lastBelow(roots[j - 1], roots[j]) + 1);
                z.keyEnd = j + 1 == (long)roots.size() ? 127 : lastBelow(roots[j], roots[j + 1]);
            }
        }
    }

    for (auto &z : res.zones)
    {
        if (z.keyStart > z.keyEnd)
            z.problems.push_back("low key above high key");
        if (z.velStart > z.velEnd)
            z.problems.push_back("low velocity above high velocity");
    }

    // group by group in first-seen order, then up the keyboard and velocity
    std::map<std::string, size_t> groupOrder;
    auto groupKey = [&sources](const ResultZone &z) {
        const auto &lead = sources[z.sources[0]];
        return std::to_string(lead.address.part) + "\x1f" +
               (z.groupName.empty() ? "g" + std::to_string(lead.address.group) : "n" + z.groupName);
    };
    for (const auto &z : res.zones)
        groupOrder.emplace(groupKey(z), groupOrder.size());
    std::stable_sort(res.zones.begin(), res.zones.end(),
                     [&groupOrder, &groupKey](const auto &a, const auto &b) {
                         auto ga = groupOrder[groupKey(a)], gb = groupOrder[groupKey(b)];
                         if (ga != gb)
                             return ga < gb;
                         if (a.keyStart != b.keyStart)
                             return a.keyStart < b.keyStart;
                         return a.velStart < b.velStart;
                     });
    return res;
}

std::vector<Source> collectSources(const Engine &e, const std::vector<ZoneAddress> &addresses)
{
    std::vector<ZoneAddress> zones;
    for (const auto &a : addresses)
    {
        if (a.zone >= 0)
        {
            if (a.isIn(e))
                zones.push_back(a);
            continue;
        }
        if (a.group < 0 || !a.isInPartGroup(e))
            continue;
        const auto &grp = e.getPatch()->getPart(a.part)->getGroup(a.group);
        for (int z = 0; z < (int)grp->getZones().size(); ++z)
            zones.emplace_back(a.part, a.group, z);
    }
    std::sort(zones.begin(), zones.end());
    zones.erase(std::unique(zones.begin(), zones.end()), zones.end());

    std::vector<Source> res;
    for (const auto &a : zones)
    {
        const auto &grp = e.getPatch()->getPart(a.part)->getGroup(a.group);
        const auto &zn = grp->getZone(a.zone);
        Source s;
        s.address = a;
        s.zoneName = zn->getName();
        s.groupName = grp->getName();
        const auto &vars = zn->variantData.variants;
        s.variantCount = (int32_t)std::count_if(vars.begin(), vars.end(),
                                                [](const auto &v) { return v.active; });
        if (vars[0].active)
        {
            auto smp = e.getSampleManager()->getSample(vars[0].sampleID);
            if (smp && !smp->getPath().empty())
                s.sampleName = sampleStem(smp->getPath().filename().u8string());
            else if (smp)
                s.sampleName = smp->getDisplayName();
        }
        if (s.sampleName.empty())
            s.sampleName = s.zoneName;
        const auto &m = zn->mapping;
        s.rootKey = m.rootKey;
        s.keyStart = m.keyboardRange.keyStart;
        s.keyEnd = m.keyboardRange.keyEnd;
        s.velStart = m.velocityRange.velStart;
        s.velEnd = m.velocityRange.velEnd;
        res.push_back(std::move(s));
    }
    return res;
}
} // namespace scxt::engine::automap
