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

#ifndef SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_ENGINESTATUS_MESSAGES_H
#define SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_ENGINESTATUS_MESSAGES_H

#include "messaging/client/client_serial.h"
#include "messaging/client/detail/client_serial_impl.h"
#include "messaging/client/detail/client_json_details.h"
#include "json/engine_traits.h"
#include "json/datamodel_traits.h"
#include "selection/selection_manager.h"
#include "tuning/scl_kbm.h"
#include "client_macros.h"

namespace scxt::messaging::client
{

// First in here is: -1 -> show if open, 0 -> close, 1 -> show and open
using activityNotificationPayload_t = std::pair<int, std::string>;
SERIAL_TO_CLIENT(SendActivityNotification, s2c_send_activity_notification,
                 activityNotificationPayload_t, onActivityNotification);

SERIAL_TO_CLIENT(EngineStatusUpdate, s2c_engine_status, engine::Engine::EngineStatusMessage,
                 onEngineStatus);

// onDone gets whether the unstream worked, on serial, once audio is running again
inline void unstreamEngineStateOnSerial(std::shared_ptr<const std::string> payload,
                                        engine::Engine &engine, MessageController &cont,
                                        std::function<void(bool)> onDone)
{
    auto mc = messaging::MessageController::ClientActivityNotificationGuard(
        "Unstreaming Engine State", cont);
    engine.undoManager.clear();

    auto unstream = [payload](engine::Engine &e) {
        try
        {
            e.immediatelyTerminateAllVoices();
            scxt::json::unstreamEngineState(e, *payload);
            e.applyInitialMidiCCValues();
            return true;
        }
        catch (std::exception &err)
        {
            RAISE_ERROR_ENGINE(e, "Unstreaming Error",
                               std::string("Unable to unstream engine state ") + err.what());
        }
        return false;
    };

    if (cont.isAudioRunning)
    {
        cont.stopAudioThreadThenRunOnSerial([unstream, onDone, &nonconste = engine](auto &e) {
            auto ok = unstream(nonconste);
            // restart on every path, a failed unstream must not wedge audio
            e.getMessageController()->restartAudioThreadFromSerial();
            if (onDone)
                onDone(ok);
        });
    }
    else
    {
        engine.stopEngineRequests++;
        auto ok = unstream(engine);
        engine.stopEngineRequests--;
        if (onDone)
            onDone(ok);
    }
}

using unstreamEngineStatePayload_t = std::string;
CLIENT_TO_SERIAL(UnstreamEngineState, c2s_unstream_engine_state, unstreamEngineStatePayload_t,
                 unstreamEngineStateOnSerial(std::make_shared<const std::string>(payload), engine,
                                             cont, nullptr));

// the generation of a host load that has finished, worked or not
SERIAL_TO_CLIENT(HostStateLoaded, s2c_host_state_loaded, uint64_t, onHostStateLoaded);

// the payload is only a nudge; the blob waits in the host state slot
inline void doLoadHostState(engine::Engine &engine, MessageController &cont)
{
    auto pending = cont.hostStateSlot.take();
    if (!pending)
        return;
    auto [generation, blob] = *pending;
    unstreamEngineStateOnSerial(blob, engine, cont, [generation, &cont](bool ok) {
        cont.hostStateSlot.finish(generation, ok);
        serializationSendToClient(s2c_host_state_loaded, generation, cont);
    });
}
CLIENT_TO_SERIAL(LoadHostState, c2s_load_host_state, uint64_t, doLoadHostState(engine, cont));

using stopSounds_t = bool;
inline void stopSoundsMessage(const stopSounds_t &payload, messaging::MessageController &cont)
{
    cont.scheduleAudioThreadCallback([p = payload](scxt::engine::Engine &e) {
        if (p)
            e.voiceManager.allSoundsOff();
        else
            e.voiceManager.allNotesOff();
    });
}
CLIENT_TO_SERIAL(StopSounds, c2s_silence_engine, stopSounds_t, stopSoundsMessage(payload, cont));

using tuningStatusPayload_t =
    std::pair<engine::Engine::TuningMode, engine::Engine::TuningZoneResolution>;
SERIAL_TO_CLIENT(SendTuningStatus, s2c_send_tuning_status, tuningStatusPayload_t, onTuningStatus);

inline void applyTuningStatusPayload(const tuningStatusPayload_t &payload,
                                     messaging::MessageController &cont)
{
    cont.scheduleAudioThreadCallback(
        [p = payload](scxt::engine::Engine &e) {
            e.runtimeConfig.tuningMode = p.first;
            e.runtimeConfig.tuningZoneResolution = p.second;
            e.resetTuningFromRuntimeConfig();
        },
        [](const auto &e) {
            serializationSendToClient(
                messaging::client::s2c_send_tuning_status,
                messaging::client::tuningStatusPayload_t{e.runtimeConfig.tuningMode,
                                                         e.runtimeConfig.tuningZoneResolution},
                *(e.getMessageController()));
        });
}
CLIENT_TO_SERIAL(SetTuningMode, c2s_set_tuning_mode, tuningStatusPayload_t,
                 applyTuningStatusPayload(payload, cont));

// The SCL text, then the KBM text. An empty KBM means the scale's default mapping.
using sclKbmPayload_t = std::pair<std::string, std::string>;
SERIAL_TO_CLIENT(SendSclKbm, s2c_send_scl_kbm, sclKbmPayload_t, onSclKbm);

/*
 * Parsing happens here, on the serialization thread, because the tuning library
 * allocates and throws. Only the flattened table crosses to audio. A scale which
 * fails to parse leaves the live tuning alone and reports; we deliberately do not
 * echo the text back, so the user keeps their half-edited scale to fix.
 */
inline void applySclKbmPayload(const sclKbmPayload_t &payload, engine::Engine &engine,
                               messaging::MessageController &cont)
{
    /*
     * A mapping on its own is a reasonable ask - "put A4 at 432" needs no custom
     * scale - so a bare KBM means plain 12-TET rather than no tuning at all.
     * Both empty still clears the tuning.
     */
    auto scl = payload.first;
    if (scl.empty() && !payload.second.empty())
        scl = tuning::twelveTETSclText();

    tuning::MidikeyRetuner::RetuneTable table;
    auto haveScale = !scl.empty();

    if (haveScale)
    {
        std::string err;
        if (!tuning::buildRetuneTable(scl, payload.second, table, err))
        {
            RAISE_ERROR_CONT(cont, "Tuning Error", err);
            return;
        }
    }

    engine.dawExtraState.sclContents = haveScale ? scl : "";
    engine.dawExtraState.kbmContents = haveScale ? payload.second : "";

    cont.scheduleAudioThreadCallback(
        [t = table, haveScale](scxt::engine::Engine &e) {
            if (haveScale)
            {
                e.midikeyRetuner.setSCLKBMTable(t);
                e.runtimeConfig.tuningMode = engine::Engine::TuningMode::SCL_KBM;
            }
            else
            {
                e.midikeyRetuner.clearSCLKBM();
            }
            // Resolves the mode, and demotes to 12-TET if we just cleared the scale
            e.resetTuningFromRuntimeConfig();
        },
        [](const auto &e) {
            serializationSendToClient(messaging::client::s2c_send_scl_kbm,
                                      messaging::client::sclKbmPayload_t{
                                          e.dawExtraState.sclContents, e.dawExtraState.kbmContents},
                                      *(e.getMessageController()));
            serializationSendToClient(
                messaging::client::s2c_send_tuning_status,
                messaging::client::tuningStatusPayload_t{e.runtimeConfig.tuningMode,
                                                         e.runtimeConfig.tuningZoneResolution},
                *(e.getMessageController()));
        });
}
CLIENT_TO_SERIAL(SetSclKbm, c2s_set_scl_kbm, sclKbmPayload_t,
                 applySclKbmPayload(payload, engine, cont));

inline void applyMPETuningAwarenessPayload(const bool &payload, messaging::MessageController &cont)
{
    cont.scheduleAudioThreadCallback(
        [payload](scxt::engine::Engine &e) { e.setMpeTuningAwareness(payload); });
}
CLIENT_TO_SERIAL(SetMpeTuningAwareness, c2s_set_mpe_tuning_awareness, bool,
                 applyMPETuningAwarenessPayload(payload, cont));
SERIAL_TO_CLIENT(UpdateMpeTuningAwareness, s2c_update_mpe_tuning_awareness, bool,
                 onMpeTuningAwarenessFromEngine);

inline void applyPitchBendTuningAwarenessPayload(const bool &payload,
                                                 messaging::MessageController &cont)
{
    cont.scheduleAudioThreadCallback(
        [payload](scxt::engine::Engine &e) { e.setPBTuningAwareness(payload); });
}
CLIENT_TO_SERIAL(SetPitchBendTuningAwareness, c2s_set_pitchbend_tuning_awareness, bool,
                 applyPitchBendTuningAwarenessPayload(payload, cont));
SERIAL_TO_CLIENT(UpdatePitchBendTuningAwareness, s2c_update_pitchbend_tuning_awareness, bool,
                 onPitchBendTuningAwarenessFromEngine);

using omniFlavor_t = scxt::engine::Engine::OmniFlavor;
inline void applyOmniFlavorPayload(const omniFlavor_t &payload, messaging::MessageController &cont)
{
    cont.scheduleAudioThreadCallback(
        [payload](scxt::engine::Engine &e) { e.setOmniFlavor(payload); });
}
CLIENT_TO_SERIAL(SetOmniFlavor, c2s_set_omni_flavor, omniFlavor_t,
                 applyOmniFlavorPayload(payload, cont));

SERIAL_TO_CLIENT(UpdateOmniFlavor, s2c_update_omni_flavor, int, onOmniFlavorFromEngine);

} // namespace scxt::messaging::client

#endif // SHORTCIRCUIT_ENGINESTATUS_MESSAGES_H
