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

#ifndef SCXT_SRC_SCXT_PLUGIN_CLAP_SCXT_PLUGIN_H
#define SCXT_SRC_SCXT_PLUGIN_CLAP_SCXT_PLUGIN_H

#include <iostream>
#include <unordered_map>
#include <vector>
#include <map>
#include <optional>

#include <atomic>
#include <array>
#include <unordered_map>
#include <memory>
#include <random>
#include <tuple>
#include <cstdint>

#include "sst/clap_juce_shim/clap_juce_shim.h"

#include "engine/engine.h"
#include "messaging/host_state.h"
#include "voice/voice.h"

#include "clap-helpers-config.h"
#include "utils.h"
#include <sst/cpputils/rtsan_support.h>

static_assert((int)scxt::voice::Voice::ExpressionIDs::VOLUME == (int)CLAP_NOTE_EXPRESSION_VOLUME);
static_assert((int)scxt::voice::Voice::ExpressionIDs::PAN == (int)CLAP_NOTE_EXPRESSION_PAN);
static_assert((int)scxt::voice::Voice::ExpressionIDs::TUNING == (int)CLAP_NOTE_EXPRESSION_TUNING);
static_assert((int)scxt::voice::Voice::ExpressionIDs::VIBRATO == (int)CLAP_NOTE_EXPRESSION_VIBRATO);
static_assert((int)scxt::voice::Voice::ExpressionIDs::EXPRESSION ==
              (int)CLAP_NOTE_EXPRESSION_EXPRESSION);
static_assert((int)scxt::voice::Voice::ExpressionIDs::BRIGHTNESS ==
              (int)CLAP_NOTE_EXPRESSION_BRIGHTNESS);
static_assert((int)scxt::voice::Voice::ExpressionIDs::PRESSURE ==
              (int)CLAP_NOTE_EXPRESSION_PRESSURE);

namespace scxt::clap_first::scxt_plugin
{

struct SCXTPlugin : public plugHelper_t, sst::clap_juce_shim::EditorProvider
{
    SCXTPlugin(const clap_host *h);
    ~SCXTPlugin();

    std::unique_ptr<scxt::engine::Engine> engine;
    size_t blockPos{0};

  protected:
    // host extensions are only readable from here on, so the wrapper probe lives here
    bool init() noexcept override;

    bool activate(double sampleRate, uint32_t minFrameCount,
                  uint32_t maxFrameCount) noexcept override;

    /*
     * What can we do on main thread
     */
    enum MainThreadActions : uint64_t
    {
        RESCAN_PARAM_IVT = 1 << 0,
        STATE_MARK_DIRTY = 1 << 1,
    };
    std::atomic<uint64_t> nextMainThreadAction{0};
    void onMainThread() noexcept override;

    // qtractor only ever routes the main stereo bus, so there we expose just that one port
    // (and clap-wrapper then hands qtractor a single stereo VST3 bus it can actually fill).
    // Decided once in init(), before the host first asks for audio ports.
    uint32_t numExposedOutputPorts{numPluginOutputs};

    bool implementsAudioPorts() const noexcept override { return true; }
    uint32_t audioPortsCount(bool isInput) const noexcept override;
    bool audioPortsInfo(uint32_t index, bool isInput,
                        clap_audio_port_info *info) const noexcept override;

    bool implementsNotePorts() const noexcept override { return true; }
    uint32_t notePortsCount(bool isInput) const noexcept override;
    bool notePortsInfo(uint32_t index, bool isInput,
                       clap_note_port_info *info) const noexcept override;

    clap_process_status process(const clap_process *process) noexcept override;
    clap_process_status process_nonblock(const clap_process *process) SST_CPPUTILS_NONBLOCKING;
    bool handleEvent(const clap_event_header_t *);

    // offline, process waits out a host load instead of rendering silence over it
    bool implementsRender() const noexcept override { return true; }
    bool renderHasHardRealtimeRequirement() noexcept override { return false; }
    bool renderSetMode(clap_plugin_render_mode mode) noexcept override
    {
        renderOffline = (mode == CLAP_RENDER_OFFLINE);
        return true;
    }
    std::atomic<bool> renderOffline{false};

    bool implementsState() const noexcept override { return true; }
    bool stateSave(const clap_ostream *stream) noexcept override;
    bool stateLoad(const clap_istream *stream) noexcept override;

    bool implementsParams() const noexcept override { return true; }
    uint32_t paramsCount() const noexcept override;
    bool paramsInfo(uint32_t paramIndex, clap_param_info *info) const noexcept override;
    bool paramsValue(clap_id paramId, double *value) noexcept override;
    bool paramsValueToText(clap_id paramId, double value, char *display,
                           uint32_t size) noexcept override;
    bool paramsTextToValue(clap_id paramId, const char *display, double *value) noexcept override;
    void paramsFlush(const clap_input_events *in, const clap_output_events *out) noexcept override;

    const scxt::engine::Macro &macroFor(uint32_t paramId) const
    {
        auto part = engine::Macro::macroIDToPart(paramId);
        auto idx = engine::Macro::macroIDToIndex(paramId);
        assert(part >= 0 && part < scxt::numParts);
        assert(idx >= 0 && idx < scxt::macrosPerPart);
        if (auto *held = heldHostMacros.find(*engine, part, idx))
            return *held;
        return engine->getPatch()->getPart(part)->macros[idx];
    }
    // the validator and hosts read params straight after a load, before serial runs it
    mutable scxt::messaging::HostLoadMacros heldHostMacros;

    void handleParamValueEvent(const clap_event_param_value *);

  public:
    bool implementsGui() const noexcept override { return clapJuceShim != nullptr; }
    std::unique_ptr<sst::clap_juce_shim::ClapJuceShim> clapJuceShim;
    ADD_SHIM_IMPLEMENTATION(clapJuceShim)
    ADD_SHIM_LINUX_TIMER(clapJuceShim)
    std::unique_ptr<juce::Component> createEditor() override;

    bool registerOrUnregisterTimer(clap_id &id, int ms, bool reg) override
    {
        if (!_host.canUseTimerSupport())
            return false;
        if (reg)
        {
            _host.timerSupportRegister(ms, &id);
        }
        else
        {
            _host.timerSupportUnregister(id);
        }
        return true;
    }

    bool registerOrUnregisterPosixFd(int fd, clap_posix_fd_flags_t flags, bool reg) override
    {
        if (!_host.canUsePosixFdSupport())
            return false;
        if (reg)
        {
            _host.posixFdSupportRegister(fd, flags);
        }
        else
        {
            _host.posixFdSupportUnregister(fd);
        }
        return true;
    }
};

} // namespace scxt::clap_first::scxt_plugin

#endif
