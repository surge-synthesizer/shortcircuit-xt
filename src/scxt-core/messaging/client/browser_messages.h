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

#ifndef SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_BROWSER_MESSAGES_H
#define SCXT_SRC_SCXT_CORE_MESSAGING_CLIENT_BROWSER_MESSAGES_H

#include "messaging/client/detail/client_serial_impl.h"
#include "messaging/client/detail/client_json_details.h"
#include "json/selection_traits.h"
#include "selection/selection_manager.h"
#include "engine/engine.h"
#include "client_macros.h"
#include "filesystem/import.h"
#include "browser/browser.h"
#include "voice/preview_voice.h"

namespace scxt::messaging::client
{

using addBrowserLocation_t = std::tuple<std::string, bool>;
inline void doAddBrowserDeviceLocation(const addBrowserLocation_t &pl, const engine::Engine &engine,
                                       MessageController &cont)
{
    auto p = fs::path(fs::u8path(std::get<0>(pl)));
    auto idx = std::get<1>(pl);
    engine.getBrowser()->addRootPathForDeviceView(p, idx, cont);
}
CLIENT_TO_SERIAL(AddBrowserDeviceLocation, c2s_add_browser_device_location, addBrowserLocation_t,
                 doAddBrowserDeviceLocation(payload, engine, cont));

inline void doReindexBrowserLocation(const std::string &p, const engine::Engine &engine)
{
    auto path = fs::path(fs::u8path(p));
    engine.getBrowser()->reindexLocation(path);
}
CLIENT_TO_SERIAL(ReindexBrowserLocation, c2s_reindex_browser_location, std::string,
                 doReindexBrowserLocation(payload, engine))

inline void doRequestBrowserUpdate(MessageController &cont)
{
    serializationSendToClient(s2c_refresh_browser, true, cont);
}
CLIENT_TO_SERIAL(RequestBrowserUpdate, c2s_request_browser_update, bool,
                 doRequestBrowserUpdate(cont));

inline void doRemoveBrowserDeviceLocation(const fs::path &p, const engine::Engine &engine,
                                          MessageController &cont)
{
    engine.getBrowser()->removeRootPathForDeviceView(p, cont);
}
CLIENT_TO_SERIAL(RemoveBrowserDeviceLocation, c2s_remove_browser_device_location, std::string,
                 doRemoveBrowserDeviceLocation(fs::path(fs::u8path(payload)), engine, cont));

inline void doReorderBrowserDeviceLocations(const std::vector<std::string> &pl,
                                            const engine::Engine &engine, MessageController &cont)
{
    std::vector<fs::path> order;
    order.reserve(pl.size());
    for (const auto &p : pl)
        order.push_back(fs::path(fs::u8path(p)));
    engine.getBrowser()->reorderRootPathsForDeviceView(order, cont);
}
CLIENT_TO_SERIAL(ReorderBrowserDeviceLocations, c2s_reorder_browser_device_locations,
                 std::vector<std::string>, doReorderBrowserDeviceLocations(payload, engine, cont));

using browserQueueRefreshPayload_t = std::pair<int32_t, int32_t>;
inline void doBrowserQueueRefresh(browserQueueRefreshPayload_t payload,
                                  const engine::Engine &engine)
{
    if (payload.first >= 0 || payload.second >= 0)
    {
        serializationSendToClient(s2c_send_browser_queuelength, payload,
                                  *engine.getMessageController());
    }
}
CLIENT_TO_SERIAL(BrowserQueueRefresh, c2s_browser_queue_refresh, browserQueueRefreshPayload_t,
                 doBrowserQueueRefresh(payload, engine));

SERIAL_TO_CLIENT(SendBrowserQueueLength, s2c_send_browser_queuelength, browserQueueRefreshPayload_t,
                 onBrowserQueueLengthRefresh)

// first is 0 (stop), 1 (start) and 2 (adjust level)
using previewBrowserSamplePayload_t = std::tuple<int, float, sample::Sample::SampleFileAddress>;
inline void doPreviewBrowserSample(const previewBrowserSamplePayload_t &p,
                                   const engine::Engine &engine, MessageController &cont)
{
    auto [action, amplitude, sampleAddress] = p;

    if (action == 1)
    {
        auto sid = engine.getSampleManager()->loadSampleByFileAddress(sampleAddress, {});

        if (sid.has_value())
        {
            auto smp = engine.getSampleManager()->getSample(*sid);
            cont.scheduleAudioThreadCallback(
                [smp, amplitude](auto &eng) {
                    eng.previewVoice->attachAndStartUnlessPlaying(smp, amplitude);
                },
                [](const auto &e) { e.getSampleManager()->purgeUnreferencedSamples(); });
        }
        else
        {
            RAISE_ERROR_CONT(cont, "Unable to launch preview",
                             "Sample file preview load failed for " +
                                 sampleAddress.path.u8string());
        }
    }
    else if (action == 0)
    {
        cont.scheduleAudioThreadCallback(
            [](auto &eng) { eng.previewVoice->detatchAndStop(); },
            [](const auto &e) { e.getSampleManager()->purgeUnreferencedSamples(); });
    }
    else if (action == 2)
    {
        cont.scheduleAudioThreadCallback(
            [amplitude](auto &eng) { eng.previewVoice->adjustAmplitude(amplitude); });
    }
    engine.getSampleManager()->purgeUnreferencedSamples();
}
CLIENT_TO_SERIAL(PreviewBrowserSample, c2s_preview_browser_sample, previewBrowserSamplePayload_t,
                 doPreviewBrowserSample(payload, engine, cont));

SERIAL_TO_CLIENT(RefreshBrowser, s2c_refresh_browser, bool, onBrowserRefresh)

} // namespace scxt::messaging::client
#endif // SHORTCIRCUITXT_BROWSER_MESSAGES_H
