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

#ifndef SCXT_SRC_SCXT_PLUGIN_CONNECTORS_PAYLOADDATAATTACHMENT_H
#define SCXT_SRC_SCXT_PLUGIN_CONNECTORS_PAYLOADDATAATTACHMENT_H

#include <functional>
#include <utility>
#include <memory>
#include <string>
#include <type_traits>
#include <algorithm>
#include <limits>
#include <cmath>
#include "sst/jucegui/data/Continuous.h"
#include "sst/jucegui/data/Discrete.h"
#include "sst/jucegui/components/DraggableTextEditableValue.h"
#include "sst/jucegui/components/DraggableTextEditableDiscreteValue.h"
#include "datamodel/metadata.h"
#include "sample/sample.h"
#include "app/HasEditor.h"
#include "connectors/BeginEditTraits.h"

namespace scxt::ui::connectors
{

template <typename M, typename P, typename V, typename... Args>
inline void updateSingleValue(const P &p, V &value, app::HasEditor *e, Args... args)
{
    static_assert(std::is_standard_layout_v<P>);

    if constexpr (M::hasBoundPayload)
    {
        static_assert(std::is_same_v<typename M::bound_t, P>,
                      "This means you used a message for a member of a wrong payload type");
    }

    ptrdiff_t pdiff = (uint8_t *)&value - (uint8_t *)&p;
    assert(pdiff >= 0);
    assert(pdiff <= sizeof(p) - sizeof(value));

    e->sendToSerialization(M({args..., pdiff, value}));
}

template <typename M, typename A, typename ABase, typename... Args>
inline std::function<void(const ABase &)> makeUpdater(A &att, const typename A::payload_t &p,
                                                      app::HasEditor *e, Args... args)
{
    static_assert(std::is_standard_layout_v<typename A::payload_t>);

    if constexpr (M::hasBoundPayload)
    {
        static_assert(std::is_same_v<typename M::bound_t, typename A::payload_t>,
                      "This means you used a message for a member of a wrong payload type");
    }

    ptrdiff_t pdiff = (uint8_t *)&att.value - (uint8_t *)&p;
    assert(pdiff >= 0);
    assert(pdiff <= sizeof(p) - sizeof(att.value));

    auto jc = dynamic_cast<juce::Component *>(e);
    assert(jc);

    auto showTT = std::is_same_v<
        typename std::remove_cv<typename std::remove_reference<decltype(att.value)>::type>::type,
        float>;

    return [w = juce::Component::SafePointer(jc), e, showTT, pdiff, args...](const ABase &a) {
        if (w)
        {
            e->sendToSerialization(M({args..., pdiff, a.value}));
            if (showTT)
            {
                e->updateValueTooltip(a);
            }
            w->repaint();
        }
    };
}

/*
 * When the message has a begin-edit subtree mapping, give the attachment a
 * sendBeginEdit so onBeginEdit snapshots once and the drag is one undo
 * entry. forZone (and index) ride in args for the zone-or-group messages.
 */
template <typename M, typename A, typename... Args>
inline void configureBeginEdit(A &att, app::HasEditor *e, Args... args)
{
    if constexpr (BeginEditTraits<M>::hasSubtree && requires { att.sendBeginEdit; })
    {
        bool forZone{true};
        int32_t index{-1};
        if constexpr (sizeof...(Args) >= 1)
        {
            auto t = std::make_tuple(args...);
            forZone = (bool)std::get<0>(t);
            if constexpr (sizeof...(Args) >= 2)
                index = (int32_t)std::get<1>(t);
        }
        else
        {
            forZone = BeginEditTraits<M>::fixedForZone;
        }
        att.sendBeginEdit = [e, forZone, index]() {
            e->sendToSerialization(messaging::client::BeginEdit(
                {(int32_t)BeginEditTraits<M>::subtree, forZone, index}));
        };
    }
}

template <typename M, typename A, typename ABase = A, typename... Args>
inline void configureUpdater(A &att, const typename A::payload_t &p, app::HasEditor *e,
                             Args... args)
{
    att.onGuiValueChanged = makeUpdater<M, A, ABase>(att, p, e, std::forward<Args>(args)...);
    configureBeginEdit<M>(att, e, std::forward<Args>(args)...);
}

// out of range numbers clamp to the range, anything else is refused
inline std::optional<float> valueFromStringClamped(const datamodel::pmd &d, const std::string &s)
{
    std::string em;
    if (auto r = d.valueFromString(s, em))
        return r;

    auto wide = d;
    wide.minVal = std::numeric_limits<float>::lowest();
    wide.maxVal = std::numeric_limits<float>::max();
    auto r = wide.valueFromString(s, em);
    if (!r.has_value() || !std::isfinite(*r))
        return std::nullopt;
    return std::clamp(*r, d.minVal, d.maxVal);
}

template <typename A, typename F> inline void addGuiStepBeforeSend(A &att, F preStep)
{
    auto orig = att.onGuiValueChanged;
    att.onGuiValueChanged = [orig, preStep](const auto &a) {
        preStep(a);
        orig(a);
    };
}
template <typename A, typename F> inline void addGuiStep(A &att, F andThen)
{
    auto orig = att.onGuiValueChanged;
    att.onGuiValueChanged = [orig, andThen](const auto &a) {
        orig(a);
        andThen(a);
    };
}

/*
 * A drag on the widget snaps to the metadata's quantization, pixelsPerUnit apart, and a
 * shift-drag moves freely and finer. Typed values land as typed.
 */
template <typename A, typename W>
inline void quantizeDragsUnlessShift(std::unique_ptr<A> &att, W &wid, float pixelsPerUnit)
{
    auto range = att->description.maxVal - att->description.minVal;
    if (range > 0 && pixelsPerUnit > 0)
        wid.dragScale = 100.f / (pixelsPerUnit * range);
    addGuiStepBeforeSend(
        *att, [&aWrite = att, w = juce::Component::SafePointer(&wid)](const auto &) {
            if (w && w->isSetFromDrag() && !juce::ModifierKeys::currentModifiers.isShiftDown())
                aWrite->value = aWrite->description.quantize(aWrite->value);
        });
}

template <typename Payload, typename ValueType = float>
struct PayloadDataAttachment : sst::jucegui::data::Continuous
{
    typedef Payload payload_t;
    typedef ValueType value_t;

