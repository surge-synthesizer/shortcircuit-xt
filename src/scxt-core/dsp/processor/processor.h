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

#ifndef SCXT_SRC_SCXT_CORE_DSP_PROCESSOR_PROCESSOR_H
#define SCXT_SRC_SCXT_CORE_DSP_PROCESSOR_PROCESSOR_H

#include <cstdint>
#include <array>
#include <optional>
#include <vector>
#include <utility>
#include <cmath>

#include "sst/basic-blocks/simd/setup.h"
#include "sst/basic-blocks/mechanics/block-ops.h"

#include "datamodel/metadata.h"
#include "utils.h"
#include "dsp/data_tables.h"
#include "tuning/equal.h"
#include "configuration.h"

namespace scxt::engine
{
struct MemoryPool;
struct Engine;
} // namespace scxt::engine

namespace scxt::dsp::processor
{
struct ProcessorStorage;

static constexpr size_t maxProcessorFloatParams{scxt::maxProcessorFloatParams};
static constexpr size_t maxProcessorIntParams{scxt::maxProcessorIntParams};
static constexpr size_t processorLabelSize{32};

/**
 * ProcessorType Type: These are streamed as strings using the toStreamingName / frommStreamingName
 * so we can reorder them. The only requirement is they are contiguous
 * (so don't assign values) and the last is the proct_num_types
 */
enum ProcessorType
{
    proct_none = 0,
    proct_CytomicSVF,
    proct_StaticPhaser,
    proct_SurgeBiquads,
    proct_VemberClassic,
    proct_K35,
    proct_diodeladder,
    proct_tripole,
    proct_obx4,
    proct_obxpander,
    proct_cutoffwarp,
    proct_reswarp,
    proct_vintageladder,
    proct_snhfilter,
    proct_comb,
    proct_utilfilt,
    proct_SurgeFilters,
    proct_Tremolo,
    proct_Phaser,
    proct_shepard,
    proct_Chorus,
    proct_flanger,
    proct_volpan,
    proct_stereotool,
    proct_gainmatrix,
    proct_Compressor,
    proct_autowah,

    proct_stringResonator,
    proct_osc_3op,
    proct_tetradResonator,

    proct_eq_3band_parametric_A,
    proct_eq_6band,
    proct_eq_morph,
    proct_eq_tilt,
    proct_fx_bitcrusher,
    proct_fx_slewer,
    proct_fx_microgate,
    proct_fx_ringmod,
    proct_fx_waveshaper,
    proct_fx_freqshiftmod,
    proct_fx_widener,
    proct_fx_simple_delay,
    proct_fmfilter,
    proct_noise_am,
    proct_osc_phasemod,

    proct_lifted_reverb1,
    proct_lifted_reverb2,
    proct_lifted_delay,

    proct_fx_treemonster,
    proct_osc_EBWaveforms,
    proct_osc_sineplus,
    proct_osc_tiltnoise,
    proct_osc_correlatednoise,
    proct_num_types,
};

static constexpr const char *noneDisplayName{"None"};

bool isProcessorImplemented(ProcessorType id); // choice: return 'true' for none
const char *getProcessorName(ProcessorType id);
std::string getProcessorShortName(ProcessorType id);
// Default fallback used when a processor has no static displayNameShort: strip non-alphanumerics,
// drop vowels, take first 4 chars, uppercase. If <4 consonants, fall back to first 4 alphanumerics.
std::string computeFallbackShortName(const char *src);
const char *getProcessorStreamingName(ProcessorType id);
const char *getProcessorDisplayGroup(ProcessorType id);
std::string getProcessorSSTVoiceDisplayName(ProcessorType id);
float getProcessorDefaultMix(ProcessorType id);
bool getProcessorGroupOnly(ProcessorType id);
int16_t getProcessorStreamingVersion(ProcessorType id);
int16_t getProcessorFloatParamCount(ProcessorType id);
int16_t getProcessorIntParamCount(ProcessorType id);
using remapFn_t = void (*)(int16_t, float *const, int *const, uint32_t *const);
remapFn_t getProcessorRemapParametersFromStreamingVersion(ProcessorType id);
std::optional<ProcessorType> fromProcessorStreamingName(const std::string &s);

struct ProcessorDescription
{
    ProcessorType id;
    std::string streamingName{"ERROR"}, displayName{"ERROR"}, displayGroup{"ERROR"},
        shortName{"ERR"};
    bool groupOnly{false};
};

typedef std::vector<ProcessorDescription> processorList_t;
processorList_t getAllProcessorDescriptions();

/**
 * Some processors cache configuration which is expensive (and allocating) to build but is
 * a pure function of their compile-time type. Those expose a static warmUpCache() which this
 * populates once. Call off the audio thread (engine construction) so the first audio-thread
 * spawn reads warmed data instead of allocating.
 */
void warmUpAllProcessors();

/**
 * If you choose to spawnProcessorOnto you need a block at least this size.
 * This should be a multiple of 16 if you enlarge it.
 */
static constexpr size_t processorMemoryBufferSize{1024 * 20};

struct ProcessorStorage
{
    ProcessorStorage()
    {
        std::fill(floatParams.begin(), floatParams.end(), 0.f);
        std::fill(intParams.begin(), intParams.end(), 0);
    }

