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

#ifndef SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_MIXER_MESSAGES_H
#define SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_MIXER_MESSAGES_H

#include "client_macros.h"
#include "browser/fx_presets.h"
#include "engine/bus.h"
#include "engine/part.h"
#include "engine/lifted_processor_effect.h"
#include "undo_manager/payload_undoable_items.h"

namespace scxt::messaging::client
{

using busEffectFullData_t =
    std::tuple<int, int, int,
               std::pair<std::array<sst::basic_blocks::params::ParamMetaData,
                                    engine::BusEffectStorage::maxBusEffectParams>,
                         engine::BusEffectStorage>>;
// thats bus or -1, part or -1, slot, data

SERIAL_TO_CLIENT(SendBusEffectFullData, s2c_bus_effect_full_data, busEffectFullData_t,
                 onBusOrPartEffectFullData);

using busSendData_t = std::tuple<int, int, engine::Bus::BusSendStorage>; // bus/-1, part/-1, dat
SERIAL_TO_CLIENT(SendBusSendData, s2c_bus_send_data, busSendData_t, onBusOrPartSendData);

using setBusEffectToType_t = std::tuple<int, int, int, int>; // bus or -1, part of -1, fx, type
inline void setBusEffectToType(const setBusEffectToType_t &payload, engine::Engine &engine,
                               messaging::MessageController &cont)
{
    {
        auto [bus, part, fxslot, type] = payload;
        undo::pushPayloadUndoFor<undo::BusEffectSpec>(engine, {{part, bus, fxslot}},
                                                      undo::mixerUndoIndex(bus, part, fxslot));
    }
    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [p = payload](auto &e) {
            auto [bus, part, fxslot, type] = p;
            if (bus >= 0)
            {
                e.getPatch()
                    ->busses.busByAddress((engine::BusAddress)bus)
                    .setBusEffectType(e, fxslot, (engine::AvailableBusEffects)type);
            }
            else
            {
                e.getPatch()->getPart(part)->setBusEffectType(e, fxslot,
                                                              (engine::AvailableBusEffects)type);
            }
        },
        [p = payload](auto &e) {
            auto [bus, part, fxslot, type] = p;
            if (bus >= 0)
            {
                e.getPatch()
                    ->busses.busByAddress((engine::BusAddress)bus)
                    .sendBusEffectInfoToClient(e, fxslot);
            }
            else
            {
                e.getPatch()->getPart(part)->sendBusEffectInfoToClient(e, fxslot);
            }
        });
}
CLIENT_TO_SERIAL(SetBusEffectToType, c2s_set_mixer_effect, setBusEffectToType_t,
                 setBusEffectToType(payload, engine, cont));

using setBusEffectStorage_t =
    std::tuple<int, int, int, engine::BusEffectStorage>; // bus/-1, part/-1, fx, type
inline void setBusEffectStorage(const setBusEffectStorage_t &payload, engine::Engine &engine,
                                messaging::MessageController &cont)
{
    {
        const auto &[bus, part, fxslot, bes] = payload;
        undo::pushPayloadUndoFor<undo::BusEffectSpec>(engine, {{part, bus, fxslot}},
                                                      undo::mixerUndoIndex(bus, part, fxslot));
    }
    auto p = payload;
    bool resendInfo{false};
    {
        auto &[bus, part, fxslot, bes] = p;
        const auto &current = bus >= 0
                                  ? engine.getPatch()
                                        ->busses.busByAddress((engine::BusAddress)bus)
                                        .busEffectStorage[fxslot]
                                  : engine.getPatch()->getPart(part)->partEffectStorage[fxslot];
        auto pt = engine::getLiftedProcessorType(bes.type);
        if (pt != dsp::processor::proct_none)
            engine::LiftedProcessorEffect::holdStereoOn(&engine, pt, bes);
        if (pt != dsp::processor::proct_none && current.type == bes.type)
        {
            // voice processor metadata follows its ints, so an int edit needs fresh labels
            resendInfo =
                engine::LiftedProcessorEffect::adjustForIntChange(&engine, pt, current, bes);
        }
    }

    cont.scheduleAudioThreadCallback(
        [p](auto &e) {
            const auto &[bus, part, fxslot, bes] = p;
            if (bus >= 0)
            {
                auto &b = e.getPatch()->busses.busByAddress((engine::BusAddress)bus);
                b.mUILag.instantlySnap();
                b.busEffectStorage[fxslot] = bes;
            }
            else
            {
                auto &pt = e.getPatch()->getPart(part);
                pt->fxUILag.instantlySnap();
                pt->partEffectStorage[fxslot] = bes;
            }
        },
        [p, resendInfo](const auto &e) {
            if (!resendInfo)
                return;
            const auto &[bus, part, fxslot, bes] = p;
            if (bus >= 0)
                e.getPatch()
                    ->busses.busByAddress((engine::BusAddress)bus)
                    .sendBusEffectInfoToClient(e, fxslot);
            else
                e.getPatch()->getPart(part)->sendBusEffectInfoToClient(e, fxslot);
        });
}
CLIENT_TO_SERIAL(SetBusEffectStorage, c2s_set_mixer_effect_storage, setBusEffectStorage_t,
                 setBusEffectStorage(payload, engine, cont));

