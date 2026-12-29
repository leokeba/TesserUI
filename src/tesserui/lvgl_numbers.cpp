// The widgets of numbers (section 10.3): sliders and knobs, number fields,
// bars, gauges and charts, and the ranges that follow another value.
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

namespace {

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

// Being moved by a finger: notifications don't move it until it lifts.
bool dragged(lv_obj_t* o) { return isArc(o) ? lv_obj_has_state(o, LV_STATE_PRESSED) : lv_slider_is_dragged(o); }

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

}  // namespace

// A slider, and a knob (an arc), which differ by their drawing alone.
struct LvglUi::Widgets::Slider {
    static lv_obj_t* draw(LvglUi&, Bound& b, lv_obj_t* parent) {
        const Item& item = *b.item;
        lv_obj_t* c = lv_slider_create(parent);
        lv_obj_set_width(c, LV_PCT(92));
        lv_obj_set_style_margin_hor(c, 10, 0);
        lv_obj_set_style_margin_ver(c, 6, 0);
        b.scale = scaleFor(item);
        lv_slider_set_range(c, static_cast<int32_t>(lround(item.min * b.scale)),
                            static_cast<int32_t>(lround(item.max * b.scale)));
        onDrag(b, c);
        lv_obj_add_event_cb(c, onSliderKey, static_cast<lv_event_code_t>(LV_EVENT_KEY | LV_EVENT_PREPROCESS), &b);
        return c;
    }

    static bool show(LvglUi& ui, Bound& b, JsonVariantConst v) {
        const Item& item = *b.item;
        if (dragged(b.control)) return false;  // the finger wins until it lifts
        setPosition(b.control, static_cast<int32_t>(lround(v.as<double>() * b.scale)));
        ui.setLabel(b.value, model::formatValue(v, item).c_str());
        return true;
    }

    static std::string read(const Bound& b) {
        const Item& item = *b.item;
        double v = snap(item, positionOf(b.control) / b.scale);
        return numberJson(item, v);
    }

    static void put(LvglUi& ui, Bound& b, double v) {
        setPosition(b.control, static_cast<int32_t>(lround(v * b.scale)));
        if (b.value) ui.setLabel(b.value, model::formatShown(v, *b.item).c_str());
    }

    static void event(LvglUi& ui, Bound& b, lv_event_code_t code, lv_obj_t*) {
        const Item& item = *b.item;
        double v = snap(item, positionOf(b.control) / b.scale);
        if (code == LV_EVENT_VALUE_CHANGED && dragged(b.control) && atDetent(item, positionOf(b.control) / b.scale)) {
            v = 0;
            setPosition(b.control, 0);
        }
        if (b.value) ui.setLabel(b.value, model::formatShown(v, item).c_str());
        ui.moved(b, code);
    }
};

struct LvglUi::Widgets::Knob {
    static lv_obj_t* draw(LvglUi& ui, Bound& b, lv_obj_t* parent) {
        const Item& item = *b.item;
        // 270 degrees, LVGL's default, its value in the middle.
        lv_obj_t* c = lv_arc_create(parent);
        int32_t d = ui.m_.compact ? 56 : 72;
        lv_obj_set_size(c, d, d);
        lv_obj_set_style_arc_width(c, ui.m_.compact ? 6 : 8, LV_PART_MAIN);
        lv_obj_set_style_arc_width(c, ui.m_.compact ? 6 : 8, LV_PART_INDICATOR);
        lv_obj_set_style_pad_all(c, ui.m_.compact ? 1 : 2, LV_PART_KNOB);
        b.scale = scaleFor(item);
        lv_arc_set_range(c, static_cast<int32_t>(lround(item.min * b.scale)), static_cast<int32_t>(lround(item.max * b.scale)));
        lv_arc_set_value(c, static_cast<int32_t>(lround(item.min * b.scale)));
        b.value = lv_label_create(c);
        ui.setLabel(b.value, b.forAction ? model::formatShown(item.min, item) : std::string("\xE2\x80\x93"));
        lv_obj_center(b.value);
        onDrag(b, c);
        lv_obj_add_event_cb(c, onSliderKey, static_cast<lv_event_code_t>(LV_EVENT_KEY | LV_EVENT_PREPROCESS), &b);
        return c;
    }
};

