// The widgets (section 10.3): drawing one, showing its value, reading it back,
// and what its events do.
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

#include <chrono>

namespace tesserui {

namespace {

std::string jsonString(std::string_view s) {
    JsonDocument d;
    d.set(s);
    std::string out;
    serializeJson(d, out);
    return out;
}

// The integers a double holds exactly go to 2^53.
constexpr double kMaxExact = 9007199254740991.0;

// Digits JSON takes as they are, with a sign or not.
bool integerText(const char* s) {
    if (*s == '-') s++;
    return *s >= '1' && *s <= '9' && s[strspn(s, "0123456789")] == '\0';
}

// Slider and bar positions are integers: value units times this.
double scaleFor(const Item& i) {
    if (i.type == NodeType::Integer) return 1;
    double s = pow(10, i.precision >= 0 ? i.precision : 2);
    double m = fmax(fabs(i.min), fabs(i.max));
    while (s > 1 && m * s > 1e9) s /= 10;
    return s;
}

// Being moved by a finger: notifications don't move it until it lifts.
bool dragged(lv_obj_t* o) { return isArc(o) ? lv_obj_has_state(o, LV_STATE_PRESSED) : lv_slider_is_dragged(o); }

// A gauge's filled part of its dial: one style per arc width, shared.
const lv_style_t* gaugeFill(int32_t width) {
    static lv_style_t styles[2];
    static int32_t widths[2] = {0, 0};
    for (int i = 0; i < 2; i++) {
        if (widths[i] == width) return &styles[i];
        if (widths[i] == 0) {
            lv_style_init(&styles[i]);
            lv_style_set_arc_color(&styles[i], lv_palette_main(LV_PALETTE_BLUE));
            lv_style_set_arc_width(&styles[i], width);
            lv_style_set_arc_opa(&styles[i], LV_OPA_COVER);  // not the track's
            widths[i] = width;
            return &styles[i];
        }
    }
    return &styles[0];
}

// A detent at 0 (section 5.1): a range spanning 0 dragged within 2.5 % of
// its width from 0 gives exactly 0, so a motor can be dragged back to a
// stop. Encoder steps and typed values aren't snapped.
bool atDetent(const Item& i, double v) {
    return i.hasMin && i.hasMax && i.min < 0 && i.max > 0 && fabs(v) <= 0.025 * (i.max - i.min);
}

double snap(const Item& i, double v) {
    if (i.hasStep && i.step > 0) {
        double base = i.hasMin ? i.min : 0;
        v = base + round((v - base) / i.step) * i.step;
    }
    return clampTo(i, v);
}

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

bool twoLines(Widget w) {
    return w == Widget::Slider || w == Widget::Bar || w == Widget::Segmented || w == Widget::Text ||
           w == Widget::Password || w == Widget::Textarea || w == Widget::Chart || w == Widget::Flags ||
           w == Widget::Color;
}

// How wide `t` is in `font`, to decide whether a label and its control fit
// on one line before LVGL lays them out.
int32_t textWidth(const std::string& t, const lv_font_t* font) {
    lv_point_t size = {0, 0};
    lv_txt_get_size(&size, t.c_str(), font, 0, 0, LV_COORD_MAX, LV_TEXT_FLAG_NONE);
    return size.x;
}

// "#rrggbb", or 0xRRGGBB as an integer.
void colorOf(JsonVariantConst v, uint8_t rgb[3]) {
    uint32_t c = 0;
    if (v.is<const char*>()) {
        const char* t = v.as<const char*>();
        if (t[0] == '#' && strlen(t) == 7) c = static_cast<uint32_t>(strtoul(t + 1, nullptr, 16));
    } else {
        c = v.as<uint32_t>();
    }
    rgb[0] = static_cast<uint8_t>(c >> 16);
    rgb[1] = static_cast<uint8_t>(c >> 8);
    rgb[2] = static_cast<uint8_t>(c);
}

// A value's chart shifts: its newest point is the one before its start.
uint32_t newestId(lv_obj_t* chart, lv_chart_series_t* series) {
    uint32_t n = lv_chart_get_point_count(chart);
    return (lv_chart_get_x_start_point(chart, series) + n - 1) % n;
}

int32_t newest(lv_obj_t* chart, lv_chart_series_t* series) {
    return lv_chart_get_series_y_array(chart, series)[newestId(chart, series)];
}

// The value's range, else its points' with a margin.
void chartRange(lv_obj_t* chart, lv_chart_series_t* series, const Item& item, double scale) {
    double lo = item.min * scale, hi = item.max * scale;
    if (!(item.hasMin && item.hasMax)) {
        const int32_t* y = lv_chart_get_series_y_array(chart, series);
        bool any = false;
        for (uint32_t i = 0; i < lv_chart_get_point_count(chart); i++) {
            if (y[i] == LV_CHART_POINT_NONE) continue;
            lo = any ? fmin(lo, y[i]) : y[i];
            hi = any ? fmax(hi, y[i]) : y[i];
            any = true;
        }
        if (!any) return;
        double pad = hi > lo ? (hi - lo) * 0.1 : fabs(hi) > 0 ? fabs(hi) * 0.1 : scale;
        lo -= pad;
        hi += pad;
    }
    lv_chart_set_axis_range(chart, LV_CHART_AXIS_PRIMARY_Y, static_cast<int32_t>(floor(lo)), static_cast<int32_t>(ceil(hi)));
}

// ui.value "$now": this device's clock in milliseconds since 1970, as the
// browser's on the web; empty while it isn't set.
std::string clockMs() {
    using namespace std::chrono;
    int64_t ms = duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
    return ms < 1577836800000 ? std::string() : std::to_string(ms);  // before 2020
}

}  // namespace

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
    const Item& item = *b.item;
    switch (b.widget) {
        case Widget::Toggle:
        case Widget::Checkbox:
            if (v.as<bool>()) {
                lv_obj_add_state(b.control, LV_STATE_CHECKED);
            } else {
                lv_obj_remove_state(b.control, LV_STATE_CHECKED);
            }
            break;
        case Widget::Led: {
            // On: green (a danger, red) with the web's glow (box-shadow
            // 0 0 8px), kept inside what the row and card can draw.
            bool on = v.as<bool>();
            lv_color_t lit = lv_palette_main(item.style == "danger" ? LV_PALETTE_RED : LV_PALETTE_GREEN);
            lv_obj_set_style_bg_color(b.control, on ? lit : lv_palette_main(LV_PALETTE_GREY), 0);
            lv_obj_set_style_shadow_width(b.control, on ? 8 : 0, 0);
            lv_obj_set_style_shadow_spread(b.control, 0, 0);
            lv_obj_set_style_shadow_color(b.control, lit, 0);
            lv_obj_set_style_shadow_opa(b.control, LV_OPA_50, 0);
            break;
        }
        case Widget::Slider:
        case Widget::Knob:
            if (dragged(b.control)) return;  // the finger wins until it lifts
            setPosition(b.control, static_cast<int32_t>(lround(v.as<double>() * b.scale)));
            setLabel(b.value, model::formatValue(v, item).c_str());
            break;
        case Widget::Gauge: {
            int32_t lo = lv_scale_get_range_min_value(b.control), hi = lv_scale_get_range_max_value(b.control);
            int32_t at = static_cast<int32_t>(lround(v.as<double>() * b.scale));
            at = at < lo ? lo : at > hi ? hi : at;
            lv_scale_set_section_range(b.control, b.fill, lo, at);
            lv_scale_set_line_needle_value(b.control, b.needle, lv_obj_get_style_width(b.control, LV_PART_MAIN) / 2 - (m_.compact ? 8 : 10), at);
            setLabel(b.value, model::formatValue(v, item).c_str());
            break;
        }
        case Widget::Bar:
            lv_bar_set_value(b.control, static_cast<int32_t>(lround(v.as<double>() * b.scale)), LV_ANIM_OFF);
            setLabel(b.value, model::formatValue(v, item).c_str());
            break;
        case Widget::Number: {
            Item plain = item;
            plain.unit.clear();
            plain.labels.clear();  // the field holds the number, its label beside it
            lv_textarea_set_text(b.control, model::formatValue(v, plain).c_str());
            numberUnit(b, v.as<double>());
            break;
        }
        case Widget::Segmented: {
            lv_buttonmatrix_clear_button_ctrl_all(b.control, LV_BUTTONMATRIX_CTRL_CHECKED);
            const char* s = v.as<const char*>();
            for (size_t i = 0; s && i < item.options.size(); i++) {
                if (item.options[i].value == s) {
                    lv_buttonmatrix_set_button_ctrl(b.control, static_cast<uint32_t>(i), LV_BUTTONMATRIX_CTRL_CHECKED);
                }
            }
            break;
        }
        case Widget::Select: {
            const char* s = v.as<const char*>();
            bool found = false;
            const std::vector<model::Option>& options = b.hasChoices ? b.choices : item.options;
            for (size_t i = 0; s && i < options.size(); i++) {
                if (options[i].value == s) {
                    lv_dropdown_set_selected(b.control, static_cast<uint32_t>(i));
                    found = true;
                }
            }
            // A value that isn't among the options (a keyed list's key) is
            // shown as it is.
            b.dropdownText = found ? std::string() : text(v);
            if (!found) b.dropdownText = fit(b.dropdownText);
            lv_dropdown_set_text(b.control, found ? nullptr : b.dropdownText.c_str());
            break;
        }
        case Widget::Text:
        case Widget::Password:
        case Widget::Textarea:
            if (item.secret) break;  // never read back (section 4)
            lv_textarea_set_text(b.control, text(v).c_str());
            break;
        case Widget::List:
        case Widget::Table:
            rows(b, v);
            break;
        case Widget::Chart: {
            if (item.schemaType == NodeType::Array) {
                // The array, plotted by index.
                JsonArrayConst a = v.as<JsonArrayConst>();
                uint32_t n = static_cast<uint32_t>(a.size() < 2 ? 2 : a.size());
                lv_chart_set_point_count(b.control, n);
                lv_chart_set_all_values(b.control, b.series, LV_CHART_POINT_NONE);
                uint32_t i = 0;
                for (JsonVariantConst x : a) {
                    lv_chart_set_series_value_by_id(b.control, b.series, i++, static_cast<int32_t>(lround(x.as<double>() * b.scale)));
                }
            } else {
                // A value's history, kept while it is watched (section 7.7).
                // The newest point is now's; chartsMove() starts the next.
                int32_t at = static_cast<int32_t>(lround(v.as<double>() * b.scale));
                if (newest(b.control, b.series) == LV_CHART_POINT_NONE) {
                    lv_chart_set_next_value(b.control, b.series, at);
                    b.chartMoved = lv_tick_get();
                } else {
                    lv_chart_set_series_value_by_id(b.control, b.series, newestId(b.control, b.series), at);
                }
                setLabel(b.value, model::formatValue(v, item).c_str());
            }
            chartRange(b.control, b.series, item, b.scale);
            lv_chart_refresh(b.control);
            break;
        }
        case Widget::Flags: {
            uint32_t bits = v.as<uint32_t>();
            uint32_t n = lv_obj_get_child_count(b.control);
            for (uint32_t i = 0; i < n; i++) {
                lv_obj_t* box = lv_obj_get_child(b.control, static_cast<int32_t>(i));
                if (bits & (1u << i)) {
                    lv_obj_add_state(box, LV_STATE_CHECKED);
                } else {
                    lv_obj_remove_state(box, LV_STATE_CHECKED);
                }
            }
            break;
        }
        case Widget::Color: {
            for (uint32_t i = 0; i < 3; i++) {
                if (lv_slider_is_dragged(lv_obj_get_child(lv_obj_get_child(b.control, static_cast<int32_t>(i)), 1))) return;
            }
            uint8_t rgb[3];
            colorOf(v, rgb);
            for (uint32_t i = 0; i < 3; i++) {
                lv_slider_set_value(lv_obj_get_child(lv_obj_get_child(b.control, static_cast<int32_t>(i)), 1), rgb[i], LV_ANIM_OFF);
            }
            lv_obj_set_style_bg_color(b.swatch, lv_color_make(rgb[0], rgb[1], rgb[2]), 0);
            break;
        }
        default: {
            // A readout: enums by their labels.
            std::string t = model::formatValue(v, item);
            const char* s = v.as<const char*>();
            for (size_t i = 0; s && i < item.options.size(); i++) {
                if (item.options[i].value == s) t = item.options[i].label;
            }
            setLabel(b.value, t.c_str());
            break;
        }
    }
    b.shown = json;
}