    ValueType &value;
    ValueType prevValue;
    std::string label;
    std::function<void(const PayloadDataAttachment &at)> onGuiValueChanged{nullptr};
    std::function<bool(const PayloadDataAttachment &at)> isTemposynced{nullptr};
    // when set, widget begin-edit sends the tagged undo snapshot message
    std::function<void()> sendBeginEdit{nullptr};

    PayloadDataAttachment(const datamodel::pmd &cd,
                          std::function<void(const PayloadDataAttachment &at)> oGVC, ValueType &v)
        : description(cd), value(v), prevValue(v), label(cd.name),
          onGuiValueChanged(std::move(oGVC))
    {
    }

    PayloadDataAttachment(const datamodel::pmd &cd, ValueType &v)
        : description(cd), value(v), prevValue(v), label(cd.name), onGuiValueChanged(nullptr)
    {
    }

    PayloadDataAttachment(const PayloadDataAttachment &other) = delete;
    PayloadDataAttachment &operator=(const PayloadDataAttachment &other) = delete;
    PayloadDataAttachment &operator=(PayloadDataAttachment &&other) = delete;

    // TODO maybe. For now we have these descriptions as constexpr
    // in the code and apply them directly in many cases. We could
    // stream each and every one but don't. Maybe fix that one day.
    // Would def need to fix that to make web ui consistent if we write it
    datamodel::pmd description;

    std::optional<std::string> labelOverride{};
    std::string getLabel() const override
    {
        if (labelOverride.has_value())
            return *labelOverride;
        return label;
    }
    float getValue() const override { return (float)value; }

