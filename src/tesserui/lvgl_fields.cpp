// The widgets of everything but numbers (section 10.3): switches, lights,
// readouts, choices, text, flags and colors.
#include "tesserui/lvgl_internal.h"
#include "tesserui/lvgl_timezones.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

namespace {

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

// A POSIX TZ string without its zones' names (CET or <+01>): offsets and
// rules, what two strings for the same place have in common.
std::string tzRules(const char* tz) {
    std::string out;
    while (*tz) {
        if (*tz == '<') {
            while (*tz && *tz != '>') tz++;
            if (*tz) tz++;
            continue;
        }
        size_t n = 0;
        while (isalpha(static_cast<unsigned char>(tz[n]))) n++;
        if (n == 0) n = 1;  // a digit, a sign
        if (n < 3) out.append(tz, n);  // M3.5.0's letter is no name
        tz += n;
    }
    return out;
}

}  // namespace

struct LvglUi::Widgets::Toggle {
    static lv_obj_t* draw(LvglUi&, Bound& b, lv_obj_t* parent) {
        lv_obj_t* c = lv_switch_create(parent);
        on(b, c, {LV_EVENT_VALUE_CHANGED});
        return c;
    }

    static bool show(LvglUi&, Bound& b, JsonVariantConst v) {
        if (v.as<bool>()) {
            lv_obj_add_state(b.control, LV_STATE_CHECKED);
        } else {
            lv_obj_remove_state(b.control, LV_STATE_CHECKED);
        }
        return true;
    }

    static std::string read(const Bound& b) {
        return lv_obj_has_state(b.control, LV_STATE_CHECKED) ? "true" : "false";
    }

    static int32_t width(const LvglUi& ui, const Item&) { return ui.m_.compact ? 34 : 44; }
};

struct LvglUi::Widgets::Checkbox {
    static lv_obj_t* draw(LvglUi&, Bound& b, lv_obj_t* parent) {
        lv_obj_t* c = lv_checkbox_create(parent);
        lv_checkbox_set_text(c, "");
        on(b, c, {LV_EVENT_VALUE_CHANGED});
        return c;
    }

    static int32_t width(const LvglUi&, const Item&) { return 20; }
};

struct LvglUi::Widgets::Led {
    static lv_obj_t* draw(LvglUi&, Bound&, lv_obj_t* parent) {
        // A plain circle: lv_led's theme glow (a 15 px shadow, spread 5)
        // is far stronger than the web's (8 px) and the row cuts it.
        lv_obj_t* c = lv_obj_create(parent);
        lv_obj_remove_style_all(c);
        lv_obj_set_size(c, 14, 14);
        lv_obj_set_style_radius(c, LV_RADIUS_CIRCLE, 0);
        lv_obj_set_style_bg_opa(c, LV_OPA_COVER, 0);
        lv_obj_set_style_bg_color(c, lv_palette_main(LV_PALETTE_GREY), 0);
        lv_obj_set_style_shadow_width(c, 0, 0);
        return c;
    }

    static bool show(LvglUi&, Bound& b, JsonVariantConst v) {
        const Item& item = *b.item;
        // On: green (a danger, red) with the web's glow (box-shadow
        // 0 0 8px), kept inside what the row and card can draw.
        bool on = v.as<bool>();
        lv_color_t lit = lv_palette_main(item.style == "danger" ? LV_PALETTE_RED : LV_PALETTE_GREEN);
        lv_obj_set_style_bg_color(b.control, on ? lit : lv_palette_main(LV_PALETTE_GREY), 0);
        lv_obj_set_style_shadow_width(b.control, on ? 8 : 0, 0);
        lv_obj_set_style_shadow_spread(b.control, 0, 0);
        lv_obj_set_style_shadow_color(b.control, lit, 0);
        lv_obj_set_style_shadow_opa(b.control, LV_OPA_50, 0);
        return true;
    }