    enum GroupProcessorPitch : int32_t
    {
        GP_CONSTANT = 0,
        GP_NOTE_PRIO,
        GP_LATEST,
        GP_HIGHEST,
        GP_LOWEST
    };
    static std::string toStringGroupProcessorPitch(const GroupProcessorPitch &m);
    static GroupProcessorPitch fromStringGroupProcessorPitch(const std::string &s);

    /**
     * Note that the pitchControl field is unused in zone mode
     */
    GroupProcessorPitch pitchControl{GP_NOTE_PRIO};
    ProcessorType type{proct_none};
    static constexpr float maxOutputDB{18.f};
    static constexpr float maxOutputAmp{7.943282347242815}; //  std::pow(10.f, maxOutputDB / 20.0);
    static constexpr float zeroDbAmp{0.5011872336272724};
    float mix{0}, outputCubAmp{zeroDbAmp}; // thats 1.0 / cubrt(maxOutputAmp)
    std::array<float, maxProcessorFloatParams> floatParams;
    std::array<bool, maxProcessorFloatParams> deactivated{};
    std::array<int32_t, maxProcessorIntParams> intParams;
    bool isActive{true};
    bool isKeytracked{false};
    int previousIsKeytracked{-1}; // make this an int and -1 means don't know previous
    bool isTemposynced{false};
    int16_t streamingVersion{-1};

    bool procTypeConsistent{true};

    bool operator==(const ProcessorStorage &other) const
    {
        return (type == other.type && pitchControl == other.pitchControl && mix == other.mix &&
                floatParams == other.floatParams && intParams == other.intParams &&
                isActive == other.isActive);
    }
    bool operator!=(const ProcessorStorage &other) const { return !(*this == other); }
};

struct ProcessorControlDescription
{
    ProcessorControlDescription() = default;
    ~ProcessorControlDescription() = default;

    ProcessorType type{proct_none};
    std::string typeDisplayName{noneDisplayName};
    std::string typeShortName{noneDisplayName};

    bool requiresConsistencyCheck{false};
    bool supportsKeytrack{false};
    bool supportsTemposync{false};

    int numFloatParams{0}; // between 0 and max
    std::array<sst::basic_blocks::params::ParamMetaData, maxProcessorFloatParams>
        floatControlDescriptions;

    int numIntParams{0}; // between 0 and max
    std::array<sst::basic_blocks::params::ParamMetaData, maxProcessorIntParams>
        intControlDescriptions;
};

struct Processor : MoveableOnly<Processor>, SampleRateSupport
{
  public:
    virtual ~Processor() = default;

  protected:
    Processor() {}
    ProcessorType myType{proct_none};

    template <typename T>
    void setupProcessor(T *that, ProcessorType t, engine::MemoryPool *mp,
                        const ProcessorStorage &ps, float *fp, int *ip, bool needsMetadata);

  public:
    bool bypassAnyway{false};