    void setValueFromGUIQuantized(const float &f) override
    {
        if (isTemposynced && isTemposynced(*this))
        {
            // setValueFromGUI snaps a temposynced value itself, so don't quantize on top of it
            setValueFromGUI(f);
        }
        else if (description.supportsQuantization())
        {
            setValueFromGUI(description.quantize(f));
        }
        else
        {
            setValueFromGUI(f);
        }
    }
    void setValueFromGUI(const float &ff) override
    {
        float f = ff;
        if (isTemposynced && isTemposynced(*this))
        {
            f = description.snapToTemposync(f);
        }
        if ((ValueType)f != value)
        {
            prevValue = value;
            value = (ValueType)f;
            if (onGuiValueChanged)
            {
                onGuiValueChanged(*this);
            }
        }
    }

    std::function<std::string(float)> valueToString{nullptr};

    // a value here replaces the current value's text, e.g. when another setting supplies it
    std::function<std::optional<std::string>()> displayOverride{nullptr};
    std::string getValueAsString() const override
    {
        if (displayOverride)
            if (auto r = displayOverride())
                return *r;
        return Continuous::getValueAsString();
    }
    std::string getValueAsStringWithoutUnits() const override
    {
        if (displayOverride)
            if (auto r = displayOverride())
                return *r;
        return Continuous::getValueAsStringWithoutUnits();
    }

    std::string getValueAsStringFor(float f) const override
    {
        if (description.supportsStringConversion)
        {
            auto res = description.valueToString(f, getFeatureState());
            if (res.has_value())
                return *res;
        }
        if (valueToString)
            return valueToString(f);
        return Continuous::getValueAsStringFor(f);
    }

    std::optional<std::string> getValueAlternateAsStringFor(const float f) const override
    {
        if (description.supportsStringConversion)
        {
            auto res = description.valueToAlternateString(f, getFeatureState());
            return res;
        }
        return std::nullopt;
    }

    std::string getValueAsStringWithoutUnitsFor(float f) const override
    {
        if (description.supportsStringConversion)
        {
            auto res = description.valueToString(f, getFeatureState().withNoUnits(true));
            if (res.has_value())
                return *res;
        }
        if (valueToString)
            return valueToString(f);
        return Continuous::getValueAsStringWithoutUnitsFor(f);
    }

    std::function<std::optional<float>(const std::string &)> stringToValue{nullptr};
    void setValueAsString(const std::string &s) override { trySetValueAsString(s); }
    bool trySetValueAsString(const std::string &s) override
    {
        if (description.supportsStringConversion)
        {
            if (isTemposynced && isTemposynced(*this))
            {
                auto f = description.valueFromTemposyncNotation(s);
                if (f.has_value())
                {
                    setValueFromGUI(*f);
                    return true;
                }
            }
            auto res = valueFromStringClamped(description, s);
            if (!res.has_value())
                return false;
            setValueFromGUI(*res);
            return true;
        }
        if (stringToValue)
        {
            auto f = stringToValue(s);
            if (f.has_value())
            {
                setValueFromGUI(*f);
                return true;
            }
        }
        Continuous::setValueAsString(s);
        return true;
    }
    void setValueFromModel(const float &f) override
    {
        prevValue = value;
        value = (ValueType)f;

        for (auto *l : guilisteners)
            l->dataChanged();
    }

    float getMin() const override { return description.minVal; }
    float getMax() const override { return description.maxVal; }
    float getDefaultValue() const override { return description.defaultVal; }

    float getQuantizedStepSize() const override
    {
        using q_t = datamodel::pmd::Quantization;
        // these scales quantize in display units, not stored ones
        auto plain = description.displayScale != datamodel::pmd::CUBED_AS_DECIBEL &&
                     description.displayScale != datamodel::pmd::SCALED_OFFSET_EXP;
        if (plain && description.quantization == q_t::CUSTOM_INTERVAL &&
            description.quantizationParam > 0)
            return description.quantizationParam;
        if (plain && description.quantization == q_t::CUSTOM_STEP_COUNT &&
            description.quantizationParam > 0)
            return getMinMaxRange() / description.quantizationParam;
        return getMinMaxRange() / 10.f;
    }
    float getWheelNotchStepSize() const override
    {
        // a synced value snaps to the table anyway
        if (isTemposynced && isTemposynced(*this))
            return 0.f;
        return description.wheelNotchStep;
    }

    bool isBipolar() const override { return description.isBipolar(); }