    static int32_t width(const LvglUi&, const Item&) { return 14; }
};

struct LvglUi::Widgets::Readout {
    static bool show(LvglUi& ui, Bound& b, JsonVariantConst v) {
        const Item& item = *b.item;
        // Enums by their labels.
        std::string t = model::formatValue(v, item);
        const char* s = v.as<const char*>();
        for (size_t i = 0; s && i < item.options.size(); i++) {
            if (item.options[i].value == s) t = item.options[i].label;
        }
        ui.setLabel(b.value, t.c_str());
        // A string can be long (a message, a warning): it takes the line
        // under its label then, and wraps.
        if (item.schemaType == NodeType::String) {
            int32_t avail = lv_display_get_horizontal_resolution(ui.display_) - 2 * ui.m_.pad - 2 * ui.m_.cardPad - 12;
            bool warning = item.style == "warning";
            if (warning) avail -= 18;  // its box's
            if (warning || !item.icon.empty()) avail -= kIconRoom;
            bool under = textWidth(t, ui.font_) > avail - textWidth(item.label, ui.font_);
            lv_obj_set_flex_flow(b.beside, under ? LV_FLEX_FLOW_ROW_WRAP : LV_FLEX_FLOW_ROW);
            lv_obj_set_width(b.value, under ? LV_PCT(100) : LV_SIZE_CONTENT);
        }
        return true;
    }

    static int32_t width(const LvglUi&, const Item&) { return 70; }
};

struct LvglUi::Widgets::Segmented {
    static lv_obj_t* draw(LvglUi& ui, Bound& b, lv_obj_t* parent) {
        const Item& item = *b.item;
        lv_obj_t* c = lv_buttonmatrix_create(parent);
        b.map.clear();
        b.mapText.clear();
        for (const model::Option& o : item.options) b.mapText.push_back(ui.fit(o.label));
        for (const std::string& t : b.mapText) b.map.push_back(t.c_str());
        b.map.push_back("");
        lv_buttonmatrix_set_map(c, b.map.data());
        lv_buttonmatrix_set_button_ctrl_all(c, LV_BUTTONMATRIX_CTRL_CHECKABLE);
        lv_buttonmatrix_set_one_checked(c, true);
        lv_obj_set_size(c, LV_PCT(100), ui.m_.segmented);
        lv_obj_set_style_pad_all(c, 3, 0);
        on(b, c, {LV_EVENT_VALUE_CHANGED});
        return c;
    }

    static bool show(LvglUi&, Bound& b, JsonVariantConst v) {
        const Item& item = *b.item;
        lv_buttonmatrix_clear_button_ctrl_all(b.control, LV_BUTTONMATRIX_CTRL_CHECKED);
        const char* s = v.as<const char*>();
        for (size_t i = 0; s && i < item.options.size(); i++) {
            if (item.options[i].value == s) {
                lv_buttonmatrix_set_button_ctrl(b.control, static_cast<uint32_t>(i), LV_BUTTONMATRIX_CTRL_CHECKED);
            }
        }
        return true;
    }

    static std::string read(const Bound& b) {
        const Item& item = *b.item;
        uint32_t i = lv_buttonmatrix_get_selected_button(b.control);
        if (i >= item.options.size()) return std::string();
        return jsonString(item.options[i].value);
    }
};

struct LvglUi::Widgets::Select {
    static lv_obj_t* draw(LvglUi& ui, Bound& b, lv_obj_t* parent) {
        const Item& item = *b.item;
        lv_obj_t* c = lv_dropdown_create(parent);
        std::string options;
        for (const model::Option& o : item.options) {
            if (!options.empty()) options += '\n';
            options += o.label;
        }
        lv_dropdown_set_options(c, ui.fit(options).c_str());
        lv_obj_set_width(c, b.forAction ? LV_PCT(55) : ui.m_.compact ? 110 : 140);
        on(b, c, {LV_EVENT_VALUE_CHANGED});
        return c;
    }