// About how wide a control takes beside its label: enough to put the
// control under the label when a row would squeeze the label (leaf()).
int32_t LvglUi::controlWidth(model::Widget w, const model::Item& item) const {
    switch (w) {
        case model::Widget::Toggle:
            return m_.compact ? 34 : 44;
        case model::Widget::Checkbox:
            return 20;
        case model::Widget::Led:
            return 14;
        case model::Widget::Select:
            return m_.compact ? 110 : 140;
        case model::Widget::Readout:
            return 70;
        case model::Widget::Number: {
            // −, the field, its unit, +
            int32_t unit = item.unit.empty() ? 0 : textWidth(item.unit, font_) + 4;
            return m_.button + (m_.compact ? 60 : 76) + unit + m_.button + 3 * 4;
        }
        default:
            return 0;  // full width already (twoLines), or beside the label
    }
}

// Beside a secret field (section 4): a button that shows what is typed, and
// hides it again.
void LvglUi::eye(Bound& b, lv_obj_t* parent) {
    if (!b.control || !lv_obj_check_type(b.control, &lv_textarea_class)) return;
    b.eye = lv_button_create(parent);
    lv_obj_set_size(b.eye, m_.button, m_.button);
    lv_obj_t* l = lv_label_create(b.eye);
    setLabel(l, LV_SYMBOL_EYE_OPEN);
    lv_obj_center(l);
    lv_obj_add_event_cb(b.eye, onEvent, LV_EVENT_CLICKED, &b);
    focusable(b.eye);
}