    void andThenOnGui(std::function<void(const PayloadDataAttachment &)> f)
    {
        auto orig = onGuiValueChanged;
        onGuiValueChanged = [f, orig](auto &at) {
            if (orig)
                orig(at);
            if (f)
                f(at);
        };
    }

    void setTemposyncFunction(std::function<bool(const PayloadDataAttachment &at)> f)
    {
        assert(description.canTemposync);
        isTemposynced = f;
    }

    sst::basic_blocks::params::ParamMetaData::FeatureState getFeatureState() const
    {
        auto res = sst::basic_blocks::params::ParamMetaData::FeatureState();

        if (isTemposynced)
            res = res.withTemposync(isTemposynced(*this));

        return res;
    }
};

template <typename Under> struct DiscreteFromFloatAdapterAttachment : sst::jucegui::data::Discrete
{
    Under &value;
    DiscreteFromFloatAdapterAttachment(Under &v) : value(v) {}

    std::string getLabel() const override { return value.getLabel(); }
    int getValue() const override { return (int)std::round(value.getValue()); }
    int getDefaultValue() const override { return (int)std::round(value.getDefaultValue()); };
    void setValueFromGUI(const int &f) override { value.setValueFromGUI(f); }
    void setValueFromModel(const int &f) override { value.setValueFromModel(f); }
    std::string getValueAsStringFor(int i) const override { return value.getValueAsStringFor(i); }
    std::string getValueAsString() const override { return value.getValueAsString(); }
    void setValueAsString(const std::string &s) override { value.setValueAsString(s); }
    bool trySetValueAsString(const std::string &s) override { return value.trySetValueAsString(s); }
    int getMin() const override { return (int)std::round(value.getMin()); }
    int getMax() const override { return (int)std::round(value.getMax()); }

    void jog(int dir) override
    {
        auto v = getValue();
        v += dir;
        if (v >= getMax())
            v = 0;
        if (v < 0)
            v = getMax() - 1;

        // overshoot so I can be subsequently rounded to the correct spot
        value.setValueFromGUI(v + dir * 0.001);
    }
};

template <typename Payload, typename ValueType = int32_t>
struct DiscretePayloadDataAttachment : sst::jucegui::data::Discrete
{
    typedef Payload payload_t;
    typedef ValueType value_t;
    typedef DiscretePayloadDataAttachment<Payload, ValueType> onGui_t;

    ValueType &value;
    ValueType prevValue;
    std::string label;
    std::function<void(const onGui_t &at)> onGuiValueChanged;
    // when set, widget begin-edit sends the tagged undo snapshot message
    std::function<void()> sendBeginEdit{nullptr};

    DiscretePayloadDataAttachment(const datamodel::pmd &cd,
                                  std::function<void(const onGui_t &at)> oGVC, ValueType &v)
        : description(cd), value(v), prevValue(v), label(cd.name),
          onGuiValueChanged(std::move(oGVC))
    {
    }

    DiscretePayloadDataAttachment(const datamodel::pmd &cd, ValueType &v)
        : description(cd), value(v), prevValue(v), label(cd.name), onGuiValueChanged(nullptr)
    {
    }

    // TODO maybe. For now we have these descriptions as constexpr
    // in the code and apply them directly in many cases. We could
    // stream each and every one but don't. Maybe fix that one day.
    // Would def need to fix that to make web ui consistent if we write it
    datamodel::pmd description;

    std::string getLabel() const override { return label; }
    int getValue() const override { return (int)value; }
    void setValueFromGUI(const int &f) override
    {
        prevValue = value;
        value = (ValueType)f;
        if (onGuiValueChanged)
            onGuiValueChanged(*this);
    }
    void setValueFromModel(const int &f) override
    {
        prevValue = value;
        value = (ValueType)f;

        for (auto *l : guilisteners)
            l->dataChanged();
    }

    int getMin() const override { return (int)description.minVal; }
    int getMax() const override { return (int)description.maxVal; }
    int getDefaultValue() const override { return (int)description.defaultVal; }

    sst::basic_blocks::params::ParamMetaData::FeatureState getFeatureState() const
    {
        return sst::basic_blocks::params::ParamMetaData::FeatureState();
    }