// audio thread half of SetBusEffectParam; addresses already checked
inline void applyBusEffectParam(engine::Engine &e, int bus, int part, int slot, int idx, float v)
{
    engine::BusEffectStorage *st{nullptr};
    engine::BusEffect *fx{nullptr};
    sst::basic_blocks::dsp::UIComponentLagHandler *lag{nullptr};
    bool sounding{false};
    if (bus >= 0)
    {
        auto &busses = e.getPatch()->busses;
        auto &b = busses.busByAddress((engine::BusAddress)bus);
        st = &b.busEffectStorage[slot];
        fx = b.busEffects[slot].get();
        lag = &b.mUILag;
        sounding = !b.wasSilent && busses.busUsed[bus];
    }
    else
    {
        auto &pt = e.getPatch()->getPart(part);
        st = &pt->partEffectStorage[slot];
        fx = pt->partEffects[slot].get();
        lag = &pt->fxUILag;
        sounding = pt->isActive();
    }

    if (sounding && fx && fx->paramRamps[idx])
    {
        lag->setNewDestination(&st->params[idx], v);
    }
    else
    {
        lag->instantlySnap();
        st->params[idx] = v;
    }
}

inline bool isBusEffectSlot(int bus, int part, int slot)
{
    if (bus >= 0)
        return part < 0 && bus < engine::Patch::Busses::busCount && slot >= 0 &&
               slot < engine::Bus::maxEffectsPerBus;
    return part >= 0 && part < numParts && slot >= 0 && slot < maxEffectsPerPart;
}

using setBusEffectParam_t =
    std::tuple<int, int, int, int, float>; // bus/-1, part/-1, fx slot, param, value
inline void setBusEffectParam(const setBusEffectParam_t &payload, engine::Engine &engine,
                              messaging::MessageController &cont)
{
    auto [bus, part, slot, idx, v] = payload;
    if (idx < 0 || idx >= engine::BusEffectStorage::maxBusEffectParams ||
        !isBusEffectSlot(bus, part, slot))
    {
        SCLOG_IF(warnings, "SetBusEffectParam out of range " << SCD(bus) << SCD(part) << SCD(slot)
                                                             << SCD(idx));
        return;
    }

    undo::pushPayloadUndoFor<undo::BusEffectSpec>(engine, {{part, bus, slot}},
                                                  undo::mixerUndoIndex(bus, part, slot));
    cont.scheduleAudioThreadCallback(
        [bus, part, slot, idx, v](auto &e) { applyBusEffectParam(e, bus, part, slot, idx, v); });
}
CLIENT_TO_SERIAL(SetBusEffectParam, c2s_set_mixer_effect_param, setBusEffectParam_t,
                 setBusEffectParam(payload, engine, cont));

// changes the slot to the preset's effect, then loads the preset, as one undo step
using loadBusEffectPreset_t =
    std::tuple<int, int, int, std::string>; // bus/-1, part/-1, fx slot, preset content