    static bool show(LvglUi& ui, Bound& b, JsonVariantConst v) {
        const Item& item = *b.item;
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
        b.dropdownText = found ? std::string() : tesserui::text(v);
        if (!found) b.dropdownText = ui.fit(b.dropdownText);
        lv_dropdown_set_text(b.control, found ? nullptr : b.dropdownText.c_str());
        return true;
    }

    static std::string read(const Bound& b) {
        const Item& item = *b.item;
        uint32_t i = lv_dropdown_get_selected(b.control);
        const std::vector<model::Option>& options = b.hasChoices ? b.choices : item.options;
        if (i >= options.size()) return std::string();
        return jsonString(options[i].value);
    }

    static int32_t width(const LvglUi& ui, const Item&) { return ui.m_.compact ? 110 : 140; }
};

// A POSIX TZ string chosen by its cities; one that isn't in the table is
// shown as it is.
struct LvglUi::Widgets::Timezone {
    static lv_obj_t* draw(LvglUi& ui, Bound& b, lv_obj_t* parent) {
        lv_obj_t* c = lv_dropdown_create(parent);
        lv_dropdown_set_options_static(c, kTimezoneNames);
        lv_obj_set_width(c, b.forAction ? LV_PCT(55) : LV_PCT(100));
        lv_obj_set_style_max_height(lv_dropdown_get_list(c), lv_display_get_vertical_resolution(ui.display_) * 3 / 4, 0);
        on(b, c, {LV_EVENT_VALUE_CHANGED});
        return c;
    }

    static bool show(LvglUi& ui, Bound& b, JsonVariantConst v) {
        std::string tz = tesserui::text(v), rules = tzRules(tz.c_str());
        for (uint32_t i = 0; i < sizeof(kTimezones) / sizeof(kTimezones[0]); i++) {
            if (tzRules(kTimezones[i]) != rules) continue;
            lv_dropdown_set_selected(b.control, i);
            lv_dropdown_set_text(b.control, nullptr);
            return true;
        }
        b.dropdownText = tz.empty() ? "Not set" : ui.fit(tz);
        lv_dropdown_set_text(b.control, b.dropdownText.c_str());
        return true;
    }

    static std::string read(const Bound& b) { return jsonString(kTimezones[lv_dropdown_get_selected(b.control)]); }

    // Chosen: its name, rather than the string there was.
    static void event(LvglUi& ui, Bound& b, lv_event_code_t, lv_obj_t*) {
        lv_dropdown_set_text(b.control, nullptr);
        if (!b.forAction) ui.commit(b, read(b));
    }
};

struct LvglUi::Widgets::Text {
    static lv_obj_t* make(LvglUi& ui, Bound& b, lv_obj_t* parent, bool many, bool secret) {
        const Item& item = *b.item;
        lv_obj_t* c = lv_textarea_create(parent);
        lv_obj_set_width(c, b.forAction ? LV_PCT(60) : LV_PCT(100));
        if (many && !b.forAction) {
            lv_obj_set_height(c, 64);
        } else {
            lv_textarea_set_one_line(c, true);
        }
        lv_obj_set_style_pad_ver(c, ui.m_.fieldPad, 0);
        if (item.maxLength) lv_textarea_set_max_length(c, item.maxLength);
        if (secret) {
            lv_textarea_set_password_mode(c, true);
            lv_textarea_set_placeholder_text(c, "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2");
        } else if (!item.placeholder.empty()) {
            lv_textarea_set_placeholder_text(c, ui.fit(item.placeholder).c_str());
        }
        on(b, c, {LV_EVENT_CLICKED, LV_EVENT_FOCUSED, LV_EVENT_READY, LV_EVENT_CANCEL});
        return c;
    }

    static lv_obj_t* draw(LvglUi& ui, Bound& b, lv_obj_t* parent) { return make(ui, b, parent, false, b.item->secret); }

