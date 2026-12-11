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

#include <cassert>
#include "configuration.h"
#include "sample_manager.h"
#include "infrastructure/md5support.h"
#include "infrastructure/filesystem_casesupport.h"
#include "sample/exs_support/exs_import.h"

namespace scxt::sample
{

void SampleManager::restoreFromSampleAddressesAndIDs(const sampleAddressesAndIds_t &r)
{
    fs::path relativeMarker{relativeSentinel};
    int idx{0};
    for (const auto &[id, origAddr] : r)
    {
        idx++;
        Sample::SampleFileAddress addr = origAddr;
        // Handle relative paths
        if (!addr.path.empty())
        {
            auto top = addr.path.begin();
            if (*top == relativeMarker && !relativeRoot.empty())
            {
                auto pt = relativeRoot;
                ++top;
                while (top != addr.path.end())
                    pt /= *top++;
                addr.path = pt;
            }
        }

        // handle monolith redirects
        auto mit = monolithIndex.find(addr.path);
        if (mit != monolithIndex.end())
        {
            assert(!monolithPath.empty());
            SCLOG_IF(sampleLoadAndPurge,
                     "Restoring monolith at " << addr.path.u8string() << " " << addr.md5sum);
            addr = {Sample::SourceType::SCXT_FILE, monolithPath, "", -1, -1, mit->second};
        }

        // a path saved on a case-insensitive volume may differ in case here
        auto onDisk = infrastructure::caseInsensitiveResolve(addr.path);
        if (!onDisk)
        {
            informUI("Missing sample " + std::to_string(idx) + " " +
                     addr.path.filename().u8string());
            addSampleAsMissing(id, addr);
        }
        else
        {
            addr.path = *onDisk;
            informUI("Restoring sample " + std::to_string(idx) + " " +
                     addr.path.filename().u8string());
            auto nid = loadSampleByFileAddress(addr, id);

            if (nid.has_value())
            {
                if (*nid != id)
                {
                    addIdAlias(id, *nid);
                }
            }
        }
    }
}

SampleManager::~SampleManager() {}

std::optional<SampleID>
SampleManager::loadSampleByFileAddress(const Sample::SampleFileAddress &addr, const SampleID &id)
{
    std::optional<SampleID> nid;
    switch (addr.type)
    {
    case Sample::WAV_FILE:
    case Sample::FLAC_FILE:
    case Sample::MP3_FILE:
    case Sample::OPUS_FILE:
    case Sample::AIFF_FILE:
    {
        nid = loadSampleByPath(addr.path);
    }
    break;
    case Sample::SF2_FILE:
    {
        nid = loadSampleFromSF2(addr.path, addr.md5sum, nullptr, addr.preset, addr.instrument,
                                addr.region);
    }
    break;
    case Sample::MULTISAMPLE_FILE:
    {
        nid = loadSampleFromMultiSample(addr.path, addr.md5sum, addr.region, id);
    }
    break;
    case Sample::GIG_FILE:
    {
        nid = loadSampleFromGIG(addr.path, addr.md5sum, nullptr, addr.preset, addr.instrument,
                                addr.region);
    }
    break;
    case Sample::SCXT_FILE:
    {
        nid = loadSampleFromSCXTMonolith(addr.path, addr.md5sum, nullptr, addr.preset,
                                         addr.instrument, addr.region);
    }
    break;
    case Sample::EXS_FILE:
    {
        nid = exs_support::loadSampleFromEXS(addr.path, addr.region, this);
    }
    break;
    case Sample::SFZ_FILE:
    {
        raiseError("Software Error", "Single Sample SFZ load called for. Softare error");
    }
    break;
        // add something here? don't forget to add it in the multi resolver too in
        // resolveSingleFileMissingWorkItem
    }

    return nid;
}

std::optional<SampleID> SampleManager::loadSampleByPath(const fs::path &p)
{
    SCLOG_IF(sampleLoadAndPurge, "Loading sample by path '" << p.u8string() << "'");
    assert(threadingChecker.isSerialThread());

    {
        auto lk = acquireMapLock();
        for (const auto &[alreadyId, sm] : samples)
        {
            if (sm->getPath() == p)
            {
                return alreadyId;
            }
        }
    }

    auto sp = std::make_shared<Sample>();

    if (!sp->load(p))
    {
        raiseError("Sample Load Failed",
                   "Unable to load sample file " + p.u8string() + "\n" + sp->getErrorString());
        return std::nullopt;
    }

    storeSample(sp);
    SCLOG_IF(sampleLoadAndPurge, "Loading : " << p.u8string());
    SCLOG_IF(sampleLoadAndPurge, "        : " << sp->id.to_string());

    updateSampleMemory();
    return sp->id;
}

std::optional<SampleID> SampleManager::loadSampleFromSF2(const fs::path &p, const std::string &omd5,
                                                         sf2::File *f, int preset, int instrument,
                                                         int region)
{
    if (!f)
    {
        if (sf2FilesByPath.find(p.u8string()) == sf2FilesByPath.end())
        {
            try
            {
                SCLOG_IF(sampleLoadAndPurge, "Opening SF2 : " << p.u8string());

                auto riff = std::make_unique<RIFF::File>(p.u8string());
                auto sf = std::make_unique<sf2::File>(riff.get());
                sf2FilesByPath[p.u8string()] = {std::move(riff), std::move(sf)};
            }
            catch (RIFF::Exception e)
            {
                raiseError("Unable to load SF2 File ", e.Message);
                return {};
            }
        }
        f = std::get<1>(sf2FilesByPath[p.u8string()]).get();
    }

    setOrCalcMD5Cache(sf2MD5ByPath, p, omd5, "sf2");

    assert(f);

    auto sidx = -1;
    if (preset >= 0 && instrument >= 0)
    {
        sidx = findSF2SampleIndexFor(f, preset, instrument, region);
    }
    else
    {
        sidx = region;
    }

    if (sidx < 0 || sidx >= f->GetSampleCount())
    {
        return std::nullopt;
    }
    {
        auto lk = acquireMapLock();
        for (const auto &[id, sm] : samples)
        {
            if (sm->type == Sample::SF2_FILE)
            {
                if (sm->getPath() == p && sm->getCompoundRegion() == sidx)
                    return id;
            }
        }
    }

    auto sp = std::make_shared<Sample>();

    if (!sp->loadFromSF2(p, f, sidx))
        return {};

    sp->md5Sum = sf2MD5ByPath[p.u8string()];
    assert(!sp->md5Sum.empty());
    sp->id.setAsMD5WithAddress(sp->md5Sum, -1, -1, sidx);
    sp->id.setPathHash(p);

    SCLOG_IF(sampleLoadAndPurge, "Loading : " << p.u8string());
    SCLOG_IF(sampleLoadAndPurge, "        : " << sp->displayName);
    SCLOG_IF(sampleLoadAndPurge, "        : " << sp->id.to_string());

    storeSample(sp);
    updateSampleMemory();
    return sp->id;
}

int SampleManager::findSF2SampleIndexFor(sf2::File *f, int presetNum, int instrument, int region)
{
    // every "not found" path must return -1: that's the caller's sentinel, and
    // 0 is a valid sample index.
    auto *preset = f->GetPreset(presetNum);
    if (!preset)
        return -1;

    auto *presetRegion = preset->GetRegion(instrument);
    if (!presetRegion)
        return -1;
    sf2::Instrument *instr = presetRegion->pInstrument;
    if (!instr)
        return -1;

    if (instr->pGlobalRegion)
    {
        // TODO: Global Region
    }

    auto *instrRegion = instr->GetRegion(region);
    if (!instrRegion)
        return -1;
    auto sfsample = instrRegion->GetSample();
    if (!sfsample)
        return -1;

    for (int i = 0; i < f->GetSampleCount(); ++i)
    {
        if (f->GetSample(i) == sfsample)
        {
            return i;
        }
    }
    return -1;
}

void SampleManager::setOrCalcMD5Cache(md5cache_t &cache, const fs::path &p, const std::string &omd5,
                                      const std::string &flavor) const
{
    auto mptr = cache.find(p.u8string());
    if (omd5.empty())
    {
        if (cache.find(p.u8string()) == cache.end())
        {
            SCLOG_IF(monoliths, "Creating MD5 for " << flavor << " monolith " << p.u8string());
            cache[p.u8string()] = infrastructure::createMD5SumFromFile(p);
            SCLOG_IF(monoliths, "Completed MD5 for monolith " << p.u8string());
        }
    }
    else
    {
        if (mptr != cache.end() && omd5 != mptr->second)
        {
            raiseError("Inconsistent MD5 in " + flavor, "File " + p.u8string() + " has MD5 " +
                                                            omd5 +
                                                            " but the "
                                                            "stored MD5 is " +
                                                            mptr->second);
        }
        cache[p.u8string()] = omd5;
    }
}
std::optional<SampleID> SampleManager::loadSampleFromGIG(const fs::path &p, const std::string &omd5,
                                                         gig::File *f, int preset, int instrument,
                                                         int region)
{
    if (!f)
    {
        if (gigFilesByPath.find(p.u8string()) == gigFilesByPath.end())
        {
            try
            {
                SCLOG_IF(sampleLoadAndPurge, "Opening gig : " << p.u8string());

                auto riff = std::make_unique<RIFF::File>(p.u8string());
                auto sf = std::make_unique<gig::File>(riff.get());
                gigFilesByPath[p.u8string()] = {std::move(riff), std::move(sf)};
            }
            catch (RIFF::Exception e)
            {
                return {};
            }
        }
        f = std::get<1>(gigFilesByPath[p.u8string()]).get();
    }

    setOrCalcMD5Cache(gigMD5ByPath, p, omd5, "gig");

    assert(f);

    auto sidx = region;

    if (sidx < 0 || sidx >= f->CountSamples())
    {
        return std::nullopt;
    }
    {
        auto lk = acquireMapLock();
        for (const auto &[id, sm] : samples)
        {
            if (sm->type == Sample::GIG_FILE)
            {
                if (sm->getPath() == p && sm->getCompoundRegion() == sidx)
                    return id;
            }
        }
    }

    auto sp = std::make_shared<Sample>();

    if (!sp->loadFromGIG(p, f, sidx))
        return {};

    sp->md5Sum = gigMD5ByPath[p.u8string()];
    assert(!sp->md5Sum.empty());
    sp->id.setAsMD5WithAddress(sp->md5Sum, -1, -1, sidx);
    sp->id.setPathHash(p);

    SCLOG_IF(sampleLoadAndPurge, "Loading : " << p.u8string());
    SCLOG_IF(sampleLoadAndPurge, "        : " << sp->displayName);
    SCLOG_IF(sampleLoadAndPurge, "        : " << sp->id.to_string());

    storeSample(sp);
    updateSampleMemory();
    return sp->id;
}

std::optional<SampleID> SampleManager::loadSampleFromSCXTMonolith(const fs::path &p,
                                                                  const std::string &omd5,
                                                                  RIFF::File *f, int preset,
                                                                  int instrument, int region)
{
    SCLOG_IF(monoliths, "Loading sample from monolith " << p.u8string() << " at region " << region);
    if (!f)
    {
        if (scxtMonolithFilesByPath.find(p.u8string()) == scxtMonolithFilesByPath.end())
        {
            try
            {
                SCLOG_IF(monoliths, "Opening monolith RIFF : " << p.u8string());

                auto riff = std::make_unique<RIFF::File>(p.u8string());
                scxtMonolithFilesByPath[p.u8string()] = std::move(riff);
            }
            catch (RIFF::Exception e)
            {
                return {};
            }
        }
        f = scxtMonolithFilesByPath[p.u8string()].get();
    }

    setOrCalcMD5Cache(scxtMonolithMD5ByPath, p, omd5, "scxtmonolith");

    assert(f);

    auto sidx = region;

    {
        auto lk = acquireMapLock();
        for (const auto &[id, sm] : samples)
        {
            if (sm->type == Sample::SCXT_FILE)
            {
                if (sm->getPath() == p && sm->getCompoundRegion() == sidx)
                {
                    SCLOG_IF(monoliths, "Sample already loaded");
                    return id;
                }
            }
        }
    }

    auto sp = std::make_shared<Sample>();

    if (!sp->loadFromSCXTMonolith(p, f, sidx))
        return {};

    sp->md5Sum = scxtMonolithMD5ByPath[p.u8string()];
    assert(!sp->md5Sum.empty());
    sp->id.setAsMD5WithAddress(sp->md5Sum, -1, -1, sidx);
    sp->id.setPathHash(p);

    SCLOG_IF(monoliths, "Loading : " << p.u8string());
    SCLOG_IF(monoliths, "        : " << sp->displayName);
    SCLOG_IF(monoliths, "        : " << sp->id.to_string());

    storeSample(sp);
    updateSampleMemory();
    return sp->id;
}

void SampleManager::repointMonolithSamples(const std::unordered_map<SampleID, int> &newRegions,
                                           const std::string &md5)
{
    auto lk = acquireMapLock();
    for (const auto &[id, region] : newRegions)
    {
        auto it = samples.find(id);
        if (it == samples.end())
            continue;
        auto &sp = it->second;
        sp->region = region;
        sp->md5Sum = md5;
        sp->compoundSourceDetails =
            sp->getPath().filename().u8string() + " @ " + std::to_string(region);
        scxtMonolithMD5ByPath[sp->getPath().u8string()] = md5;
    }
}

std::optional<SampleID> SampleManager::setupSampleFromMultifile(const fs::path &p,
                                                                const std::string &md5, int idx,
                                                                void *data, size_t dataSize)
{
    if (!data || dataSize == 0)
        return std::nullopt;

    auto sp = std::make_shared<Sample>();
    sp->id.setAsMD5WithAddress(md5, idx, -1, -1);
    sp->id.setPathHash(p);

    if (!sp->parse_riff_wave(data, dataSize))
        return std::nullopt;
    sp->type = Sample::MULTISAMPLE_FILE;
    sp->region = idx;
    sp->mFileName = p;
    storeSample(sp);
    updateSampleMemory();
    return sp->id;
}

std::optional<SampleID> SampleManager::loadSampleFromMultiSample(const fs::path &p,
                                                                 const std::string &md5, int idx,
                                                                 const SampleID &id)
{
    if (zipArchives.find(p.u8string()) == zipArchives.end())
    {
        zipArchives[p.u8string()] = std::make_unique<ZipArchiveHolder>(p);
    }
    const auto &za = zipArchives[p.u8string()];
    if (!za->isOpen)
        return std::nullopt;

    auto sp = std::make_shared<Sample>();
    sp->id.setAsMD5WithAddress(md5, idx, -1, -1);
    sp->id.setPathHash(p);

    size_t ssize{0};
    auto data = mz_zip_reader_extract_to_heap(&za->zip_archive, idx, &ssize, 0);
    if (!data)
    {
        raiseError("Sample Load Failed", "Unable to extract entry " + std::to_string(idx) +
                                             " from multisample " + p.u8string());
        return std::nullopt;
    }

    auto parsed = sp->parse_riff_wave(data, ssize);
    free(data);
    if (!parsed)
    {
        raiseError("Sample Load Failed", "Unable to parse entry " + std::to_string(idx) +
                                             " of multisample " + p.u8string());
        return std::nullopt;
    }
    sp->type = Sample::MULTISAMPLE_FILE;
    sp->region = idx;
    sp->mFileName = p;
    sp->md5Sum = md5;
    storeSample(sp);

    mz_zip_archive_file_stat file_stat;
    mz_zip_reader_file_stat(&za->zip_archive, idx, &file_stat);

    sp->displayName =
        fmt::format("{} - ({} @ {})", file_stat.m_filename, p.filename().u8string(), idx);

    updateSampleMemory();

    free(data);

    SCLOG_IF(sampleLoadAndPurge, "Loading : " << p.u8string());
    SCLOG_IF(sampleLoadAndPurge, "        : " << sp->id.to_string());

    return sp->id;
}

void SampleManager::purgeUnreferencedSamples()
{
    assert(threadingChecker.isSerialThread());
    auto lk = acquireMapLock();
    auto preSize{samples.size()};
    auto b = samples.begin();
    while (b != samples.end())
    {
        auto ct = b->second.use_count();
        if (ct <= 1)
        {
            SCLOG_IF(sampleLoadAndPurge, "Purging : " << b->second->mFileName.u8string());
            SCLOG_IF(sampleLoadAndPurge, "        : " << b->first.to_string());
            if (b->second->isMissingPlaceholder)
            {
                SCLOG_IF(sampleLoadAndPurge, "        : Missing Placeholder");
            }

            b = samples.erase(b);
        }
        else
        {
            b++;
        }
    }

    if (samples.size() != preSize)
    {
        SCLOG_IF(sampleLoadAndPurge, "PostPurge : Purged " << (preSize - samples.size())
                                                           << " Remaining " << samples.size());
    }
    lk.unlock();

    updateSampleMemory();
}

void SampleManager::updateSampleMemory()
{
    auto lk = acquireMapLock();
    uint64_t res = 0;
    for (const auto &[id, smp] : samples)
    {
        res += smp->getDataSize();
    }
    sampleMemoryInBytes = res;
}

SampleManager::sampleAddressesAndIds_t
SampleManager::getSampleAddressesFor(const std::vector<SampleID> &sids) const
{
    SampleManager::sampleAddressesAndIds_t res;
    for (const auto &sid : sids)
    {
        auto smp = getSample(sid);
        if (!smp)
        {
            raiseError("GetSampleAddress Error",
                       "WARNING: Requested non-existant sample at " + sid.to_string());
        }
        else
        {
            auto sfa = smp->getSampleFileAddress();

            if (remapIds.contains(sid))
            {
                SCLOG_IF(sampleLoadAndPurge, "Remapping id " << sid.to_string() << " to "
                                                             << remapIds.at(sid).second.path)
                sfa = remapIds.at(sid).second;
            }
            if (!reparentPath.empty())
            {
                auto prior = sfa.path;
                sfa.path = reparentPath / sfa.path.filename();
                SCLOG_IF(sampleLoadAndPurge, "SampleManager::getSampleAddressesFor: reparenting "
                                                 << prior << " to " << sfa.path);
            }
            res.emplace_back(sid, sfa);
        }
    }
    return res;
}

void SampleManager::addSampleAsMissing(const SampleID &id, const Sample::SampleFileAddress &f)
{
    auto lk = acquireMapLock();
    if (samples.find(id) == samples.end())
    {
        auto ms = Sample::createMissingPlaceholder(f);
        ms->id = id;
        ms->id.setPathHash(f.path);

        SCLOG_IF(missingResolution, "Missing : " << f.path.u8string());
        SCLOG_IF(missingResolution, "        : " << ms->id.to_string());

        samples[ms->id] = ms;

        if (ms->id != id)
        {
            // Path change so
            addIdAlias(id, ms->id);
        }
    }
}

} // namespace scxt::sample