inline void loadBusEffectPreset(const loadBusEffectPreset_t &payload, engine::Engine &engine,
                                messaging::MessageController &cont)
{
    namespace fxp = browser::fx_presets;
    const auto &[bus, part, slot, content] = payload;
    if (!isBusEffectSlot(bus, part, slot))
    {
        SCLOG_IF(warnings,
                 "LoadBusEffectPreset out of range " << SCD(bus) << SCD(part) << SCD(slot));
        return;
    }
    auto need = fxp::effectNeeded(content);
    if (!need.ok() || need.bus == engine::AvailableBusEffects::none)
    {
        RAISE_ERROR_CONT(cont, "Preset Load Error",
                         need.ok() ? need.name + " only runs on zones and groups" : need.error);
        return;
    }

    undo::pushPayloadUndoFor<undo::BusEffectSpec>(engine, {{part, bus, slot}},
                                                  undo::mixerUndoIndex(bus, part, slot));

    auto pt = engine::getLiftedProcessorType(need.bus);
    // cached here so the audio thread only looks it up
    if (pt != dsp::processor::proct_none)
        engine::LiftedProcessorEffect::stereoIntIndexFor(&engine, pt);

    cont.scheduleAudioThreadCallbackUnderStructureLock(
        [p = payload, type = need.bus, pt](auto &e) {
            const auto &[bus, part, slot, content] = p;
            auto change = [&, slot = slot](auto &owner, engine::BusEffectStorage &st) {
                auto active = st.isActive;
                st = {};
                st.isActive = active;
                owner.setBusEffectType(e, slot, type);
                fxp::load(std::get<3>(p), st);
                if (pt != dsp::processor::proct_none)
                    engine::LiftedProcessorEffect::holdStereoOn(&e, pt, st);
            };
            if (bus >= 0)
            {
                auto &b = e.getPatch()->busses.busByAddress((engine::BusAddress)bus);
                change(b, b.busEffectStorage[slot]);
            }
            else
            {
                auto &pr = *e.getPatch()->getPart(part);
                change(pr, pr.partEffectStorage[slot]);
            }
        },
        [bus = bus, part = part, slot = slot](const auto &e) {
            if (bus >= 0)
                e.getPatch()
                    ->busses.busByAddress((engine::BusAddress)bus)
                    .sendBusEffectInfoToClient(e, slot);
            else
                e.getPatch()->getPart(part)->sendBusEffectInfoToClient(e, slot);
        });
}
CLIENT_TO_SERIAL(LoadBusEffectPreset, c2s_load_mixer_effect_preset, loadBusEffectPreset_t,
                 loadBusEffectPreset(payload, engine, cont));

using setBusSendStorage_t = std::tuple<int, engine::Bus::BusSendStorage>;
inline void setBusSendStorage(const setBusSendStorage_t &payload, engine::Engine &engine,
                              messaging::MessageController &cont)
{
    {
        auto bus = std::get<0>(payload);
        undo::pushPayloadUndoFor<undo::BusSendSpec>(engine, {{-1, bus, -1}},
                                                    undo::mixerUndoIndex(bus, -1, -1));
    }
    cont.scheduleAudioThreadCallback([p = payload](auto &e) {
        auto [bus, bss] = p;
        e.getPatch()->busses.busByAddress((engine::BusAddress)bus).mUILag.instantlySnap();
        e.getPatch()->busses.busByAddress((engine::BusAddress)bus).busSendStorage = bss;
        e.getPatch()->busses.busByAddress((engine::BusAddress)bus).resetSendState();
        e.getPatch()->busses.reconfigureSolo();
        e.getPatch()->busses.reconfigureOutputBusses();
    });
}
CLIENT_TO_SERIAL(SetBusSendStorage, c2s_set_mixer_send_storage, setBusSendStorage_t,
                 setBusSendStorage(payload, engine, cont));

// the float fields a single value edit may address: level, pan and the send levels
inline bool isBusSendFloatOffset(ptrdiff_t d, bool &isSend)
{
    using S = engine::Bus::BusSendStorage;
    isSend = false;
    if (d == (ptrdiff_t)offsetof(S, level) || d == (ptrdiff_t)offsetof(S, pan))
        return true;
    auto s0 = (ptrdiff_t)offsetof(S, sendLevels);
    if (d >= s0 && d < s0 + (ptrdiff_t)sizeof(S::sendLevels) && (d - s0) % sizeof(float) == 0)
    {
        isSend = true;
        return true;
    }
    return false;
}

// audio thread half of SetBusSendValue; offset already checked
inline void applyBusSendValue(engine::Engine &e, int bus, ptrdiff_t d, float v, bool isSend)
{
    auto &busses = e.getPatch()->busses;
    auto &b = busses.busByAddress((engine::BusAddress)bus);
    auto *dest = (float *)(((uint8_t *)&b.busSendStorage) + d);
    if (b.wasSilent || !busses.busUsed[bus])
    {
        b.mUILag.instantlySnap();
        *dest = v;
        b.resetSendState();
    }
    else
    {
        b.mUILag.setNewDestination(dest, v);
        // from the target, since a send ramping up from zero reads zero for a block
        if (isSend && v != 0.f)
            b.busSendStorage.hasSends = true;
    }
}