    std::function<std::string(int)> valueToString{nullptr};

    /*
     * A pmd that carries display labels must declare supportsStringConversion, or
     * it renders here as a raw integer. Note asBool() alone does NOT set it, so a
     * labelled bool wants asOnOffBool() (custom min/max displays still win over
     * the on/off map -- see ParamMetaData::valueToString, the BOOL branch).
     */
    std::string getValueAsStringFor(int i) const override
    {
        if (description.supportsStringConversion)
        {
            auto res = description.valueToString((float)i, getFeatureState());
            if (res.has_value())
                return *res;
        }
        if (valueToString)
            return valueToString(i);
        return sst::jucegui::data::Discrete::getValueAsStringFor(i);
    }

    std::string getValueAsStringWithoutUnitsFor(int i) const override
    {
        if (description.supportsStringConversion)
        {
            auto res = description.valueToString((float)i, getFeatureState().withNoUnits(true));
            if (res.has_value())
                return *res;
        }
        if (valueToString)
            return valueToString(i);
        return sst::jucegui::data::Discrete::getValueAsStringWithoutUnitsFor(i);
    }

    std::optional<std::string> getValueAlternateAsStringFor(int i) const override
    {
        if (description.supportsStringConversion)
            return description.valueToAlternateString((float)i, getFeatureState());
        return std::nullopt;
    }

    // how the change in flight was typed, so a selection-wide edit can tell N from +N
    enum struct Typein
    {
        NOT_TYPED,
        TYPED_VALUE,
        TYPED_SHIFT
    };
    Typein typein{Typein::NOT_TYPED};
    bool acceptsRelativeTypein{false};

    std::function<std::optional<float>(const std::string &)> stringToValue{nullptr};
    void setValueAsString(const std::string &s) override { trySetValueAsString(s); }
    bool trySetValueAsString(const std::string &s) override
    {
        struct TypeinGuard
        {
            Typein &t;
            TypeinGuard(Typein &t, Typein v) : t(t) { t = v; }
            ~TypeinGuard() { t = Typein::NOT_TYPED; }
        };

        if (acceptsRelativeTypein)
        {
            auto d = parseRelativeTypein(s);
            if (d.has_value())
            {
                TypeinGuard g(typein, Typein::TYPED_SHIFT);
                setValueFromGUI((int)std::clamp<int64_t>((int64_t)value + *d,
                                                         std::numeric_limits<int>::min(),
                                                         std::numeric_limits<int>::max()));
                return true;
            }
        }
        TypeinGuard g(typein, Typein::TYPED_VALUE);
        if (description.supportsStringConversion)
        {
            auto res = valueFromStringClamped(description, s);
            if (!res.has_value())
                return false;
            setValueFromGUI((int)std::round(*res));
            return true;
        }
        if (stringToValue)
        {
            auto f = stringToValue(s);
            if (f.has_value())
            {
                setValueFromGUI((int)std::round(*f));
                return true;
            }
        }
        sst::jucegui::data::Discrete::setValueAsString(s);
        return true;
    }

    void andThenOnGui(std::function<void(const DiscretePayloadDataAttachment &)> f)
    {
        auto orig = onGuiValueChanged;
        onGuiValueChanged = [f, orig](auto &at) {
            if (orig)
                orig(at);
            if (f)
                f(at);
        };
    }
};

template <typename Payload>
struct BooleanPayloadDataAttachment : DiscretePayloadDataAttachment<Payload, bool>
{
    using payload_t = Payload;
    using value_t = bool;
    using parent_t = DiscretePayloadDataAttachment<Payload, bool>;

    BooleanPayloadDataAttachment(
        const std::string &l,
        std::function<void(const DiscretePayloadDataAttachment<Payload, bool> &at)> oGVC, bool &v)
        : parent_t(datamodel::pmd().withType(datamodel::pmd::BOOL).withName(l), oGVC, v)
    {
    }

