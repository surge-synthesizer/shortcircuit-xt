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

#include "VoiceFxLayouts.h"

#include <unordered_map>

#include "sst/waveshapers/WaveshaperConfiguration.h"
#include "app/SCXTEditor.h"

namespace scxt::ui::app::shared
{
namespace dproc = scxt::dsp::processor;

std::optional<std::string> voiceFxLayoutPath(dproc::ProcessorType t)
{
    static const std::unordered_map<dproc::ProcessorType, std::string> paths{
        {dproc::proct_VemberClassic, "voicefx-layouts/filters/vember-classic.json"},
        {dproc::proct_K35, "voicefx-layouts/filters/k35.json"},
        {dproc::proct_obx4, "voicefx-layouts/filters/obxd-4pole.json"},
        {dproc::proct_obxpander, "voicefx-layouts/filters/obxd-Xpander.json"},
        {dproc::proct_diodeladder, "voicefx-layouts/filters/linear-ladder.json"},
        {dproc::proct_cutoffwarp, "voicefx-layouts/filters/warp.json"},
        {dproc::proct_reswarp, "voicefx-layouts/filters/warp.json"},
        {dproc::proct_vintageladder, "voicefx-layouts/filters/vintage-ladder.json"},
        {dproc::proct_tripole, "voicefx-layouts/filters/tripole.json"},
        {dproc::proct_snhfilter, "voicefx-layouts/filters/sample-and-hold.json"},
        {dproc::proct_CytomicSVF, "voicefx-layouts/filters/fast-svf.json"},
        {dproc::proct_CytomicSVFCascade, "voicefx-layouts/filters/fast-svf-24.json"},
        {dproc::proct_StaticPhaser, "voicefx-layouts/filters/static-phaser.json"},
        {dproc::proct_utilfilt, "voicefx-layouts/filters/utility-filter.json"},

        {dproc::proct_eq_tilt, "voicefx-layouts/eq/tilt-eq.json"},
        {dproc::proct_eq_3band_parametric_A, "voicefx-layouts/eq/3-band-eq.json"},

        {dproc::proct_osc_correlatednoise, "voicefx-layouts/generators/correlated-noise.json"},
        {dproc::proct_osc_sineplus, "voicefx-layouts/generators/sineplus.json"},
        {dproc::proct_osc_tiltnoise, "voicefx-layouts/generators/tilt-noise.json"},
        {dproc::proct_osc_3op, "voicefx-layouts/generators/threeop.json"},

        {dproc::proct_comb, "voicefx-layouts/resonators/comb-filter.json"},
        {dproc::proct_stringResonator, "voicefx-layouts/resonators/string-resonator.json"},
        {dproc::proct_tetradResonator, "voicefx-layouts/resonators/tetrad-resonator.json"},

        {dproc::proct_Tremolo, "voicefx-layouts/modulation/tremolo.json"},
        {dproc::proct_Chorus, "voicefx-layouts/modulation/chorus.json"},
        {dproc::proct_Phaser, "voicefx-layouts/modulation/phaser.json"},
        {dproc::proct_flanger, "voicefx-layouts/modulation/voice-flanger.json"},
        {dproc::proct_shepard, "voicefx-layouts/modulation/shepard.json"},

        {dproc::proct_fx_microgate, "voicefx-layouts/delay/microgate.json"},
        {dproc::proct_lifted_delay, "voicefx-layouts/delay/lifted-delay.json"},
        {dproc::proct_fx_simple_delay, "voicefx-layouts/delay/simple-delay.json"},

        {dproc::proct_gainmatrix, "voicefx-layouts/utility/gain-matrix.json"},
        {dproc::proct_stereotool, "voicefx-layouts/utility/stereo-tool.json"},
        {dproc::proct_volpan, "voicefx-layouts/utility/volume-and-pan.json"},
        {dproc::proct_fx_widener, "voicefx-layouts/utility/widener.json"},

        {dproc::proct_fmfilter, "voicefx-layouts/audio-rate-mod/fm-filter.json"},
        {dproc::proct_fx_ringmod, "voicefx-layouts/audio-rate-mod/ring-mod.json"},
        {dproc::proct_fx_freqshiftmod, "voicefx-layouts/audio-rate-mod/freq-shift-mod.json"},
        {dproc::proct_noise_am, "voicefx-layouts/audio-rate-mod/noise-am.json"},
        {dproc::proct_osc_phasemod, "voicefx-layouts/audio-rate-mod/phase-mod.json"},

        {dproc::proct_fx_bitcrusher, "voicefx-layouts/distortion/bitcrusher.json"},
        {dproc::proct_fx_waveshaper, "voicefx-layouts/distortion/waveshaper.json"},
        {dproc::proct_fx_slewer, "voicefx-layouts/distortion/slewer.json"},
        {dproc::proct_fx_treemonster, "voicefx-layouts/distortion/treemonster.json"},

        {dproc::proct_Compressor, "voicefx-layouts/dynamics/compressor.json"},
        {dproc::proct_autowah, "voicefx-layouts/dynamics/autowah.json"},
    };
    auto it = paths.find(t);
    if (it == paths.end())
        return std::nullopt;
    return it->second;
}

std::unique_ptr<sst::jucegui::components::JogUpDownButton> makeWaveshaperMenu(SCXTEditor *e)
{
    auto jud = std::make_unique<sst::jucegui::components::JogUpDownButton>();
    e->configureHasDiscreteMenuBuilder(jud.get());
    jud->popupMenuBuilder->mode =
        sst::jucegui::components::DiscreteParamMenuBuilder::Mode::GROUP_LIST;
    jud->popupMenuBuilder->setGroupList(sst::waveshapers::WaveshaperGroupName());
    return jud;
}
} // namespace scxt::ui::app::shared
