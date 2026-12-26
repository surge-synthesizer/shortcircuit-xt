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
#ifndef SCXT_SRC_SCXT_CORE_SAMPLE_SAMPLE_H
#define SCXT_SRC_SCXT_CORE_SAMPLE_SAMPLE_H

#include "utils.h"
#include "configuration.h"
#include "infrastructure/filesystem_import.h"
#include "SF.h"
#include "gig.h"

namespace scxt::sample
{

struct alignas(16) Sample : MoveableOnly<Sample>
{
    // add a new compound type here, add its address stream in sample_traits
    enum SourceType
    {
        WAV_FILE,
        SF2_FILE,
        SFZ_FILE,
        FLAC_FILE,
        MP3_FILE,
        OPUS_FILE,
        AIFF_FILE,
        MULTISAMPLE_FILE,
        GIG_FILE,
        EXS_FILE,
        SCXT_FILE, // Part or Multi have embedded samples
    } type{WAV_FILE};

    static SourceType sourceTypeFromPath(const fs::path &path);
    static bool isSourceTypeSubSampleFromMonolith(SourceType st)
    {
        return st == SF2_FILE || st == GIG_FILE || st == MULTISAMPLE_FILE || st == SCXT_FILE ||
               st == EXS_FILE;
    }

    Sample() {}
    Sample(const SampleID &sid) : displayName(sid.to_string()), id(sid) {}
    virtual ~Sample();

    void dumpInformationToLog();

    std::string displayName{};
    std::string getDisplayName() const { return displayName; }

    std::string compoundSourceDetails{};
    std::string getCompoundSourceDetails() const { return compoundSourceDetails; }

    bool load(const fs::path &path);
    bool loadFromSF2(const fs::path &path, sf2::File *f, int sampleIndex);
    bool loadFromGIG(const fs::path &path, gig::File *f, int sampleIndex);
    bool loadFromSCXTMonolith(const fs::path &path, RIFF::File *f, int sampleIndex);

  private:
    bool loadFile(const fs::path &path);
    bool loadFromSCXTMonolithData(const fs::path &path, RIFF::File *f, int sampleIndex);

  public:
    const fs::path &getPath() const { return mFileName; }
    std::string md5Sum{};
    std::string getMD5Sum() const { return md5Sum; }

    int preset{-1}, instrument{-1}, region{-1};
    int getCompoundPreset() const { return preset; }
    int getCompoundInstrument() const { return instrument; }
    int getCompoundRegion() const { return region; }

    struct SampleFileAddress
    {
        SourceType type{WAV_FILE};
        fs::path path{};
        std::string md5sum{};
        int preset{-1};
        int instrument{-1};
        int region{-1};
    };

    bool isMissingPlaceholder{false};
    static std::shared_ptr<Sample> createMissingPlaceholder(const SampleFileAddress &a);

    SampleFileAddress getSampleFileAddress() const
    {
#if BUILD_IS_DEBUG
        if (getMD5Sum().empty())
        {
            SCLOG_IF(warnings, "Streaming empty MD5 sum for " << getPath().u8string());
        }
#endif
        return {type,
                getPath(),
                getMD5Sum(),
                getCompoundPreset(),
                getCompoundInstrument(),
                getCompoundRegion()};
    }

    size_t getDataSize() const
    {
        return sampleLengthPerChannel * bitDepthByteSize(bitDepth) * channels;
    }
    size_t getSampleLength() const { return sampleLengthPerChannel; }
    std::string getBitDepthText() const { return bitDepthName(bitDepth); }

    bool parseFlac(const fs::path &p);
    bool parseFlac(const uint8_t *data, size_t size);
    bool parseMP3(const fs::path &p);
    bool parseMP3(const uint8_t *data, size_t size);
    bool parseOpus(const fs::path &p);
    bool parseOpus(const uint8_t *data, size_t size);

    void *__restrict sampleData[2]{nullptr, nullptr};

    // TODO: Review evertyhing from here down before moving it above this comment
    bool parse_riff_wave(void *data, size_t filesize, bool skip_riffchunk = false);
    bool parse_aiff(void *data, size_t filesize);
    short *GetSamplePtrI16(int Channel);
    float *GetSamplePtrF32(int Channel);
    char *GetName();

    void resetErrorString() { errStack.clear(); }
    void addError(const std::string &msg) { errStack += msg + "\n"; }
    [[nodiscard]] std::string getErrorString() const { return errStack; }

    // clamps meta to the loaded audio; false if there is no audio to clamp to
    bool sanitizeMeta();