    static lv_obj_t* drawPassword(LvglUi& ui, Bound& b, lv_obj_t* parent) { return make(ui, b, parent, false, true); }

    static lv_obj_t* drawMany(LvglUi& ui, Bound& b, lv_obj_t* parent) { return make(ui, b, parent, true, b.item->secret); }

    static bool show(LvglUi&, Bound& b, JsonVariantConst v) {
        const Item& item = *b.item;
        if (item.secret) return true;  // never read back (section 4)
        lv_textarea_set_text(b.control, tesserui::text(v).c_str());
        return true;
    }

    static std::string read(const Bound& b) {
        return jsonString(lv_textarea_get_text(b.control));
    }

    static void event(LvglUi& ui, Bound& b, lv_event_code_t code, lv_obj_t*) { ui.typed(b, code, false); }
};

struct LvglUi::Widgets::Flags {
    static lv_obj_t* draw(LvglUi& ui, Bound& b, lv_obj_t* parent) {
        const Item& item = *b.item;
        lv_obj_t* c = ui.row(parent, false);
        lv_obj_set_flex_flow(c, LV_FLEX_FLOW_ROW_WRAP);
        lv_obj_set_style_pad_column(c, 10, 0);
        size_t n = item.flagLabels.size();
        for (size_t i = 0; i < n; i++) {
            lv_obj_t* box = lv_checkbox_create(c);
            lv_checkbox_set_text(box, ui.fit(item.flagLabels[i]).c_str());
            if (!item.editable) lv_obj_add_state(box, LV_STATE_DISABLED);
            on(b, box, {LV_EVENT_VALUE_CHANGED});
            ui.focusable(box);
        }
        return c;
    }

    static bool show(LvglUi&, Bound& b, JsonVariantConst v) {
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
        return true;
    }

    static std::string read(const Bound& b) {
        uint32_t bits = 0;
        uint32_t n = lv_obj_get_child_count(b.control);
        for (uint32_t i = 0; i < n; i++) {
            if (lv_obj_has_state(lv_obj_get_child(b.control, static_cast<int32_t>(i)), LV_STATE_CHECKED)) bits |= 1u << i;
        }
        return std::to_string(bits);
    }

    // Written together: with none read yet, one tapped would clear the others.
    static void event(LvglUi& ui, Bound& b, lv_event_code_t, lv_obj_t* target) {
        if (b.forAction) return;
        if (!(b.draft && (ui.drafts_[b.draft - 1].action || ui.route_.back().fresh)) && ui.valueAt(b.item->path).isUnbound()) {
            lv_obj_set_state(target, LV_STATE_CHECKED, !lv_obj_has_state(target, LV_STATE_CHECKED));
            ui.toast(b.item->label + ": not read yet");
            return;
        }
        ui.commit(b, read(b));
    }
};

// Red, green and blue, and a swatch beside the label.
struct LvglUi::Widgets::Color {
    static lv_obj_t* slider(const Bound& b, int i) { return lv_obj_get_child(lv_obj_get_child(b.control, i), 1); }

    static lv_obj_t* draw(LvglUi& ui, Bound& b, lv_obj_t* parent) {
        b.swatch = lv_obj_create(b.beside);
        lv_obj_set_size(b.swatch, 36, 20);
        lv_obj_set_style_radius(b.swatch, 4, 0);
        lv_obj_set_style_border_width(b.swatch, 1, 0);
        lv_obj_set_style_bg_color(b.swatch, lv_color_black(), 0);
        lv_obj_t* c = ui.row(parent, true);
        static const char* const names[3] = {"R", "G", "B"};
        for (int i = 0; i < 3; i++) {
            lv_obj_t* line = ui.row(c, false);
            lv_obj_set_style_min_height(line, 24, 0);
            ui.label(line, names[i], false);
            lv_obj_t* sl = lv_slider_create(line);
            lv_obj_set_flex_grow(sl, 1);
            lv_obj_set_style_margin_right(sl, 10, 0);
            lv_slider_set_range(sl, 0, 255);
            onDrag(b, sl);
            lv_obj_add_event_cb(sl, onSliderKey, static_cast<lv_event_code_t>(LV_EVENT_KEY | LV_EVENT_PREPROCESS), &b);
            ui.focusable(sl);
        }
        return c;
    }