// − and + around a one-line field, typed into with the numeric keyboard.
struct LvglUi::Widgets::Number {
    static lv_obj_t* draw(LvglUi& ui, Bound& b, lv_obj_t* parent) {
        const Item& item = *b.item;
        lv_obj_t* box = ui.row(parent, false);
        lv_obj_set_width(box, LV_SIZE_CONTENT);
        lv_obj_set_style_pad_column(box, 4, 0);
        b.minus = lv_button_create(box);
        lv_obj_set_size(b.minus, ui.m_.button, ui.m_.button);
        lv_obj_t* m = lv_label_create(b.minus);
        ui.setLabel(m, LV_SYMBOL_MINUS);
        lv_obj_center(m);
        lv_obj_t* c = lv_textarea_create(box);
        lv_textarea_set_one_line(c, true);
        lv_textarea_set_accepted_chars(c, "0123456789.-");
        lv_textarea_set_max_length(c, 24);  // a 64-bit integer: a longer value would show cut
        lv_obj_set_width(c, ui.m_.compact ? 60 : 76);
        lv_obj_set_style_pad_ver(c, ui.m_.fieldPad, 0);
        if (!item.unit.empty() || !item.labels.empty()) b.unit = ui.label(box, item.unit, false);
        b.plus = lv_button_create(box);
        lv_obj_set_size(b.plus, ui.m_.button, ui.m_.button);
        lv_obj_t* p = lv_label_create(b.plus);
        ui.setLabel(p, LV_SYMBOL_PLUS);
        lv_obj_center(p);
        for (lv_obj_t* o : {b.minus, b.plus}) on(b, o, {LV_EVENT_CLICKED, LV_EVENT_LONG_PRESSED_REPEAT});
        on(b, c, {LV_EVENT_CLICKED, LV_EVENT_FOCUSED, LV_EVENT_READY, LV_EVENT_CANCEL});
        return c;
    }

    static bool show(LvglUi& ui, Bound& b, JsonVariantConst v) {
        const Item& item = *b.item;
        Item plain = item;
        plain.unit.clear();
        plain.labels.clear();  // the field holds the number, its label beside it
        lv_textarea_set_text(b.control, model::formatValue(v, plain).c_str());
        ui.numberUnit(b, v.as<double>());
        return true;
    }

    static std::string read(const Bound& b) {
        const Item& item = *b.item;
        const char* t = lv_textarea_get_text(b.control);
        char* end = nullptr;
        double v = strtod(t, &end);
        if (end == t) return std::string();
        // Past 2^53 a double rounds an integer: its digits as they are.
        if (item.type == NodeType::Integer && fabs(v) > kMaxExact && clampTo(item, v) == v && integerText(t)) return t;
        return numberJson(item, clampTo(item, v));
    }

    static void put(LvglUi& ui, Bound& b, double v) {
        Item plain = *b.item;
        plain.unit.clear();
        lv_textarea_set_text(b.control, model::formatNumber(v, plain).c_str());
        ui.numberUnit(b, v);
    }

    static void event(LvglUi& ui, Bound& b, lv_event_code_t code, lv_obj_t* target) {
        if (target != b.minus && target != b.plus) {
            ui.typed(b, code, true);
            return;
        }
        const Item& item = *b.item;
        if (code == LV_EVENT_LONG_PRESSED_REPEAT && !b.draft && !b.forAction && !item.confirm.empty()) return;  // each step is asked about
        double v = strtod(lv_textarea_get_text(b.control), nullptr);
        if (fabs(v) > kMaxExact) return;  // a step would round it
        v = clampTo(item, v + (target == b.plus ? 1 : -1) * stepFor(item));
        put(ui, b, v);
        if (!b.forAction) ui.commit(b, numberJson(item, v));
    }

    // The buttons, the field and its unit.
    static int32_t width(const LvglUi& ui, const Item& item) {
        int32_t unit = item.unit.empty() ? 0 : textWidth(item.unit, ui.font_) + 4;
        return ui.m_.button + (ui.m_.compact ? 60 : 76) + unit + ui.m_.button + 3 * 4;
    }
};

struct LvglUi::Widgets::Bar {
    static lv_obj_t* draw(LvglUi&, Bound& b, lv_obj_t* parent) {
        const Item& item = *b.item;
        lv_obj_t* c = lv_bar_create(parent);
        lv_obj_set_size(c, LV_PCT(100), 10);
        b.scale = scaleFor(item);
        lv_bar_set_range(c, static_cast<int32_t>(lround(item.min * b.scale)), static_cast<int32_t>(lround(item.max * b.scale)));
        return c;
    }

    static bool show(LvglUi& ui, Bound& b, JsonVariantConst v) {
        const Item& item = *b.item;
        lv_bar_set_value(b.control, static_cast<int32_t>(lround(v.as<double>() * b.scale)), LV_ANIM_OFF);
        ui.setLabel(b.value, model::formatValue(v, item).c_str());
        return true;
    }
};