  public:
    // TODO: Consistent Names here for goodness sake
    // public data
    enum BitDepth
    {
        // Right now 8 -> I16 at load and 24 -> F32 at load and noone supports 12 so just make this
        // BD_I8,
        // BD_I12,
        BD_I16,
        // BD_I24,
        BD_F32
    } bitDepth{BD_F32};

    static std::string bitDepthName(BitDepth bd)
    {
        switch (bd)
        {
        case BD_I16:
            return "I16";
        case BD_F32:
            return "F32";
        default:
            return "UNKWN";
        }
    }

    static constexpr int bitDepthByteSize(BitDepth bd)
    {
        switch (bd)
        {
        case BD_I16:
            return 2;
        case BD_F32:
            return 4;
        default:
            return 1;
        }
        return 1; // wuh?
    }

    uint8_t channels{0};
    bool Embedded{false}; // if true, sample data will be stored inside the patch/multi
    uint32_t sampleLengthPerChannel{0};
    uint32_t sample_rate{1};
    float InvSampleRate{1};
    uint32_t *graintable{nullptr};
    int num_grains{0};
    bool grains_initialized{false};
    void init_grains();
    char name[64]{'\0'};

    enum PlayMode : uint8_t
    {
        pm_forward = 0,
        pm_forward_loop,
        // pm_forward_loop_crossfade,
        pm_forward_loop_until_release,
        pm_forward_loop_bidirectional,
        pm_forward_shot,
        pm_forward_hitpoints,
        pm_forward_release,
        // pm_reverse,
        // pm_reverse_shot,
        n_playmodes,

        pm_forwardRIFF = 0,
        pm_forward_loopRIFF = 1,
        pm_forward_loop_until_releaseRIFF = 3,
        pm_forward_loop_bidirectionalRIFF = 4,
        pm_forward_shotRIFF = 5,
        pm_forward_hitpointsRIFF = 6,
        pm_forward_releaseRIFF = 7,
    };

    // meta data
    struct
    {
        char key_low{0}, key_high{0}, key_root{0};
        char vel_low{0}, vel_high{0};
        PlayMode playmode{pm_forward};
        /*
         * detune is the tune in cents that puts the sample in pitch on key_root, and
         * zone creation adds it to the zone pitch. The formats say it two ways round.
         *
         * WAV and FLAC smpl chunk (Microsoft's RIFF spec) describe the sample's own pitch:
         *   dwMIDIUnityNote: "the MIDI note which will replay the sample at original pitch"
         *   dwMIDIPitchFraction: "the fraction of a semitone up from the specified
         *   dwMIDIUnityNote. A value of 0x80000000 is 1/2 semitone (50 cents)"
         * so unity + fraction is where the sample plays unaltered, and detune is minus the
         * fraction. The fraction is unsigned, so a flat sample is written as the key below
         * plus more than 50 cents; smplTuning folds that back up a key with a positive tune.
         * E3 +90 is a sample 10 cents flat of F3, so it loads as F3 tuned up 10.
         * Manufacturer data at the end of smpl can then adjust both; see smpl_manufacturer.h.
         *
         * WAV inst chunk: fine tune is the adjustment in cents, -50..50, used as is.
         *
         * AIFF INST chunk: detune is in cents, -50..50, and "negative numbers mean that
         * the pitch of the sound should be lowered", so it is used as is too.
         */
        float detune{0};
        unsigned int loop_start{0}, loop_end{0};
        bool rootkey_present{false}, key_present{false}, vel_present{false}, loop_present{false},
            playmode_present{false};
        int n_slices{0};
        int *slice_start{nullptr};
        int *slice_end{nullptr};
        int n_beats{0};
    } meta;

    void freeSampleData(int Channel);

  private:
    void clear_data()
    {
        // TODO: Figure Out and Implement clear_data
        // deletes sample data and marks sample as unused
    }

  public:
    // 64 bit so a length from a file is not narrowed before the check; false means no buffer
    [[nodiscard]] bool allocateI16(int Channel, int64_t Samples);
    [[nodiscard]] bool allocateF32(int Channel, int64_t Samples);

    bool load_data_ui8(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_i8(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_i16(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_i16BE(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_i24(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_i24BE(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_i32(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_i32BE(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_f32(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_f64(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_f32BE(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool load_data_f64BE(int channel, void *data, unsigned int samplesize, unsigned int stride);
    bool sample_loaded{false};

    bool SetMeta(unsigned int channels, unsigned int SampleRate, unsigned int SampleLength);
    fs::path mFileName{};

    std::string errStack{};

  public:
    SampleID id;
};
} // namespace scxt::sample

#endif