    BooleanPayloadDataAttachment(const std::string &p, bool &v)
        : DiscretePayloadDataAttachment<Payload, bool>(datamodel::pmd().asBool().withName(p), v)
    {
    }
    BooleanPayloadDataAttachment(const datamodel::pmd &p, bool &v)
        : DiscretePayloadDataAttachment<Payload, bool>(p, v)
    {
    }

    int getMin() const override { return (int)0; }
    int getMax() const override { return (int)1; }
    int getValue() const override
    {
        if (isInverted)
            return !parent_t::getValue();
        else
            return parent_t::getValue();
    }
    void setValueFromGUI(const int &f) override
    {
        if (isInverted)
            parent_t::setValueFromGUI(!f);
        else
            parent_t::setValueFromGUI(f);
    }

    // Don't override setValueFromModel since invert is a gui-side only concept. I think.

    std::string getValueAsStringFor(int i) const override
    {
        if (isInverted)
            return i == 0 ? "On" : "Off";
        else
            return i == 0 ? "Off" : "On";
    }

    bool isInverted{false};
};

struct DirectBooleanPayloadDataAttachment : sst::jucegui::data::Discrete
{
    bool &value;
    std::function<void(const bool)> callback;
    DirectBooleanPayloadDataAttachment(std::function<void(const bool val)> oGVC, bool &v)
        : callback(oGVC), value(v)
    {
    }

    std::string label{"Bool"};
    std::string getLabel() const override { return label; }
    int getValue() const override { return value ? 1 : 0; }
    void setValueFromGUI(const int &f) override
    {
        value = f;
        callback(f);
    }
    void setValueFromModel(const int &f) override
    {
        value = f;
        for (auto *l : guilisteners)
            l->dataChanged();
    }

    int getMin() const override { return (int)0; }
    int getMax() const override { return (int)1; }

    std::string getValueAsStringFor(int i) const override { return i == 0 ? "Off" : "On"; }
};

struct SamplePointDataAttachment : sst::jucegui::data::Discrete
{
    int64_t &value;
    std::string label;
    int64_t sampleCount{0};
    std::function<void(const SamplePointDataAttachment &)> onGuiChanged{nullptr};
    std::function<int64_t(int64_t)> precheckGuiAdjust{nullptr};

    // Frames advanced per jog. 0 => auto (sampleCount / 4096), so one wheel notch
    // or arrow key is a useful nudge regardless of sample length. Left settable so
    // a future waveform-zoom hook can drive it; shift-drag still gives one frame.
    int64_t jogIncrement{0};

    SamplePointDataAttachment(int64_t &v,
                              std::function<void(const SamplePointDataAttachment &)> ogc)
        : value(v), onGuiChanged(ogc)
    {
        setJogWrapsAtEnd(false);
    }

    int getValue() const override { return (int)value; }
    std::string getValueAsStringFor(int i) const override
    {
        if (i < 0)
            return "";
        return fmt::format("{}", (int64_t)i);
    }
    void setValueFromGUI(const int &fi) override
    {
        int64_t f = fi;
        if (precheckGuiAdjust)
        {
            f = precheckGuiAdjust(f);
        }
        value = f;
        if (onGuiChanged)
            onGuiChanged(*this);
    }
    std::string getLabel() const override { return label; }
    int getMin() const override { return -1; }
    // clamp the (int64) frame count into int range rather than narrowing silently;
    // >2^31 frames is ~12h at 48k and not a practical sample length.
    int getMax() const override
    {
        return (int)std::min<int64_t>(sampleCount, std::numeric_limits<int>::max());
    }
    int getDefaultValue() const override { return 0; }

    // when set, a typed +N/-N goes here rather than landing as a value
    std::function<void(int64_t)> onRelativeTypein{nullptr};
    void setValueAsString(const std::string &s) override { trySetValueAsString(s); }
    bool trySetValueAsString(const std::string &s) override
    {
        if (onRelativeTypein)
        {
            auto d = parseRelativeTypein(s);
            if (d.has_value())
            {
                onRelativeTypein(*d);
                return true;
            }
        }
        sst::jucegui::data::Discrete::setValueAsString(s);
        return true;
    }