struct LvglUi::Widgets::Gauge {
    static lv_obj_t* draw(LvglUi& ui, Bound& b, lv_obj_t* parent) {
        const Item& item = *b.item;
        // A half dial with a needle, filled up to the value, which is
        // written under it. The scale is square (its needle needs it):
        // a box shows its top half.
        lv_obj_t* box = ui.row(parent, true);
        lv_obj_set_width(box, LV_SIZE_CONTENT);
        lv_obj_set_flex_align(box, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
        lv_obj_set_style_pad_row(box, 0, 0);
        int32_t d = ui.m_.compact ? 72 : 100, arc = ui.m_.compact ? 6 : 8;
        lv_obj_t* half = lv_obj_create(box);
        lv_obj_remove_style_all(half);
        lv_obj_set_size(half, d, d / 2 + 4);
        lv_obj_set_scrollable(half, false);
        lv_obj_t* c = lv_scale_create(half);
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
        lv_obj_set_style_line_width(b.needle, ui.m_.compact ? 2 : 3, 0);
        lv_obj_set_style_line_rounded(b.needle, true, 0);
        lv_obj_set_style_line_color(b.needle, lv_obj_get_style_text_color(c, LV_PART_MAIN), 0);
        lv_scale_set_line_needle_value(c, b.needle, d / 2 - (ui.m_.compact ? 8 : 10), lo);
        b.value = lv_label_create(box);
        ui.setLabel(b.value, "\xE2\x80\x93");
        if (item.style == "warning") lv_obj_set_style_text_color(b.value, lv_palette_main(LV_PALETTE_AMBER), 0);
        return c;
    }

    static bool show(LvglUi& ui, Bound& b, JsonVariantConst v) {
        const Item& item = *b.item;
        int32_t lo = lv_scale_get_range_min_value(b.control), hi = lv_scale_get_range_max_value(b.control);
        int32_t at = static_cast<int32_t>(lround(v.as<double>() * b.scale));
        at = at < lo ? lo : at > hi ? hi : at;
        lv_scale_set_section_range(b.control, b.fill, lo, at);
        lv_scale_set_line_needle_value(b.control, b.needle, lv_obj_get_style_width(b.control, LV_PART_MAIN) / 2 - (ui.m_.compact ? 8 : 10), at);
        ui.setLabel(b.value, model::formatValue(v, item).c_str());
        return true;
    }
};

struct LvglUi::Widgets::Chart {
    static lv_obj_t* draw(LvglUi& ui, Bound& b, lv_obj_t* parent) {
        const Item& item = *b.item;
        lv_obj_t* c = lv_chart_create(parent);
        lv_obj_set_size(c, LV_PCT(100), ui.m_.chart);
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
        return c;
    }

    static bool show(LvglUi& ui, Bound& b, JsonVariantConst v) {
        const Item& item = *b.item;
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
            ui.setLabel(b.value, model::formatValue(v, item).c_str());
        }
        chartRange(b.control, b.series, item, b.scale);
        lv_chart_refresh(b.control);
        return true;
    }
};

const LvglUi::Widgets::Type LvglUi::Widgets::slider = {Slider::draw, Slider::show, Slider::read, Slider::event, Slider::put, nullptr, nullptr, kOwnLine | kValueText};
const LvglUi::Widgets::Type LvglUi::Widgets::knob = {Knob::draw, Slider::show, Slider::read, Slider::event, Slider::put};
const LvglUi::Widgets::Type LvglUi::Widgets::number = {Number::draw, Number::show, Number::read, Number::event, Number::put, nullptr, Number::width};
const LvglUi::Widgets::Type LvglUi::Widgets::bar = {Bar::draw, Bar::show, nullptr, nullptr, nullptr, nullptr, nullptr, kOwnLine | kValueText};
const LvglUi::Widgets::Type LvglUi::Widgets::gauge = {Gauge::draw, Gauge::show, nullptr, nullptr, nullptr, nullptr, nullptr, kNoFocus};
const LvglUi::Widgets::Type LvglUi::Widgets::chart = {Chart::draw, Chart::show, nullptr, nullptr, nullptr, nullptr, nullptr, kOwnLine | kValueText};

// Beside a number field: its value's label (ui.labels), else its unit.
void LvglUi::numberUnit(Bound& b, double v) {
    if (!b.unit) return;
    const std::string* l = model::labelOf(v, *b.item);
    setLabel(b.unit, l ? l->c_str() : b.item->unit.c_str());
}

// Encoder clicks move a slider by a twentieth of its range (or its step,
// when larger): one unit, its precision's, would take hundreds of clicks.
void LvglUi::onSliderKey(lv_event_t* e) {
    uint32_t key = lv_event_get_key(e);
    int dir = key == LV_KEY_RIGHT || key == LV_KEY_UP ? 1 : key == LV_KEY_LEFT || key == LV_KEY_DOWN ? -1 : 0;
    if (!dir) return;
    lv_obj_t* sl = lv_event_get_target_obj(e);
    Bound* b = static_cast<Bound*>(lv_event_get_user_data(e));
    int32_t lo = isArc(sl) ? lv_arc_get_min_value(sl) : lv_slider_get_min_value(sl);
    int32_t hi = isArc(sl) ? lv_arc_get_max_value(sl) : lv_slider_get_max_value(sl);
    int32_t step = (hi - lo) / 20;
    if ((b->widget == Widget::Slider || b->widget == Widget::Knob) && b->item) {
        int32_t own = static_cast<int32_t>(lround(stepFor(*b->item) * b->scale));
        if (own > step) step = own;
    }
    if (step < 1) step = 1;
    int32_t v = positionOf(sl) + dir * step;
    setPosition(sl, v < lo ? lo : v > hi ? hi : v);
    lv_event_stop_processing(e);
    lv_obj_send_event(sl, LV_EVENT_VALUE_CHANGED, nullptr);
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
