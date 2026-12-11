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

#include "infrastructure/filesystem_casesupport.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

namespace scxt::infrastructure
{

namespace
{
// utf-8 multibyte sequences only use bytes >= 0x80, so folding A-Z alone never touches them
constexpr char asciiLower(char c) { return (c >= 'A' && c <= 'Z') ? char(c - 'A' + 'a') : c; }

bool asciiCaseInsensitiveEquals(std::string_view a, std::string_view b)
{
    if (a.size() != b.size())
        return false;
    for (size_t i = 0; i < a.size(); ++i)
        if (asciiLower(a[i]) != asciiLower(b[i]))
            return false;
    return true;
}

std::optional<fs::path> walkFrom(const fs::path &dir, const std::vector<fs::path> &comps,
                                 size_t idx)
{
    if (idx == comps.size())
        return dir;

    auto want = comps[idx].u8string();
    if (want == "." || want == "..")
        return walkFrom(dir / comps[idx], comps, idx + 1);

    std::error_code ec;
    auto scanDir = dir.empty() ? fs::path(".") : dir;
    std::vector<fs::path> cands;
    bool haveExact{false};
    for (auto it = fs::directory_iterator(scanDir, ec); !ec && it != fs::directory_iterator();
         it.increment(ec))
    {
        auto name = it->path().filename();
        auto n = name.u8string();
        if (n == want)
        {
            cands.insert(cands.begin(), name);
            haveExact = true;
        }
        else if (asciiCaseInsensitiveEquals(n, want))
        {
            cands.push_back(name);
        }
    }
    // directory order is unspecified
    std::sort(cands.begin() + (haveExact ? 1 : 0), cands.end());

    for (const auto &c : cands)
        if (auto r = walkFrom(dir / c, comps, idx + 1))
            return r;
    return std::nullopt;
}
} // namespace

std::optional<fs::path> caseInsensitiveResolve(const fs::path &p)
{
    std::error_code ec;
    if (fs::exists(p, ec))
        return p;

    // iterators from two relative_path() temporaries never meet
    auto rel = p.relative_path();
    std::vector<fs::path> comps;
    for (const auto &c : rel)
        if (!c.empty())
            comps.push_back(c);
    if (comps.empty())
        return std::nullopt;
    return walkFrom(p.root_path(), comps, 0);
}

} // namespace scxt::infrastructure