using setBusSendValue_t = std::tuple<int, ptrdiff_t, float>; // bus, offset, value
inline void setBusSendValue(const setBusSendValue_t &payload, engine::Engine &engine,
                            messaging::MessageController &cont)
{
    auto [bus, d, v] = payload;
    bool isSend{false};
    if (bus < 0 || bus >= engine::Patch::Busses::busCount || !isBusSendFloatOffset(d, isSend))
    {
        SCLOG_IF(warnings, "SetBusSendValue out of range " << SCD(bus) << SCD(d));
        return;
    }
    if (isSend && !engine.getPatch()
                       ->busses.busByAddress((engine::BusAddress)bus)
                       .busSendStorage.supportsSends)
    {
        SCLOG_IF(warnings, "SetBusSendValue send level on a bus without sends " << SCD(bus));
        return;
    }

    undo::pushPayloadUndoFor<undo::BusSendSpec>(engine, {{-1, bus, -1}},
                                                undo::mixerUndoIndex(bus, -1, -1));
    cont.scheduleAudioThreadCallback(
        [bus, d, v, isSend](auto &e) { applyBusSendValue(e, bus, d, v, isSend); });
}
CLIENT_TO_SERIAL_CONSTRAINED(SetBusSendValue, c2s_set_mixer_send_value, setBusSendValue_t,
                             engine::Bus::BusSendStorage, setBusSendValue(payload, engine, cont));

using busFxSwap_t = std::tuple<int16_t, int16_t, int16_t, int16_t, int16_t>;
inline void doBusSwapFX(const busFxSwap_t &payload, engine::Engine &engine,
                        messaging::MessageController &cont)
{

    auto [bs1, sl1, bs2, sl2, smc] = payload;
    if (bs1 == bs2 && sl1 == sl2)
    {
        RAISE_ERROR_CONT(cont, "Cant move fx onto itself",
                         "Bus Swap FX had same bus/slot location");
        return;
    }
    if (!isValidFXSlotDragAction(smc))
    {
        SCLOG_IF(warnings, "Unknown drag action in doBusSwapFX: " << smc);
        return;
    }

    undo::pushPayloadUndoFor<undo::BusEffectSpec>(engine, {{-1, bs1, sl1}, {-1, bs2, sl2}});

    cont.scheduleAudioThreadCallback(
        [bs1, bs2, sl1, sl2, act = (FXSlotDragAction)smc](auto &engine) {
            auto &b1 = engine.getPatch()->busses.busByAddress((engine::BusAddress)bs1);
            auto &b2 = engine.getPatch()->busses.busByAddress((engine::BusAddress)bs2);
            b1.mUILag.instantlySnap();
            b2.mUILag.instantlySnap();
            auto fs = b1.busEffectStorage[sl1];
            auto ts = b2.busEffectStorage[sl2];

            // setBusEffectType rebuilds the effect against the slot's storage and fills it
            // with defaults, so the storage copy has to come after it in every case
            b2.setBusEffectType(engine, sl2, fs.type);
            b2.busEffectStorage[sl2] = fs;

            if (act == fx_swap)
            {
                b1.setBusEffectType(engine, sl1, ts.type);
                b1.busEffectStorage[sl1] = ts;
            }
            else if (act == fx_move)
            {
                auto empty = engine::BusEffectStorage();
                b1.setBusEffectType(engine, sl1, empty.type);
                b1.busEffectStorage[sl1] = empty;
            }
            // fx_copy leaves the source alone
        },
        [bs1, sl1, bs2, sl2](const auto &engine) {
            engine.getPatch()
                ->busses.busByAddress((engine::BusAddress)bs1)
                .sendBusEffectInfoToClient(engine, sl1);
            engine.getPatch()
                ->busses.busByAddress((engine::BusAddress)bs2)
                .sendBusEffectInfoToClient(engine, sl2);
        });
}
CLIENT_TO_SERIAL(SwapBusFX, c2s_swap_bus_fx, busFxSwap_t, doBusSwapFX(payload, engine, cont));
} // namespace scxt::messaging::client
#endif // SHORTCIRCUITXT_MIXER_MESSAGES_H