    size_t preReserveSize[16]{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    size_t preReserveSingleInstanceSize[16]{0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};

    ProcessorType getType() const { return myType; }
    std::string getName() const { return getProcessorName(getType()); }

    virtual ProcessorControlDescription getControlDescription() const;
    int getFloatParameterCount() const { return floatParameterCount; }
    virtual size_t getIntParameterCount() const { return intParameterCount; }

    // TODO: Review and rename everything below here once the procesors are all ported

    virtual bool init_freq_graph() { return false; } // old z-plot honk (visa p� waveformdisplay)
    virtual float get_freq_graph(float f) { return 0; }

    virtual void init_params() {}
    virtual void init() {}
    virtual void init_pitch(float p) {}

    virtual bool isKeytracked() const { return false; }
    virtual bool setKeytrack(bool b) { return false; }
    virtual bool getDefaultKeytrack() { return false; }

    virtual bool supportsMakingParametersConsistent() { return false; }
    virtual bool makeParametersConsistent() { return false; }

    // iparam already holds the new value; the host clamps every float to range afterwards
    virtual void remapFloatsForIntChange(size_t intIndex, int oldValue, float *fparam) {}
    // iparam already holds the new value and may rewrite other ints
    virtual void remapIntsForIntChange(size_t intIndex, int oldValue, int *iparam) {}

    virtual void resetMetadata() { assert(false); }

    double *tempoPointer{nullptr};
    virtual void setTempoPointer(double *t) { tempoPointer = t; }
    virtual double *getTempoPointer() const { return tempoPointer; }

    virtual int16_t getStreamingVersion() const
    {
        assert(false);
        return -1;
    }

    /*
     * The default behavior of a processor is stereo -> stereo and all
     * processors must implement process_stereo.
     */
    virtual void process_stereo(float *datainL, float *datainR, float *dataoutL, float *dataoutR,
                                float pitch) = 0;

    /*
     * Mono/Stereo processing is slightly changed from SC2. Each
     * processor has a pair of data methods 'canProcessMono' and
     * 'monoInputCreatesStereoOutput'. If canProcessMono is true
     * the processor will implement process_mono which takes a single
     * input stream. If monoInputCreatesStereoOutput is true that
     * will populate a left and right buffer, otherwise it will just
     * populate a left buffer.
     */
    virtual bool canProcessMono() { return false; }
    virtual bool monoInputCreatesStereoOutput() { return false; }
    virtual void process_monoToMono(float *datain, float *dataoutL, float pitch) { assert(false); }
    virtual void process_monoToStereo(float *datain, float *dataoutL, float *dataoutR, float pitch)
    {
        assert(false);
    }

    virtual void suspend() {}

    /*
     * Tail length in samples
     */
    // virtual int tail_length() { return 0; }

    /*
     * number of silent samples which indicate inactivity
     */
    virtual int silence_length() { return 0; }

    float modulation_output; // processors can use this to output modulation data to the matrix

    // move these back to protected and friend the adapter when done
    // Much of it can also be removed once we are all in voice-effects
    // land
    //
    // protected:
    engine::MemoryPool *memoryPool{nullptr};
    float *param{nullptr};
    int *iparam{nullptr};
    const bool *deactivated{nullptr};
    const bool *temposync{nullptr};
    int floatParameterCount{0};
    std::array<sst::basic_blocks::params::ParamMetaData, maxProcessorFloatParams>
        floatParameterMetaData;

    int intParameterCount{0};
    std::array<sst::basic_blocks::params::ParamMetaData, maxProcessorIntParams>
        intParameterMetaData;
};

/**
 * Spawn with in-place new onto a pre-allocated block. The memory must
 * be a 16byte aligned block of at least size processorMemoryBufferSize.
 */
Processor *spawnProcessorInPlace(ProcessorType id, engine::Engine *e, engine::MemoryPool *mp,
                                 uint8_t *memory, size_t memorySize, const ProcessorStorage &ps,
                                 float *f, int *i, bool oversample, bool needsMetaData);

/**
 * Whetner a processor is spawned in place or onto fresh memory, release it here.
 * We assume that all processors which *can* spawn placement new did.
 */
void unspawnProcessor(Processor *f);

typedef uint8_t unimpl_t;
template <ProcessorType ft> struct ProcessorImplementor
{
    typedef unimpl_t T;
    typedef unimpl_t TOS;
};

template <ProcessorType ft> struct ProcessorDefaultMix
{
    static constexpr float defaultMix{1.0};
};

template <ProcessorType ft> struct ProcessorForGroupOnly
{
    static constexpr bool isGroupOnly{false};
};

} // namespace scxt::dsp::processor

SC_DESCRIBE(
    scxt::dsp::processor::ProcessorStorage,
    SC_FIELD_COMPUTED(mix, datamodel::pmd().asPercent().withName("Mix"),
                      scField.defaultVal = dsp::processor::getProcessorDefaultMix(payload.type));
    SC_FIELD(outputCubAmp,
             pmd()
                 .asCubicDecibelUpTo(scxt::dsp::processor::ProcessorStorage::maxOutputDB)
                 .withName("Output")););

#endif // __SCXT_DSP_PROCESSOR_PROCESSOR_H