// A secret sent: the field empty, and hidden again.
void LvglUi::clearSecret(Bound& b) {
    lv_textarea_set_text(b.control, "");
    if (!b.eye) return;
    lv_textarea_set_password_mode(b.control, true);
    setLabel(lv_obj_get_child(b.eye, 0), LV_SYMBOL_EYE_OPEN);
}

// Beside a number field: its value's label (ui.labels), else its unit.
void LvglUi::numberUnit(Bound& b, double v) {
    if (!b.unit) return;
    const std::string* l = model::labelOf(v, *b.item);
    setLabel(b.unit, l ? l->c_str() : b.item->unit.c_str());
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
    // A read-only string can be long (a log's tail, a message): it takes a
    // line of its own and wraps, where a number's readout sits beside its
    // label. One that fits stays beside the label.
    bool column = twoLines(w);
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
        if (textWidth(item.label, font_) + 6 + controlWidth(w, item) > avail) column = true;
    }
    lv_obj_t* r = row(parent, column);
    lv_obj_t* top = column ? row(r, false) : r;
    label(top, item.label, true);
    Bound& b = bind(item, r);
    if (w == Widget::Color) {
        b.swatch = lv_obj_create(top);
        lv_obj_set_size(b.swatch, 36, 20);
        lv_obj_set_style_radius(b.swatch, 4, 0);
        lv_obj_set_style_border_width(b.swatch, 1, 0);
        lv_obj_set_style_bg_color(b.swatch, lv_color_black(), 0);
    }
    if (w == Widget::Slider || w == Widget::Bar || w == Widget::Readout || (w == Widget::Chart && item.schemaType != NodeType::Array)) {
        b.value = lv_label_create(top);
        setLabel(b.value, "\xE2\x80\x93");  // – until the value comes
        if (item.style == "warning") lv_obj_set_style_text_color(b.value, lv_palette_main(LV_PALETTE_AMBER), 0);
        if (w == Widget::Readout && column) {
            // Down its own line: the whole value, wrapped.
            lv_obj_set_width(b.value, LV_PCT(100));
            lv_label_set_long_mode(b.value, LV_LABEL_LONG_MODE_WRAP);
        }
    }
    if (w == Widget::Readout) {
        b.widget = w;
        return;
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

lv_obj_t* LvglUi::control(Bound& b, lv_obj_t* parent, Widget w) {
    const Item& item = *b.item;
    b.widget = w;
    lv_obj_t* c = nullptr;
    auto on = [&](lv_obj_t* o, std::initializer_list<lv_event_code_t> codes) {
        for (lv_event_code_t code : codes) lv_obj_add_event_cb(o, onEvent, code, &b);
    };
    switch (w) {
        case Widget::Toggle:
            c = lv_switch_create(parent);
            on(c, {LV_EVENT_VALUE_CHANGED});
            break;
        case Widget::Checkbox:
            c = lv_checkbox_create(parent);
            lv_checkbox_set_text(c, "");
            on(c, {LV_EVENT_VALUE_CHANGED});
            break;
        case Widget::Led:
            // A plain circle: lv_led's theme glow (a 15 px shadow, spread 5)
            // is far stronger than the web's (8 px) and the row cuts it.
            c = lv_obj_create(parent);
            lv_obj_remove_style_all(c);
            lv_obj_set_size(c, 14, 14);
            lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
            lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
            lv_obj_set_style_bg_color(c, lv_palette_main(LV_PALETTE_GREY), 0);
            lv_obj_set_style_shadow_width(c, 0, 0);
            break;
        case Widget::Slider:
            c = lv_slider_create(parent);
            lv_obj_set_width(c, LV_PCT(92));
            lv_obj_set_style_margin_hor(c, 10, 0);
            lv_obj_set_style_margin_ver(c, 6, 0);
            b.scale = scaleFor(item);
            lv_slider_set_range(c, static_cast<int32_t>(lround(item.min * b.scale)),
                                static_cast<int32_t>(lround(item.max * b.scale)));
            on(c, {LV_EVENT_VALUE_CHANGED, LV_EVENT_RELEASED});
            lv_obj_add_event_cb(c, onSliderKey, static_cast<lv_event_code_t>(LV_EVENT_KEY | LV_EVENT_PREPROCESS), &b);
            break;
        case Widget::Knob: {
            // 270 degrees, LVGL's default, its value in the middle.
            c = lv_arc_create(parent);
            int32_t d = m_.compact ? 56 : 72;
            lv_obj_set_size(c, d, d);
            lv_obj_set_style_arc_width(c, m_.compact ? 6 : 8, LV_PART_MAIN);
            lv_obj_set_style_arc_width(c, m_.compact ? 6 : 8, LV_PART_INDICATOR);
            lv_obj_set_style_pad_all(c, m_.compact ? 1 : 2, LV_PART_KNOB);
            b.scale = scaleFor(item);
            lv_arc_set_range(c, static_cast<int32_t>(lround(item.min * b.scale)), static_cast<int32_t>(lround(item.max * b.scale)));
            lv_arc_set_value(c, static_cast<int32_t>(lround(item.min * b.scale)));
            b.value = lv_label_create(c);
            setLabel(b.value, b.forAction ? model::formatShown(item.min, item) : std::string("\xE2\x80\x93"));
            lv_obj_center(b.value);
            on(c, {LV_EVENT_VALUE_CHANGED, LV_EVENT_RELEASED});
            lv_obj_add_event_cb(c, onSliderKey, static_cast<lv_event_code_t>(LV_EVENT_KEY | LV_EVENT_PREPROCESS), &b);
            break;
        }
        case Widget::Gauge: {
            // A half dial with a needle, filled up to the value, which is
            // written under it. The scale is square (its needle needs it):
            // a box shows its top half.
            lv_obj_t* box = row(parent, true);
            lv_obj_set_width(box, LV_SIZE_CONTENT);
            lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
            lv_obj_set_style_pad_row(box, 0, 0);
            int32_t d = m_.compact ? 72 : 100, arc = m_.compact ? 6 : 8;
            lv_obj_t* half = lv_obj_create(box);
            lv_obj_remove_style_all(half);
            lv_obj_set_size(half, d, d / 2 + 4);
            lv_obj_set_scrollable(half, false);
            c = lv_scale_create(half);
            lv_obj_set_size(c, d, d);
            lv_scale_set_mode(c, LV_SCALE_MODE_ROUND_INNER);
            lv_scale_set_angle_range(c, 180);
            lv_scale_set_rotation(c, 180);
            b.scale = scaleFor(item);
            int32_t lo = static_cast<int32_t>(lround(item.min * b.scale));
            lv_scale_set_range(c, lo, static_cast<int32_t>(lround(item.max * b.scale)));
            lv_scale_set_total_tick_count(c, 0);  // no ticks, as on the web
            lv_scale_set_label_show(c, false);
            lv_obj_set_style_arc_width(c, arc, LV_PART_MAIN);
            // The track: the theme's text, faint, for light and dark themes.
            lv_obj_set_style_arc_color(c, lv_obj_get_style_text_color(c, LV_PART_MAIN), LV_PART_MAIN);
            lv_obj_set_style_arc_opa(c, LV_OPA_20, LV_PART_MAIN);
            b.fill = lv_scale_add_section(c);
            lv_scale_set_section_style_main(c, b.fill, gaugeFill(arc));
            lv_scale_set_section_range(c, b.fill, lo, lo);
            b.needle = lv_line_create(c);
            lv_obj_set_style_line_width(b.needle, m_.compact ? 2 : 3, 0);
            lv_obj_set_style_line_rounded(b.needle, true, 0);
            lv_obj_set_style_line_color(b.needle, lv_obj_get_style_text_color(c, LV_PART_MAIN), 0);
            lv_scale_set_line_needle_value(c, b.needle, d / 2 - (m_.compact ? 8 : 10), lo);
            b.value = lv_label_create(box);
            setLabel(b.value, "\xE2\x80\x93");
            if (item.style == "warning") lv_obj_set_style_text_color(b.value, lv_palette_main(LV_PALETTE_AMBER), 0);
            b.widget = w;
            b.control = c;
            return c;  // nothing to focus
        }
        case Widget::Bar:
            c = lv_bar_create(parent);
            lv_obj_set_size(c, LV_PCT(100), 10);
            b.scale = scaleFor(item);
            lv_bar_set_range(c, static_cast<int32_t>(lround(item.min * b.scale)), static_cast<int32_t>(lround(item.max * b.scale)));
            break;
        case Widget::Number: {
            lv_obj_t* box = row(parent, false);
            lv_obj_set_width(box, LV_SIZE_CONTENT);
            lv_obj_set_style_pad_column(box, 4, 0);
            b.minus = lv_button_create(box);
            lv_obj_set_size(b.minus, m_.button, m_.button);
            lv_obj_t* m = lv_label_create(b.minus);
            setLabel(m, LV_SYMBOL_MINUS);
            lv_obj_center(m);
            c = lv_textarea_create(box);
            lv_textarea_set_one_line(c, true);
            lv_textarea_set_accepted_chars(c, "0123456789.-");
            lv_textarea_set_max_length(c, 24);  // a 64-bit integer: a longer value would show cut
            lv_obj_set_width(c, m_.compact ? 60 : 76);
            lv_obj_set_style_pad_ver(c, m_.fieldPad, 0);
            if (!item.unit.empty() || !item.labels.empty()) b.unit = label(box, item.unit, false);
            b.plus = lv_button_create(box);
            lv_obj_set_size(b.plus, m_.button, m_.button);
            lv_obj_t* p = lv_label_create(b.plus);
            setLabel(p, LV_SYMBOL_PLUS);
            lv_obj_center(p);
            for (lv_obj_t* o : {b.minus, b.plus}) on(o, {LV_EVENT_CLICKED, LV_EVENT_LONG_PRESSED_REPEAT});
            on(c, {LV_EVENT_CLICKED, LV_EVENT_FOCUSED, LV_EVENT_READY, LV_EVENT_CANCEL});
            break;
        }
        case Widget::Segmented: {
            c = lv_buttonmatrix_create(parent);
            b.map.clear();
            b.mapText.clear();
            for (const model::Option& o : item.options) b.mapText.push_back(fit(o.label));
            for (const std::string& t : b.mapText) b.map.push_back(t.c_str());
            b.map.push_back("");
            lv_buttonmatrix_set_map(c, b.map.data());
            lv_buttonmatrix_set_button_ctrl_all(c, LV_BUTTONMATRIX_CTRL_CHECKABLE);
            lv_buttonmatrix_set_one_checked(c, true);
            lv_obj_set_size(c, LV_PCT(100), m_.segmented);
            lv_obj_set_style_pad_all(c, 3, 0);
            on(c, {LV_EVENT_VALUE_CHANGED});
            break;
        }
        case Widget::Select: {
            c = lv_dropdown_create(parent);
            std::string options;
            for (const model::Option& o : item.options) {
                if (!options.empty()) options += '\n';
                options += o.label;
            }
            lv_dropdown_set_options(c, fit(options).c_str());
            lv_obj_set_width(c, b.forAction ? LV_PCT(55) : m_.compact ? 110 : 140);
            on(c, {LV_EVENT_VALUE_CHANGED});
            break;
        }
        case Widget::Text:
        case Widget::Password:
        case Widget::Textarea:
            c = lv_textarea_create(parent);
            lv_obj_set_width(c, b.forAction ? LV_PCT(60) : LV_PCT(100));
            if (w == Widget::Textarea && !b.forAction) {
                lv_obj_set_height(c, 64);
            } else {
                lv_textarea_set_one_line(c, true);
            }
            lv_obj_set_style_pad_ver(c, m_.fieldPad, 0);
            if (item.maxLength) lv_textarea_set_max_length(c, item.maxLength);
            if (w == Widget::Password || item.secret) {
                lv_textarea_set_password_mode(c, true);
                lv_textarea_set_placeholder_text(c, "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2");
            } else if (!item.placeholder.empty()) {
                lv_textarea_set_placeholder_text(c, fit(item.placeholder).c_str());
            }
            on(c, {LV_EVENT_CLICKED, LV_EVENT_FOCUSED, LV_EVENT_READY, LV_EVENT_CANCEL});
            break;
        case Widget::Chart: {
            c = lv_chart_create(parent);
            lv_obj_set_size(c, LV_PCT(100), m_.chart);
            lv_chart_set_type(c, LV_CHART_TYPE_LINE);
            lv_chart_set_div_line_count(c, 3, 0);
            lv_obj_set_style_size(c, 0, 0, LV_PART_INDICATOR);  // no point markers
            if (item.schemaType != NodeType::Array) {
                // ui.history seconds, a point for each 100 ms (the
                // subscription's interval) or more: at most 120.
                uint32_t seconds = item.history ? item.history : 60;
                uint32_t n = seconds >= 12 ? 120 : seconds * 10;
                lv_chart_set_point_count(c, n);
                b.chartEvery = static_cast<uint32_t>(static_cast<uint64_t>(seconds) * 1000 / n);
            }
            b.scale = scaleFor(item);
            b.series = lv_chart_add_series(c, lv_palette_main(LV_PALETTE_BLUE), LV_CHART_AXIS_PRIMARY_Y);
            lv_chart_set_all_values(c, b.series, LV_CHART_POINT_NONE);
            break;
        }
        case Widget::Flags: {
            c = row(parent, false);
            lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW_WRAP);
            lv_obj_set_style_pad_column(c, 10, 0);
            size_t n = item.flagLabels.size();
            for (size_t i = 0; i < n; i++) {
                lv_obj_t* box = lv_checkbox_create(c);
                lv_checkbox_set_text(box, fit(item.flagLabels[i]).c_str());
                if (!item.editable) lv_obj_add_state(box, LV_STATE_DISABLED);
                on(box, {LV_EVENT_VALUE_CHANGED});
                focusable(box);
            }
            break;
        }
        case Widget::Color: {
            c = row(parent, true);
            static const char* const names[3] = {"R", "G", "B"};
            for (int i = 0; i < 3; i++) {
                lv_obj_t* line = row(c, false);
                lv_obj_set_style_min_height(line, 24, 0);
                label(line, names[i], false);
                lv_obj_t* sl = lv_slider_create(line);
                lv_obj_set_flex_grow(sl, 1);
                lv_obj_set_style_margin_right(sl, 10, 0);
                lv_slider_set_range(sl, 0, 255);
                on(sl, {LV_EVENT_VALUE_CHANGED, LV_EVENT_RELEASED});
                if (!item.confirm.empty()) on(sl, {LV_EVENT_PRESS_LOST});
                lv_obj_add_event_cb(sl, onSliderKey, static_cast<lv_event_code_t>(LV_EVENT_KEY | LV_EVENT_PREPROCESS), &b);
                focusable(sl);
            }
            break;
        }
        default:
            break;
    }
    if (!item.confirm.empty() && (w == Widget::Slider || w == Widget::Knob)) on(c, {LV_EVENT_PRESS_LOST});
    b.control = c;
    if (c && w != Widget::Flags && w != Widget::Color) focusable(c);
    return c;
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
        bool own = twoLines(field) && field != Widget::Text && field != Widget::Password;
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
        if (field == Widget::Slider && item.hasMin) {
            lv_slider_set_value(b.control, static_cast<int32_t>(lround(item.min * b.scale)), LV_ANIM_OFF);
            setLabel(b.value, model::formatShown(item.min, item).c_str());
        } else if (field == Widget::Number) {
            lv_textarea_set_text(b.control, model::formatNumber(clampTo(item, 0), Item()).c_str());
            numberUnit(b, clampTo(item, 0));
        }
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

std::string LvglUi::controlJson(Bound& b) {
    const Item& item = *b.item;
    Widget w = b.forAction ? b.fieldWidget : b.widget;
    switch (w) {
        case Widget::Toggle:
        case Widget::Checkbox:
            return lv_obj_has_state(b.control, LV_STATE_CHECKED) ? "true" : "false";
        case Widget::Slider:
        case Widget::Knob: {
            double v = snap(item, positionOf(b.control) / b.scale);
            return numberJson(item, v);
        }
        case Widget::Number: {
            const char* t = lv_textarea_get_text(b.control);
            char* end = nullptr;
            double v = strtod(t, &end);
            if (end == t) return std::string();
            // Past 2^53 a double rounds an integer: its digits as they are.
            if (item.type == NodeType::Integer && fabs(v) > kMaxExact && clampTo(item, v) == v && integerText(t)) return t;
            return numberJson(item, clampTo(item, v));
        }
        case Widget::Segmented: {
            uint32_t i = lv_buttonmatrix_get_selected_button(b.control);
            if (i >= item.options.size()) return std::string();
            return jsonString(item.options[i].value);
        }
        case Widget::Select: {
            uint32_t i = lv_dropdown_get_selected(b.control);
            const std::vector<model::Option>& options = b.hasChoices ? b.choices : item.options;
            if (i >= options.size()) return std::string();
            return jsonString(options[i].value);
        }
        case Widget::Text:
        case Widget::Password:
        case Widget::Textarea:
            return jsonString(lv_textarea_get_text(b.control));
        case Widget::Flags: {
            uint32_t bits = 0;
            uint32_t n = lv_obj_get_child_count(b.control);
            for (uint32_t i = 0; i < n; i++) {
                if (lv_obj_has_state(lv_obj_get_child(b.control, static_cast<int32_t>(i)), LV_STATE_CHECKED)) bits |= 1u << i;
            }
            return std::to_string(bits);
        }
        case Widget::Color: {
            uint32_t c = 0;
            for (int i = 0; i < 3; i++) {
                c = (c << 8) | static_cast<uint32_t>(lv_slider_get_value(lv_obj_get_child(lv_obj_get_child(b.control, i), 1)));
            }
            if (item.type == NodeType::Integer) return std::to_string(c);
            char hex[8];
            snprintf(hex, sizeof(hex), "#%06x", static_cast<unsigned>(c));
            return jsonString(hex);
        }
        default:
            return std::string();
    }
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
        if (b.widget == Widget::Slider || b.widget == Widget::Knob) {
            setPosition(b.control, static_cast<int32_t>(lround(clampTo(item, 0) * b.scale)));
            if (b.value) setLabel(b.value, model::formatShown(clampTo(item, 0), item).c_str());
        } else if (b.widget == Widget::Number) {
            lv_textarea_set_text(b.control, "0");
        }
        commit(b, numberJson(item, clampTo(item, 0)));
        return;
    }
    Widget w = b.forAction ? b.fieldWidget : b.widget;
    switch (w) {
        case Widget::Slider:
        case Widget::Knob:
        case Widget::Color: {
            if (w != Widget::Color) {
                double v = snap(item, positionOf(b.control) / b.scale);
                if (code == LV_EVENT_VALUE_CHANGED && dragged(b.control) && atDetent(item, positionOf(b.control) / b.scale)) {
                    v = 0;
                    setPosition(b.control, 0);
                }
                if (b.value) setLabel(b.value, model::formatShown(v, item).c_str());
            } else {
                uint8_t rgb[3];
                for (int i = 0; i < 3; i++) {
                    rgb[i] = static_cast<uint8_t>(lv_slider_get_value(lv_obj_get_child(lv_obj_get_child(b.control, i), 1)));
                }
                lv_obj_set_style_bg_color(b.swatch, lv_color_make(rgb[0], rgb[1], rgb[2]), 0);
            }
            if (b.forAction) return;
            if (b.draft) {
                commit(b, controlJson(b));
                return;
            }
            if (!item.confirm.empty()) {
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
            return;
        }
        case Widget::Number: {
            if (target == b.minus || target == b.plus) {
                if (code == LV_EVENT_LONG_PRESSED_REPEAT && !b.draft && !b.forAction && !item.confirm.empty()) return;  // each step is asked about
                const char* t = lv_textarea_get_text(b.control);
                double v = strtod(t, nullptr);
                if (fabs(v) > kMaxExact) return;  // a step would round it
                v = clampTo(item, v + (target == b.plus ? 1 : -1) * stepFor(item));
                Item plain = item;
                plain.unit.clear();
                lv_textarea_set_text(b.control, model::formatNumber(v, plain).c_str());
                numberUnit(b, v);
                if (!b.forAction) commit(b, numberJson(item, v));
                return;
            }
            if (code == LV_EVENT_CLICKED) {
                keyboard(b, b.control, true);
            } else {
                textDone(b, code == LV_EVENT_READY);
            }
            return;
        }
        case Widget::Text:
        case Widget::Password:
        case Widget::Textarea:
            if (code == LV_EVENT_CLICKED) {
                keyboard(b, b.control, false);
            } else {
                textDone(b, code == LV_EVENT_READY);
            }
            return;
        default:
            if (code == LV_EVENT_VALUE_CHANGED && !b.forAction) {
                // Flags are written together: with none read yet, one tapped
                // would clear the others.
                if (w == Widget::Flags && !(b.draft && drafts_[b.draft - 1].action) && valueAt(item.path).isUnbound()) {
                    lv_obj_set_state(target, LV_STATE_CHECKED, !lv_obj_has_state(target, LV_STATE_CHECKED));
                    toast(item.label + ": not read yet", true);
                    return;
                }
                std::string json = controlJson(b);
                if (!json.empty()) commit(b, json);
            }
            return;
    }
}

void LvglUi::textDone(Bound& b, bool ok) {
    hideKeyboard();
    lv_obj_remove_state(b.control, LV_STATE_FOCUSED);
    if (ok && (b.forAction ? b.fieldWidget : b.widget) == Widget::Number) numberUnit(b, strtod(lv_textarea_get_text(b.control), nullptr));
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

// ui.bounds: ranges that follow another value (section 5.2). The page's items
// take them, so all that clamps, steps and snaps does within them.
void LvglUi::followBounds() {
    for (const Follow& f : follows_) {
        Bound& b = *bound_[f.bound];
        double lo = f.min, hi = f.max;
        if (!b.control || !model::boundsFrom(followed(b.item->bounds), f.ranged, lo, hi)) continue;
        Item& item = const_cast<Item&>(*b.item);  // page_'s own
        if (item.hasMin && item.hasMax && item.min == lo && item.max == hi) continue;
        Widget w = b.forAction ? b.fieldWidget : b.widget;
        bool argument = b.forAction || (b.draft && drafts_[b.draft - 1].action);
        bool turns = w == Widget::Slider || w == Widget::Knob;
        double v = turns ? positionOf(b.control) / b.scale : w == Widget::Number ? strtod(lv_textarea_get_text(b.control), nullptr) : 0;
        item.hasMin = item.hasMax = true;
        item.min = lo;
        item.max = hi;
        if (turns) {
            b.scale = scaleFor(item);
            int32_t from = static_cast<int32_t>(lround(lo * b.scale)), to = static_cast<int32_t>(lround(hi * b.scale));
            if (to <= from) to = from + 1;  // a limit of 0: LVGL divides by the range
            if (isArc(b.control)) {
                lv_arc_set_range(b.control, from, to);
            } else {
                lv_slider_set_range(b.control, from, to);
            }
            setPosition(b.control, static_cast<int32_t>(lround(clampTo(item, v) * b.scale)));
        }
        if (argument || b.edited) {
            // Nothing to read again: what it held, within the new range.
            v = clampTo(item, v);
            if (turns && b.value) setLabel(b.value, model::formatShown(v, item).c_str());
            if (w == Widget::Number && argument && typing_ != &b) {
                Item plain = item;
                plain.unit.clear();
                lv_textarea_set_text(b.control, model::formatNumber(v, plain).c_str());
                numberUnit(b, v);
            }
        } else {
            b.shown.clear();
            sync(b);
        }
    }
}

void LvglUi::chartsMove(uint32_t now) {
    for (auto& bp : bound_) {
        Bound& b = *bp;
        if (!b.chartEvery || now - b.chartMoved < b.chartEvery) continue;
        int32_t last = newest(b.control, b.series);
        if (last == LV_CHART_POINT_NONE) continue;  // no value yet
        uint32_t steps = (now - b.chartMoved) / b.chartEvery, n = lv_chart_get_point_count(b.control);
        b.chartMoved += steps * b.chartEvery;
        for (uint32_t i = 0; i < steps && i < n; i++) lv_chart_set_next_value(b.control, b.series, last);
        chartRange(b.control, b.series, *b.item, b.scale);
    }
}

}  // namespace tesserui

#endif