    void jog(int dir) override
    {
        auto inc = jogIncrement > 0 ? jogIncrement : std::max<int64_t>(1, sampleCount / 4096);
        auto nv = std::clamp<int64_t>(value + (int64_t)dir * inc, getMin(), getMax());
        setValueFromGUI((int)nv);
    }

    void setValueFromModel(const int &f) override
    {
        value = (int64_t)f;
        for (auto *l : guilisteners)
            l->dataChanged();
    }
};

template <typename A, typename Msg, typename ABase = A> struct SingleValueFactory
{
    template <typename W, typename... Args>
    static std::pair<std::unique_ptr<A>, std::unique_ptr<W>>
    attachR(const datamodel::pmd &md, const typename A::payload_t &p, typename A::value_t &val,
            app::HasEditor *e, Args... args)
    {
        auto att = std::make_unique<A>(md, val);
        configureUpdater<Msg, A, ABase>(*att, p, e, std::forward<Args>(args)...);
        auto wid = std::make_unique<W>();
        wid->setSource(att.get());

        auto showTT = std::is_same_v<
            typename std::remove_cv<typename std::remove_reference<decltype(val)>::type>::type,
            float>;
        constexpr bool isText =
            std::is_same_v<W, sst::jucegui::components::DraggableTextEditableValue> ||
            std::is_same_v<W, sst::jucegui::components::DraggableTextEditableDiscreteValue>;

        if constexpr (isText)
        {
            // A draggable text value drags/types like a plain control, so wire its
            // begin/end-edit (which drives the undo gesture) and tooltips, then
            // override the popup to open the inline editor instead of a menu.
            if (showTT)
                e->setupFloatWidget(wid.get(), att.get());
            else
                e->setupIntWidget(wid.get(), att.get());
            wid->onPopupMenu = [sw = juce::Component::SafePointer(wid.get())](auto &m) {
                if (sw)
                    sw->activateEditor();
            };
        }
        else if (showTT)
        {
            e->setupFloatWidget(wid.get(), att.get());
        }
        else
        {
            e->setupIntWidget(wid.get(), att.get());
        }
        e->addSubscription(val, att);

        return {std::move(att), std::move(wid)};
    }

    template <typename... Args>
    static std::unique_ptr<A> attachOnly(const typename A::payload_t &p, typename A::value_t &val,
                                         app::HasEditor *e, Args... args)
    {
        auto md = scxt::datamodel::describeValue(p, val);

        auto att = std::make_unique<A>(md, val);
        configureUpdater<Msg, A, ABase>(*att, p, e, std::forward<Args>(args)...);

        e->addSubscription(val, att);
        return std::move(att);
    }

    template <typename W, typename... Args>
    static void attach(const typename A::payload_t &p, typename A::value_t &val, app::HasEditor *e,
                       std::unique_ptr<A> &aRes, std::unique_ptr<W> &wRes, Args... args)
    {
        auto md = scxt::datamodel::describeValue(p, val);

        auto [a, w] = attachR<W>(md, p, val, e, std::forward<Args>(args)...);
        aRes = std::move(a);
        wRes = std::move(w);
    }

    template <typename W, typename... Args>
    static void attach(const datamodel::pmd &md, const typename A::payload_t &p,
                       typename A::value_t &val, app::HasEditor *e, std::unique_ptr<A> &aRes,
                       std::unique_ptr<W> &wRes, Args... args)
    {
        auto [a, w] = attachR<W>(md, p, val, e, std::forward<Args>(args)...);
        aRes = std::move(a);
        wRes = std::move(w);
    }

    template <typename W, typename... Args>
    static void attachAndAdd(const datamodel::pmd &md, const typename A::payload_t &p,
                             typename A::value_t &val, app::HasEditor *e, std::unique_ptr<A> &aRes,
                             std::unique_ptr<W> &wRes, Args... args)
    {
        auto [a, w] = attachR<W>(md, p, val, e, std::forward<Args>(args)...);
        aRes = std::move(a);
        wRes = std::move(w);
        auto jc = dynamic_cast<juce::Component *>(e);
        assert(jc);
        if (jc)
        {
            jc->addAndMakeVisible(*wRes);
        }
    }

    template <typename W, typename... Args>
    static void attachAndAdd(const typename A::payload_t &p, typename A::value_t &val,
                             app::HasEditor *e, std::unique_ptr<A> &aRes, std::unique_ptr<W> &wRes,
                             Args... args)
    {
        auto md = scxt::datamodel::describeValue(p, val);
        attachAndAdd(md, p, val, e, aRes, wRes, std::forward<Args>(args)...);
    }

    template <typename W, typename... Args>
    static void attachLabelAndAdd(const datamodel::pmd &md, const typename A::payload_t &p,
                                  typename A::value_t &val, app::HasEditor *e,
                                  std::unique_ptr<A> &aRes, std::unique_ptr<W> &wRes,
                                  const std::string &lab, Args... args)
    {
        assert(!wRes);
        wRes = std::make_unique<W>();

        attachAndAdd(md, p, val, e, aRes, wRes->item, std::forward<Args>(args)...);

        using labUPType = decltype(W::label);
        using labType = typename labUPType::element_type;
        wRes->label = std::make_unique<labType>();
        wRes->label->setText(lab);
        auto jc = dynamic_cast<juce::Component *>(e);
        assert(jc);
        if (jc)
        {
            jc->addAndMakeVisible(*(wRes->label));
        }
    }

    template <typename W, typename... Args>
    static void attachLabelAndAdd(const typename A::payload_t &p, typename A::value_t &val,
                                  app::HasEditor *e, std::unique_ptr<A> &aRes,
                                  std::unique_ptr<W> &wRes, const std::string &lab, Args... args)
    {
        auto md = scxt::datamodel::describeValue(p, val);
        attachLabelAndAdd(md, p, val, e, aRes, wRes, lab, std::forward<Args>(args)...);
    }
};

struct DummyContinuous : sst::jucegui::data::Continuous
{
    float f{0.5};
    bool bip{false};
    std::string lab{"Unimpl"};
    virtual float getValue() const override { return f; }
    virtual void setValueFromGUI(const float &fv) override
    {
        if (!everEdited && onFirstEdit)
            onFirstEdit();
        f = fv;
        everEdited = true;
    }
    virtual void setValueFromModel(const float &fv) override { f = fv; };
    virtual float getDefaultValue() const override { return 0.5f; };
    virtual bool isBipolar() const override { return bip; }
    float getMin() const override { return isBipolar() ? -1 : 0; }