    static bool show(LvglUi&, Bound& b, JsonVariantConst v) {
        for (int i = 0; i < 3; i++) {
            if (lv_slider_is_dragged(slider(b, i))) return false;
        }
        uint8_t rgb[3];
        colorOf(v, rgb);
        for (int i = 0; i < 3; i++) {
            lv_slider_set_value(slider(b, i), rgb[i], LV_ANIM_OFF);
        }
        lv_obj_set_style_bg_color(b.swatch, lv_color_make(rgb[0], rgb[1], rgb[2]), 0);
        return true;
    }

    static std::string read(const Bound& b) {
        const Item& item = *b.item;
        uint32_t c = 0;
        for (int i = 0; i < 3; i++) {
            c = (c << 8) | static_cast<uint32_t>(lv_slider_get_value(slider(b, i)));
        }
        if (item.type == NodeType::Integer) return std::to_string(c);
        char hex[8];
        snprintf(hex, sizeof(hex), "#%06x", static_cast<unsigned>(c));
        return jsonString(hex);
    }

    static void event(LvglUi& ui, Bound& b, lv_event_code_t code, lv_obj_t*) {
        uint8_t rgb[3];
        for (int i = 0; i < 3; i++) rgb[i] = static_cast<uint8_t>(lv_slider_get_value(slider(b, i)));
        lv_obj_set_style_bg_color(b.swatch, lv_color_make(rgb[0], rgb[1], rgb[2]), 0);
        ui.moved(b, code);
    }

    static void enable(Bound& b, bool on) {
        for (int i = 0; i < 3; i++) {
            able(lv_obj_get_child(b.control, i), on);
            able(slider(b, i), on);
        }
    }
};

const LvglUi::Widgets::Type LvglUi::Widgets::toggle = {Toggle::draw, Toggle::show, Toggle::read, nullptr, nullptr, nullptr, Toggle::width};
const LvglUi::Widgets::Type LvglUi::Widgets::checkbox = {Checkbox::draw, Toggle::show, Toggle::read, nullptr, nullptr, nullptr, Checkbox::width};
const LvglUi::Widgets::Type LvglUi::Widgets::led = {Led::draw, Led::show, nullptr, nullptr, nullptr, nullptr, Led::width};
const LvglUi::Widgets::Type LvglUi::Widgets::readout = {nullptr, Readout::show, nullptr, nullptr, nullptr, nullptr, Readout::width, kValueText};
const LvglUi::Widgets::Type LvglUi::Widgets::segmented = {Segmented::draw, Segmented::show, Segmented::read, nullptr, nullptr, nullptr, nullptr, kOwnLine};
const LvglUi::Widgets::Type LvglUi::Widgets::select = {Select::draw, Select::show, Select::read, nullptr, nullptr, nullptr, Select::width};
const LvglUi::Widgets::Type LvglUi::Widgets::timezone = {Timezone::draw, Timezone::show, Timezone::read, Timezone::event, nullptr, nullptr, nullptr, kOwnLine};
const LvglUi::Widgets::Type LvglUi::Widgets::text = {Text::draw, Text::show, Text::read, Text::event, nullptr, nullptr, nullptr, kOwnLine};
const LvglUi::Widgets::Type LvglUi::Widgets::password = {Text::drawPassword, Text::show, Text::read, Text::event, nullptr, nullptr, nullptr, kOwnLine};
const LvglUi::Widgets::Type LvglUi::Widgets::textarea = {Text::drawMany, Text::show, Text::read, Text::event, nullptr, nullptr, nullptr, kOwnLine};
const LvglUi::Widgets::Type LvglUi::Widgets::flags = {Flags::draw, Flags::show, Flags::read, Flags::event, nullptr, ableInside, nullptr, kOwnLine | kNoFocus};
const LvglUi::Widgets::Type LvglUi::Widgets::color = {Color::draw, Color::show, Color::read, Color::event, nullptr, Color::enable, nullptr, kOwnLine | kNoFocus};

