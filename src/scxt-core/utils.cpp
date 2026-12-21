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

#include <iostream>
#include "utils.h"
#include <thread>
#include <mutex>
#include <deque>

#include <chrono>
#include <ctime>
#include <sstream>
#include <iomanip>

#include "sst/plugininfra/version_information.h"
#include "configuration.h"

#if MAC || LINUX
#include <execinfo.h>
#include <stdio.h>
#include <cstdlib>
#endif

namespace scxt
{
#if MAC || LINUX
void printStackTrace(int depth)
{
    void *callstack[128];
    int i, frames = backtrace(callstack, 128);
    char **strs = backtrace_symbols(callstack, frames);
    if (depth < 0)
        depth = frames;
    SCLOG_IF(always, "-------- Stack Trace (" << depth << " frames of " << frames
                                              << " depth showing) --------");
    for (i = 1; i < frames && i < depth; ++i)
    {
        SCLOG_IF(always, "  [" << i << "]:  " << strs[i]);
    }
    free(strs);
}
#else
void printStackTrace(int fd) { SCLOG_IF(warnings, "printStackTrace unavailable on this platform"); }
#endif

std::mutex logMutex;
std::deque<std::string> logMessages;
void postToLog(const std::string &s)
{
    // TODO this sucks also
    auto q = s;
    auto sp = q.find(sst::plugininfra::VersionInformation::cmake_source_dir);

    if (sp == 0)
    {
        q = q.substr(sp + strlen(sst::plugininfra::VersionInformation::cmake_source_dir) + 1);
    }
    std::cout << q << std::flush;
    std::lock_guard<std::mutex> g(logMutex);
    logMessages.push_back(q);

    if (logMessages.size() > 525)
    {
        logMessages.erase(logMessages.begin(), logMessages.begin() + 25);
    }
}

std::string getFullLog()
{
    std::ostringstream oss;
    {
        // TODO - obviously this sucks
        std::lock_guard<std::mutex> g(scxt::logMutex);
        for (const auto &row : scxt::logMessages)
            oss << row;
    }
    return oss.str();
}

// Thanks
// https://stackoverflow.com/questions/16077299/how-to-print-current-time-with-milliseconds-using-c-c11
std::string logTimestamp()
{
    using namespace std::chrono;
    using clock = system_clock;

    const auto current_time_point{clock::now()};
    const auto current_time{clock::to_time_t(current_time_point)};
    const auto current_localtime{*std::localtime(&current_time)};
    const auto current_time_since_epoch{current_time_point.time_since_epoch()};
    const auto current_milliseconds{duration_cast<milliseconds>(current_time_since_epoch).count() %
                                    1000};

    std::ostringstream stream;
    stream << std::put_time(&current_localtime, "%T") << "." << std::setw(3) << std::setfill('0')
           << current_milliseconds;
    return stream.str();
}

bool isValidUtf(const std::string &s)
{
    auto it = s.begin();
    while (it != s.end())
    {
        unsigned char c = static_cast<unsigned char>(*it);
        int n = 0;
        if ((c & 0x80) == 0)
            n = 0;
        else if ((c & 0xE0) == 0xC0)
            n = 1;
        else if ((c & 0xF0) == 0xE0)
            n = 2;
        else if ((c & 0xF8) == 0xF0)
            n = 3;
        else
            return false;

        for (int i = 0; i < n; ++i)
        {
            it++;
            if (it == s.end())
                return false;
            unsigned char nextC = static_cast<unsigned char>(*it);
            if ((nextC & 0xC0) != 0x80)
                return false;
        }
        it++;
    }
    return true;
}

} // namespace scxt