    std::string getValueAsStringFor(float f) const override { return fmt::format("{:.2f}", f); }

    virtual std::string getLabel() const override
    {
        if (lab != "Unimpl")
            return lab + " (Unimplemented)";
        return lab;
    };

    std::function<void()> onFirstEdit{nullptr};
    bool everEdited{false};
};

template <typename T>
std::unique_ptr<T> makeConnectedToDummy(uint32_t index, const std::string &lab, float initVal,
                                        bool isBip, std::function<void()> onFirstEdit)
{
    static std::unordered_map<uint32_t, std::unique_ptr<DummyContinuous>> dummyMap;

    auto res = std::make_unique<T>();

    DummyContinuous *thisWillLeak{nullptr};
    auto dmp = dummyMap.find(index);
    if (dmp != dummyMap.end())
    {
        thisWillLeak = dmp->second.get();
    }
    else
    {
        auto tmp = std::make_unique<DummyContinuous>();
        thisWillLeak = tmp.get();

        thisWillLeak->f = initVal;
        thisWillLeak->bip = isBip;
        thisWillLeak->lab = lab;
        thisWillLeak->onFirstEdit = onFirstEdit;

        dummyMap[index] = std::move(tmp);
        std::string s;

        auto t = index;
        for (int i = 0; i < 4; ++i)
        {
            char c = (char)((t & 0xFF000000) >> 24);
            s += c;
            t = t << 8;
        }
    }

    res->setSource(thisWillLeak);
    return res;
}

template <typename A, typename Msg>
using BooleanSingleValueFactory =
    SingleValueFactory<A, Msg, DiscretePayloadDataAttachment<typename A::payload_t, bool>>;

} // namespace scxt::ui::connectors
#endif // SHORTCIRCUIT_PAYLOADDATAATTACHMENT_H
