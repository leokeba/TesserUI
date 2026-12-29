// The widgets (section 10.3), what they share: which one draws an item, its
// row, an action's button, and what becomes of its events. Each widget is an
// entry of Widgets, in lvgl_numbers.cpp, lvgl_fields.cpp or lvgl_lists.cpp.
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

#include <chrono>

namespace tesserui {

namespace {

// How a semantic widget is drawn here (section 10.3), the nearest one when
// it has no LVGL equivalent (section 5).
enum class Draw : uint8_t { Control, WebOnly, Hidden };

Draw drawn(const Item& item, Widget& w) {
    w = item.widget;
    switch (item.widget) {
        case Widget::Element: {
            // A custom element is its tier 0 widget.
            NodeType t = item.type;
            bool range = item.hasMin && item.hasMax;
            if (item.isAction()) {
                w = Widget::Button;
            } else if (t == NodeType::Boolean) {
                w = item.editable ? Widget::Toggle : Widget::Led;
            } else if (t == NodeType::Integer || t == NodeType::Number) {
                w = !item.editable ? Widget::Readout : range ? Widget::Slider : Widget::Number;
            } else if (t == NodeType::String) {
                w = !item.editable ? Widget::Readout : item.hasOptions ? Widget::Select : Widget::Text;
            } else {
                return Draw::WebOnly;
            }
            return Draw::Control;
        }
        case Widget::Knob:
        case Widget::Gauge: {
            // Both need a range; a knob that can't be turned is a gauge.
            if (!(item.hasMin && item.hasMax && item.max > item.min)) {
                w = item.widget == Widget::Knob && item.editable ? Widget::Number : Widget::Readout;
            } else if (!item.editable) {
                w = Widget::Gauge;
            }
            return Draw::Control;
        }
        case Widget::Stepper:
            w = Widget::Number;
            return Draw::Control;
        case Widget::Radio:
            w = Widget::Select;
            return Draw::Control;
        case Widget::Timezone:
            w = Widget::Text;
            return Draw::Control;
        case Widget::Json:
        case Widget::Events:
            return Draw::Hidden;
        case Widget::File:
            return Draw::WebOnly;
        default:
            return Draw::Control;
    }
}

// ui.value "$now": this device's clock in milliseconds since 1970, as the
// browser's on the web; empty while it isn't set.
std::string clockMs() {
    using namespace std::chrono;
    int64_t ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    return ms < 1577836800000 ? std::string() : std::to_string(ms);  // before 2020
}

}  // namespace

const LvglUi::Widgets::Type& LvglUi::Widgets::of(Widget w) {
    switch (w) {
        case Widget::Toggle: return toggle;
        case Widget::Checkbox: return checkbox;
        case Widget::Led: return led;
        case Widget::Slider: return slider;
        case Widget::Knob: return knob;
        case Widget::Number: return number;
        case Widget::Bar: return bar;
        case Widget::Gauge: return gauge;
        case Widget::Chart: return chart;
        case Widget::Segmented: return segmented;
        case Widget::Select: return select;
        case Widget::Text: return text;
        case Widget::Password: return password;
        case Widget::Textarea: return textarea;
        case Widget::Flags: return flags;
        case Widget::Color: return color;
        case Widget::List:
        case Widget::Table: return list;
        default: return readout;  // what drawn() gives has an entry
    }
}

void LvglUi::Widgets::on(Bound& b, lv_obj_t* o, std::initializer_list<lv_event_code_t> codes) {
    for (lv_event_code_t code : codes) lv_obj_add_event_cb(o, onEvent, code, &b);
}

void LvglUi::Widgets::onDrag(Bound& b, lv_obj_t* o) {
    on(b, o, {LV_EVENT_VALUE_CHANGED, LV_EVENT_RELEASED});
    if (!b.item->confirm.empty()) on(b, o, {LV_EVENT_PRESS_LOST});  // held until let go, or put back
}

void LvglUi::Widgets::able(lv_obj_t* o, bool on) {
    if (on) {
        lv_obj_remove_state(o, LV_STATE_DISABLED);
    } else {
        lv_obj_add_state(o, LV_STATE_DISABLED);
    }
}

void LvglUi::Widgets::ableInside(Bound& b, bool on) {
    uint32_t n = lv_obj_get_child_count(b.control);
    for (uint32_t i = 0; i < n; i++) able(lv_obj_get_child(b.control, static_cast<int32_t>(i)), on);
}

model::Widget LvglUi::inputOf(const Bound& b) { return b.forAction ? b.fieldWidget : b.widget; }

void LvglUi::sync(Bound& b) {
    if (!b.item || b.section || b.forAction || b.pending > 0 || b.edited || b.unsent || typing_ == &b || (!b.control && !b.value)) return;
    if (b.widget == Widget::Link) {
        if (b.value) showSummary(b);
        return;
    }
    if (b.item->isAction()) return;
    // An action argument's fields have no value to follow.
    if (b.draft && drafts_[b.draft - 1].action) return;
    JsonVariantConst v = valueAt(b.item->path);
    if (v.isUnbound()) return;
    std::string json;
    serializeJson(v, json);
    if (json == b.shown) return;
    if (Widgets::of(b.widget).show(*this, b, v)) b.shown = json;
}

void LvglUi::leaf(lv_obj_t* parent, const Item& item) {
    if (item.isAction()) {
        action(parent, item);
        return;
    }
    if (item.widget == Widget::List || item.widget == Widget::Table) {
        list(parent, item);
        return;
    }
    if (item.widget == Widget::Log) {
        log(parent, item);
        return;
    }
    Widget w;
    Draw d = drawn(item, w);
    if (d == Draw::Hidden) return;
    if (d == Draw::WebOnly) {
        webOnly(parent, item.label);
        return;
    }
    const Widgets::Type& type = Widgets::of(w);
    // A read-only string can be long (a log's tail, a message): it takes a
    // line of its own and wraps, where a number's readout sits beside its
    // label. One that fits stays beside the label.
    bool column = type.traits & Widgets::kOwnLine;
    if (!column && w == Widget::Readout && item.schemaType == NodeType::String) {
        JsonVariantConst v = valueAt(item.path);
        std::string shown = v.isUnbound() || v.isNull() ? std::string() : text(v);
        int32_t avail = lv_display_get_horizontal_resolution(display_) - 2 * m_.pad - 2 * m_.cardPad;
        column = textWidth(shown, font_) > avail - textWidth(item.label, font_) - 12;
    }
    if (!column) {
        // A label and its control on one line, as the web puts them, unless
        // the control leaves the label too little: then the control takes
        // the line under it. Shrinking the label instead broke long words
        // per character ("T a r g e t").
        int32_t avail = lv_display_get_horizontal_resolution(display_) - 2 * m_.pad - 2 * m_.cardPad;
        if (textWidth(item.label, font_) + 6 + (type.width ? type.width(*this, item) : 0) > avail) column = true;
    }
    lv_obj_t* r = row(parent, column);
    lv_obj_t* top = column ? row(r, false) : r;
    label(top, item.label, true);
    Bound& b = bind(item, r);
    b.beside = top;
    if ((type.traits & Widgets::kValueText) && !(w == Widget::Chart && item.schemaType == NodeType::Array)) {
        b.value = lv_label_create(top);
        setLabel(b.value, "\xE2\x80\x93");  // – until the value comes
        if (item.style == "warning") lv_obj_set_style_text_color(b.value, lv_palette_main(LV_PALETTE_AMBER), 0);
        if (w == Widget::Readout && column) {
            // Down its own line: the whole value, wrapped.
            lv_obj_set_width(b.value, LV_PCT(100));
            lv_label_set_long_mode(b.value, LV_LABEL_LONG_MODE_WRAP);
        }
    }
    control(b, column ? r : top, w);
    if (w == Widget::Password || (item.secret && (w == Widget::Text || w == Widget::Textarea))) eye(b, top);
    // A kept-alive number gets a way back to 0: dragging to exactly 0 is hard.
    if (item.keepalive && item.editable && item.type != NodeType::Boolean && !b.draft) {
        b.zero = lv_button_create(top);
        lv_obj_set_size(b.zero, m_.button, m_.button);
        lv_obj_t* z = lv_label_create(b.zero);
        lv_label_set_text(z, "0");
        lv_obj_center(z);
        lv_obj_add_event_cb(b.zero, onEvent, LV_EVENT_CLICKED, &b);
        focusable(b.zero);
    }
}

void LvglUi::control(Bound& b, lv_obj_t* parent, Widget w) {
    const Widgets::Type& type = Widgets::of(w);
    b.widget = w;
    if (!type.draw) return;  // a readout: its text is beside the label
    b.control = type.draw(*this, b, parent);
    if (!(type.traits & Widgets::kNoFocus)) focusable(b.control);
}

void LvglUi::action(lv_obj_t* parent, const Item& item) {
    // An object argument: its fields, then the button (section 4). Raw JSON
    // ones are hidden on LCD.
    if (item.type == NodeType::Object && item.value.empty()) {
        params(parent, item);
        return;
    }
    if (item.hasField && item.field == Widget::Json) return;
    Widget field = Widget::Readout;
    bool hasField = false;
    if (item.hasField) {
        Item probe = item;
        probe.widget = item.field;
        Draw d = drawn(probe, field);
        if (d != Draw::Control || field == Widget::Readout || field == Widget::Led || field == Widget::Bar ||
            field == Widget::Gauge) {
            webOnly(parent, item.label);
            return;
        }
        hasField = true;
    }
    lv_obj_t* r = row(parent, true);
    Bound& b = bind(item, r);
    b.widget = item.widget;
    lv_obj_t* line = r;
    if (hasField) {
        // The argument's input, then the button.
        b.forAction = true;
        const Widgets::Type& type = Widgets::of(field);
        bool own = (type.traits & Widgets::kOwnLine) && field != Widget::Text && field != Widget::Password;
        if (own) {
            lv_obj_t* top = row(r, false);
            label(top, item.label, true);
            if (field == Widget::Slider) {
                b.value = lv_label_create(top);
                setLabel(b.value, "");
            }
            control(b, r, field);
            line = row(r, false);
        } else {
            line = row(r, false);
            control(b, line, field);
            if (field == Widget::Password || (item.secret && field == Widget::Text)) eye(b, line);
        }
        // A slider starts at its lowest, a number at 0.
        if (type.put) type.put(*this, b, field == Widget::Number || !item.hasMin ? clampTo(item, 0) : item.min);
        b.widget = item.widget;  // events of the field come with the action's widget
        b.fieldWidget = field;
    } else {
        line = row(r, false);
    }
    b.button = lv_button_create(line);
    if (hasField) {
        lv_obj_set_flex_grow(b.button, 1);
    } else {
        lv_obj_set_width(b.button, LV_PCT(100));
    }
    if (item.style == "danger") lv_obj_set_style_bg_color(b.button, lv_palette_main(LV_PALETTE_RED), 0);
    lv_obj_t* t = lv_label_create(b.button);
    setLabel(t, item.label.c_str());
    lv_obj_center(t);
    if (item.widget == Widget::Hold) {
        for (lv_event_code_t code : {LV_EVENT_PRESSED, LV_EVENT_RELEASED, LV_EVENT_PRESS_LOST}) {
            lv_obj_add_event_cb(b.button, onEvent, code, &b);
        }
    } else {
        lv_obj_add_event_cb(b.button, onEvent, LV_EVENT_CLICKED, &b);
    }
    focusable(b.button);
    b.result = lv_label_create(r);
    lv_obj_set_width(b.result, LV_PCT(100));
    lv_label_set_long_mode(b.result, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_opa(b.result, LV_OPA_80, 0);
    lv_obj_set_hidden(b.result, true);
}

void LvglUi::onEvent(lv_event_t* e) {
    Bound* b = static_cast<Bound*>(lv_event_get_user_data(e));
    b->ui->event(*b, e);
}

std::string LvglUi::controlJson(const Bound& b) {
    const Widgets::Type& type = Widgets::of(inputOf(b));
    return type.read ? type.read(b) : std::string();
}

void LvglUi::event(Bound& b, lv_event_t* e) {
    lv_event_code_t code = lv_event_get_code(e);
    lv_obj_t* target = lv_event_get_target_obj(e);
    if (code == LV_EVENT_FOCUSED) {
        // An encoder's press puts a field in edit mode (and focuses it
        // again) rather than clicking it: the keyboard then.
        if (!useGroup_ || !lv_group_get_editing(group_) || lv_group_get_focused(group_) != target || typing_) return;
        code = LV_EVENT_CLICKED;
    }
    if (b.eye && target == b.eye) {
        bool hidden = lv_textarea_get_password_mode(b.control);
        lv_textarea_set_password_mode(b.control, !hidden);
        setLabel(lv_obj_get_child(b.eye, 0), hidden ? LV_SYMBOL_EYE_CLOSE : LV_SYMBOL_EYE_OPEN);
        return;
    }
    if (b.widget == Widget::Link) {
        route_.push_back(b.target);
        requestShow();
        return;
    }
    if (b.draftApply) {
        submitDraft(b.draftApply - 1);
        return;
    }
    if (b.draftReset) {
        resetDraft(b.draftReset - 1);
        return;
    }
    const Item& item = *b.item;
    if (target == b.button) {
        if (item.widget == Widget::Hold) {
            if (code == LV_EVENT_PRESSED) {
                if (b.release) lv_timer_delete(b.release);
                b.release = nullptr;
                b.releases = 0;
                call(b, "true");
                if (!b.hold) {
                    b.hold = lv_timer_create(
                        [](lv_timer_t* t) {
                            Bound* hb = static_cast<Bound*>(lv_timer_get_user_data(t));
                            if (!hb->ui->offline_) hb->ui->call(*hb, "true");
                        },
                        item.keepalive ? item.keepalive : 300, &b);
                }
            } else {
                if (b.hold) lv_timer_delete(b.hold);
                b.hold = nullptr;
                call(b, "false");
            }
            return;
        }
        std::string arg = "null";
        if (item.value == "\"$now\"") {
            arg = clockMs();
            if (arg.empty()) {
                toast("This screen's clock isn't set", true);
                return;
            }
        } else if (!item.value.empty()) {
            arg = item.value;
        } else if (b.forAction) {
            arg = controlJson(b);
            if (arg.empty()) {
                toast(item.label + ": enter a value first", true);
                return;
            }
        }
        confirmThen(b, arg);
        return;
    }
    if (target == b.zero && b.zero) {
        const Widgets::Type& type = Widgets::of(b.widget);
        if (type.put) type.put(*this, b, clampTo(item, 0));
        commit(b, numberJson(item, clampTo(item, 0)));
        return;
    }
    const Widgets::Type& type = Widgets::of(inputOf(b));
    if (type.event) {
        type.event(*this, b, code, target);
    } else if (code == LV_EVENT_VALUE_CHANGED && !b.forAction) {
        commit(b, controlJson(b));
    }
}

// A slider, a knob or a color was moved: written on the way, at most every
// kThrottleMs, and where it is let go.
void LvglUi::moved(Bound& b, lv_event_code_t code) {
    if (b.forAction) return;
    if (b.draft) {
        commit(b, controlJson(b));
        return;
    }
    if (!b.item->confirm.empty()) {
        // Asked once, when it is let go: nothing is sent on the way.
        if (code == LV_EVENT_VALUE_CHANGED) {
            b.unsent = true;
        } else if (b.unsent && code == LV_EVENT_RELEASED) {
            commit(b, controlJson(b));
        } else if (b.unsent) {
            restore(b);  // the page scrolled away under the finger
        }
        return;
    }
    uint32_t now = lv_tick_get();
    if (code == LV_EVENT_RELEASED) {
        b.dirty = false;
        std::string json = controlJson(b);
        if (json != b.sent || b.shown != json) write(b, json);
    } else if (now - b.lastSent >= kThrottleMs) {
        std::string json = controlJson(b);
        if (json != b.sent) write(b, json);
    } else {
        b.dirty = true;  // sent from loop() when the throttle allows
    }
}

// A field's events: a tap opens the keyboard, whose keys end it.
void LvglUi::typed(Bound& b, lv_event_code_t code, bool numeric) {
    if (code == LV_EVENT_CLICKED) {
        keyboard(b, b.control, numeric);
    } else {
        textDone(b, code == LV_EVENT_READY);
    }
}

void LvglUi::textDone(Bound& b, bool ok) {
    hideKeyboard();
    lv_obj_remove_state(b.control, LV_STATE_FOCUSED);
    if (ok && inputOf(b) == Widget::Number) numberUnit(b, strtod(lv_textarea_get_text(b.control), nullptr));
    if (b.forAction) return;
    if (b.draft) {
        if (ok) {
            commit(b, controlJson(b));
        } else if (!b.edited) {
            b.shown.clear();
            sync(b);
        }
        return;
    }
    if (!ok) {
        // Cancelled: the value again.
        b.shown.clear();
        if (b.item->secret) clearSecret(b);
        sync(b);
        return;
    }
    std::string json = controlJson(b);
    if (json.empty()) {
        b.shown.clear();
        sync(b);
        return;
    }
    commit(b, json);
    if (b.item->secret) clearSecret(b);
}

}  // namespace tesserui

#endif