// A select whose choices are a keyed list's keys, or an object's children
// (the nodes under /peers), after its fixed ones (ui.optionsExtra).
void LvglUi::loadChoices(Bound& b) {
    std::string from = b.item->optionsFrom;
    size_t index = b.index;
    uint32_t gen = gen_;
    std::weak_ptr<int> alive = alive_;
    tesser::Query q;
    q.view = tesser::View::Schema;
    q.depth = 1;
    client_.get(from, [this, alive, gen, index, from](Status s, JsonVariantConst schema) {
        if (alive.expired() || gen != gen_ || s != Status::Ok) return;
        auto done = [this, index](std::vector<model::Option> found) {
            Bound& bb = *bound_[index];
            bb.choices = bb.item->options;
            for (model::Option& o : found) bb.choices.push_back(std::move(o));
            bb.hasChoices = true;
            std::string options;
            for (const model::Option& o : bb.choices) {
                if (!options.empty()) options += '\n';
                options += o.label;
            }
            lv_dropdown_set_options(bb.control, fit(options).c_str());
            bb.shown.clear();
            sync(bb);
        };
        const char* type = schema["type"];
        const char* key = schema["key"];
        if (type && strcmp(type, "list") == 0 && key) {
            std::string k = key;
            // The row's schema, for the units of ui.optionsLabel's fields: kept
            // for the list's answer, which comes later.
            auto rowSchema = std::make_shared<JsonDocument>();
            rowSchema->set(schema["items"]);
            const Item& item = *bound_[index]->item;
            std::vector<std::string> fields = item.optionsLabel;
            // ui.optionsWhere: the value the page holds now (only a value on this
            // page is known here; the LCD narrows when the page loads, not live).
            std::string whereField = item.optionsWhereField;
            std::string want;
            bool filtered = false;
            if (!whereField.empty() && model::isUnder(item.optionsWherePath, page_.path)) {
                if (const char* t = valueAt(item.optionsWherePath).as<const char*>()) {
                    want = t;
                    filtered = true;
                }
            }
            client_.get(from, [this, alive, gen, done, k, fields, rowSchema, whereField, want, filtered](Status st, JsonVariantConst list) {
                if (alive.expired() || gen != gen_ || st != Status::Ok) return;
                std::vector<model::Option> found;
                for (JsonVariantConst e : list.as<JsonArrayConst>()) {
                    const char* v = e[k];
                    if (!v) continue;
                    if (filtered) {
                        const char* rowValue = e[whereField];
                        if (!rowValue || want != rowValue) continue;
                    }
                    found.push_back({v, model::choiceLabel(v, e.as<JsonObjectConst>(), fields, rowSchema->as<JsonObjectConst>())});
                }
                done(std::move(found));
            });
            return;
        }
        const Item& item = *bound_[index]->item;
        std::vector<model::Option> found;
        for (JsonPairConst kv : schema["children"].as<JsonObjectConst>()) {
            JsonObjectConst c = kv.value();
            std::string value = kv.key().c_str();
            if (!item.optionsValue.empty()) {
                // A field of the child's schema: a remote node's "id".
                const char* v = c[item.optionsValue];
                if (!v) continue;
                value = v;
            }
            std::string label = kv.key().c_str();
            if (c["online"].is<bool>() && !c["online"].as<bool>()) label += " (offline)";
            found.push_back({value, label});
        }
        done(std::move(found));
    }, q);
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

}  // namespace tesserui

#endif
