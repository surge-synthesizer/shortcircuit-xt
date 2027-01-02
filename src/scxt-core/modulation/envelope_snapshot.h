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

#ifndef SCXT_SRC_SCXT_CORE_MODULATION_ENVELOPE_SNAPSHOT_H
#define SCXT_SRC_SCXT_CORE_MODULATION_ENVELOPE_SNAPSHOT_H

#include <algorithm>
#include <cstdint>
#include <iterator>

namespace scxt::modulation
{
// where an envelope had got to, so the one on a replacement voice can carry on from there
struct EnvelopeSnapshot
{
    bool valid{false};
    int32_t stage{0};
    float phase{0.f}, level{0.f};
    float attackStart{0.f}, releaseStart{0.f}, delayLevel{0.f};

    template <typename Env> void takeFrom(const Env &e)
    {
        valid = true;
        stage = (int32_t)e.stage;
        phase = e.phase;
        level = e.outBlock0;
        attackStart = e.attackStartValue;
        releaseStart = e.releaseStartValue;
        delayLevel = e.delayValue;
    }

    // the two oversampling rates share stages and normalized phase, so either can take it
    template <typename Env> void applyTo(Env &e) const
    {
        e.stage = (typename Env::Stage)stage;
        e.phase = phase;
        e.outBlock0 = level;
        e.attackStartValue = attackStart;
        e.releaseStartValue = releaseStart;
        e.delayValue = delayLevel;
        // a release before the first block reads its start level from here
        std::fill(std::begin(e.outputCache), std::end(e.outputCache), level);
    }
};
} // namespace scxt::modulation

#endif
