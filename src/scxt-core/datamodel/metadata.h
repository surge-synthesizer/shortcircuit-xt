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

#ifndef SCXT_SRC_SCXT_CORE_DATAMODEL_METADATA_H
#define SCXT_SRC_SCXT_CORE_DATAMODEL_METADATA_H

#include <string>
#include <optional>

#include "sst/basic-blocks/params/ParamMetadata.h"
#include "sst/effects-shared/ParamFeatures.h"
#include "sst/basic-blocks/modulators/ADSREnvelope.h"

#include "datamodel/metadata_detail.h"

namespace scxt::datamodel
{
using pmd = sst::basic_blocks::params::ParamMetaData;

// mod targets that read their summed modulation as an event, so route depth plays no part
// sst-effects owns the low user bits for roles and flags; the host gets the ones above
static constexpr int hostFeatureShift{sst::effects_shared::param_features::flagShift +
                                      sst::effects_shared::param_features::flagBits};
static constexpr uint64_t isTriggerFeature{1ULL << hostFeatureShift};
static constexpr uint64_t isGateFeature{1ULL << (hostFeatureShift + 1)};
static_assert(((isTriggerFeature | isGateFeature) &
               sst::effects_shared::param_features::ownedMask) == 0,
              "trigger and gate bits must stay clear of the sst-effects feature bits");

// a trigger fires as its value moves up off zero; a gate is open above the threshold
static constexpr float gateOpenThreshold{0.001f};

inline pmd withIsTrigger(const pmd &p) { return p.withFeature(isTriggerFeature); }
inline pmd withIsGate(const pmd &p) { return p.withFeature(isGateFeature); }
inline bool isTrigger(const pmd &p) { return p.hasFeature(isTriggerFeature); }
inline bool isGate(const pmd &p) { return p.hasFeature(isGateFeature); }
inline bool isDepthIndependent(const pmd &p) { return isTrigger(p) || isGate(p); }

inline bool triggerFires(float prior, float current) { return prior <= 0.f && current > 0.f; }
inline bool gateOpen(float value) { return value > gateOpenThreshold; }

template <typename P, typename V>
const pmd &describeValue(const P &p, const V &l, bool realtime = false)
{
    auto pd = detail::offV(p, l);
    return detail::descFor<P>(p, pd, realtime);
}
} // namespace scxt::datamodel

#endif // __SCXT_PARAMETER_H
