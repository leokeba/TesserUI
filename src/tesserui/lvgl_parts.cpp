// What LvglUi holds besides the page (lvgl_parts.h): focus, messages,
// questions, the keyboard, logs, and the font's look-alikes.
#include "tesserui/lvgl_parts.h"

#if __has_include(<lvgl.h>)

#include <string.h>

namespace tesserui {
namespace lcd {

namespace {

std::string lookalike(uint32_t cp, std::string_view original) {
    switch (cp) {
        case 0x2212: case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2014: case 0x2015: return "-";
        case 0x2018: case 0x2019: case 0x201A: case 0x2032: return "'";
        case 0x201C: case 0x201D: case 0x201E: case 0x2033: return "\"";
        case 0x2026: return "...";
        case 0x00A0: case 0x202F: case 0x2009: return " ";
        case 0x00D7: return "x";
        case 0x00F7: return "/";
        case 0x2264: return "<=";
        case 0x2265: return ">=";
        case 0x2260: return "!=";
        case 0x00B1: return "+/-";
        case 0x2192: return "->";
        case 0x2190: return "<-";
        case 0x00B5: case 0x03BC: return "u";
        case 0x03A9: case 0x2126: return "Ohm";
        case 0x00B2: return "2";
        case 0x00B3: return "3";
        case 0x00B7: case 0x2022: return "*";
        case 0x00AB: return "<<";
        case 0x00BB: return ">>";
        case 0x00E6: return "ae";
        case 0x0153: return "oe";
        case 0x00DF: return "ss";
        default: break;
    }
    // Latin letters with accents: the letter.
    static const char* const latin1 = "AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";
    if (cp >= 0xC0 && cp <= 0xFF) return std::string(1, latin1[cp - 0xC0]);
    return std::string(original);  // nothing better: the font's placeholder
}

}  // namespace

std::string fit(std::string_view t, const lv_font_t* font) {
    bool ascii = true;
    for (char c : t) {
        if (static_cast<uint8_t>(c) >= 0x80) ascii = false;
    }
    if (ascii || !font) return std::string(t);
    std::string out;
    for (size_t i = 0; i < t.size();) {
        uint8_t c = static_cast<uint8_t>(t[i]);
        size_t n = c < 0x80 ? 1 : c >> 5 == 6 ? 2 : c >> 4 == 14 ? 3 : c >> 3 == 30 ? 4 : 1;
        if (i + n > t.size()) n = 1;
        uint32_t cp = n == 1 ? c : n == 2 ? c & 0x1F : n == 3 ? c & 0x0F : c & 0x07;
        for (size_t k = 1; k < n; k++) cp = (cp << 6) | (static_cast<uint8_t>(t[i + k]) & 0x3F);
        lv_font_glyph_dsc_t dsc;
        if (n == 1 || lv_font_get_glyph_dsc(font, &dsc, cp, 0)) {
            out.append(t.substr(i, n));
        } else {
            out += lookalike(cp, t.substr(i, n));
        }
        i += n;
    }
    return out;
}

Focus::Focus() : group_(lv_group_create()) {
    // Where the focus is, always: the theme outlines only what keys focused,
    // not what the UI focuses itself (a page's first control).
    lv_style_init(&outline_);
    lv_style_set_outline_width(&outline_, 2);
    lv_style_set_outline_color(&outline_, lv_palette_lighten(LV_PALETTE_ORANGE, 1));
    lv_style_set_outline_pad(&outline_, 1);
}

Focus::~Focus() {
    if (modal_) lv_group_delete(modal_);
    lv_group_delete(group_);
    lv_style_reset(&outline_);
}

void Focus::input(lv_indev_t* indev) {
    indev_ = indev;
    used_ = true;
    if (indev) lv_indev_set_group(indev, group_);
}

void Focus::outline(lv_obj_t* obj) { lv_obj_add_style(obj, &outline_, LV_STATE_FOCUSED); }

void Focus::add(lv_obj_t* obj) {
    if (!used_) return;
    lv_group_add_obj(group_, obj);
    lv_obj_set_scroll_on_focus(obj, true);
    outline(obj);
    if (!first_) first_ = obj;
}

void Focus::header(lv_obj_t* obj, bool shown) {
    if (!used_) return;
    if (shown) {
        lv_group_add_obj(group_, obj);
        outline(obj);
    } else {
        lv_group_remove_obj(obj);
    }
}

void Focus::first() {
    if (used_ && first_) lv_group_focus_obj(first_);
}

void Focus::clear() {
    lv_group_remove_all_objs(group_);
    first_ = nullptr;
}

void Focus::modal(lv_obj_t* const* objs, size_t n, bool editing) {
    if (!indev_) return;
    if (!modal_) modal_ = lv_group_create();
    lv_group_remove_all_objs(modal_);
    for (size_t i = 0; i < n; i++) {
        lv_group_add_obj(modal_, objs[i]);
        outline(objs[i]);
    }
    if (n) lv_group_focus_obj(objs[0]);
    lv_group_set_editing(modal_, editing);
    lv_indev_set_group(indev_, modal_);
}

void Focus::endModal() {
    if (!indev_) return;
    if (modal_) lv_group_remove_all_objs(modal_);
    lv_indev_set_group(indev_, group_);
}

void Focus::stopEditing() {
    if (!used_) return;
    lv_obj_t* f = lv_group_get_focused(group_);
    if (f && lv_obj_check_type(f, &lv_dropdown_class) && lv_dropdown_is_open(f)) lv_dropdown_close(f);
    lv_group_set_editing(group_, false);
}

Toasts::~Toasts() {
    if (box_) lv_obj_delete(box_);
}

void Toasts::create(lv_obj_t* layer, const lv_font_t* font) {
    font_ = font;
    box_ = lv_obj_create(layer);
    lv_obj_set_size(box_, LV_PCT(90), LV_SIZE_CONTENT);
    lv_obj_align(box_, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_pad_all(box_, 8, 0);
    lv_obj_set_scrollable(box_, false);
    lv_obj_set_clickable(box_, false);
    label_ = lv_label_create(box_);
    lv_obj_set_width(label_, LV_PCT(100));
    lv_label_set_long_mode(label_, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_hidden(box_, true);
}

void Toasts::show(const std::string& text, model::Toast kind) {
    if (!box_) return;
    lv_label_set_text(label_, fit(text, font_).c_str());
    lv_color_t c = kind == model::Toast::Ok      ? lv_palette_darken(LV_PALETTE_GREEN, 2)
                   : kind == model::Toast::Warn  ? lv_palette_darken(LV_PALETTE_AMBER, 3)
                   : kind == model::Toast::Error ? lv_palette_darken(LV_PALETTE_RED, 2)
                                                 : lv_palette_darken(LV_PALETTE_GREY, 3);
    lv_obj_set_style_bg_color(box_, c, 0);
    lv_obj_set_hidden(box_, false);
    until_ = lv_tick_get() + 3000;
}

void Toasts::hide() {
    lv_obj_set_hidden(box_, true);
    until_ = 0;
}

void Toasts::hide(const char* text) {
    if (box_ && strcmp(lv_label_get_text(label_), text) == 0) hide();
}

void Toasts::tick(uint32_t now) {
    if (box_ && until_ && static_cast<int32_t>(now - until_) >= 0) hide();
}

Question::~Question() {
    if (box_) lv_msgbox_close(box_);
}

void Question::ask(const std::string& text, const lv_font_t* font, std::function<void()> yes, std::function<void()> no) {
    if (box_) return;
    yes_ = std::move(yes);
    no_ = std::move(no);
    show(text, font, "Cancel", "OK");
}

void Question::tell(const std::string& text, const lv_font_t* font) {
    if (box_) return;
    show(text, font, "Close", nullptr);
    // A long one scrolls above its button.
    lv_obj_set_style_max_height(box_, LV_PCT(90), 0);
    lv_obj_set_style_max_height(lv_msgbox_get_content(box_), lv_display_get_vertical_resolution(lv_obj_get_display(box_)) / 2, 0);
}

void Question::show(const std::string& text, const lv_font_t* font, const char* no, const char* yes) {
    box_ = lv_msgbox_create(nullptr);
    lv_obj_set_style_max_width(box_, LV_PCT(96), 0);  // it is 260 pixels wide
    lv_msgbox_add_text(box_, fit(text, font).c_str());
    lv_obj_t* answers[2] = {lv_msgbox_add_footer_button(box_, no), yes ? lv_msgbox_add_footer_button(box_, yes) : nullptr};
    ok_ = answers[1];
    size_t n = yes ? 2 : 1;
    focus_.modal(answers, n, false);
    for (size_t i = 0; i < n; i++) lv_obj_add_event_cb(answers[i], onAnswer, LV_EVENT_CLICKED, this);
}

void Question::onAnswer(lv_event_t* e) {
    Question* q = static_cast<Question*>(lv_event_get_user_data(e));
    q->answer(lv_event_get_target_obj(e) == q->ok_);
}

void Question::answer(bool ok) {
    std::function<void()> then = std::move(ok ? yes_ : no_);
    drop();
    if (then) then();
}

void Question::drop() {
    if (!box_) return;
    lv_msgbox_close(box_);
    box_ = nullptr;
    yes_ = nullptr;
    no_ = nullptr;
    focus_.endModal();
}

void Keyboard::create(lv_obj_t* screen) {
    keys_ = lv_keyboard_create(screen);
    lv_obj_set_ignore_layout(keys_, true);
    lv_obj_set_hidden(keys_, true);
    lv_obj_set_size(keys_, LV_PCT(100), LV_PCT(50));
    lv_obj_align(keys_, LV_ALIGN_BOTTOM_MID, 0, 0);
}

void Keyboard::open(lv_obj_t* textarea, bool numeric) {
    field_ = textarea;
    focus_.modal(&keys_, 1, true);  // the encoder types on the keyboard
    lv_keyboard_set_textarea(keys_, textarea);
    lv_keyboard_set_mode(keys_, numeric ? LV_KEYBOARD_MODE_NUMBER : LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_set_hidden(keys_, false);
    lv_obj_move_foreground(keys_);
}

void Keyboard::cancel() {
    if (field_) lv_obj_send_event(field_, LV_EVENT_CANCEL, nullptr);
}

void Keyboard::close() {
    if (!field_) return;
    field_ = nullptr;
    focus_.endModal();
    focus_.stopEditing();  // the field is done
    lv_keyboard_set_textarea(keys_, nullptr);
    lv_obj_set_hidden(keys_, true);
}

LogBox::LogBox(const model::Item& item, lv_obj_t* box, const lv_font_t* font)
    : path_(item.path), toasts_(item.toast != model::Toast::None), most_(item.lines ? item.lines : 100), box_(box), font_(font) {}

void LogBox::append(const std::string& text) {
    constexpr size_t kLogBytes = 4096;  // a page's strings are in the same heap
    lines_.push_back(text);
    bytes_ += text.size();
    while (lines_.size() > most_ || (bytes_ > kLogBytes && lines_.size() > 1)) {
        bytes_ -= lines_.front().size();
        lines_.erase(lines_.begin());
    }
    draw();
}

void LogBox::clear() {
    lines_.clear();
    bytes_ = 0;
    lv_obj_clean(box_);
}

// A label per line: a wrapped label with LVGL's recolour breaks its lines
// wrong (the colour commands count as text when measuring), and a line's
// own label gives its colour exactly. The box scrolls, so only the last
// few are drawn; the rest are kept as strings for when the box grows.
void LogBox::draw() {
    bool atEnd = lv_obj_get_scroll_bottom(box_) <= 2;
    lv_obj_clean(box_);
    constexpr size_t kDrawn = 12;
    size_t from = lines_.size() > kDrawn ? lines_.size() - kDrawn : 0;
    for (size_t i = from; i < lines_.size(); i++) {
        const std::string& line = lines_[i];
        lv_obj_t* label = lv_label_create(box_);
        lv_obj_set_width(label, LV_PCT(100));
        lv_label_set_long_mode(label, LV_LABEL_LONG_MODE_WRAP);
#if LV_FONT_MONTSERRAT_12
        lv_obj_set_style_text_font(label, &lv_font_montserrat_12, 0);
#endif
        // ESP-IDF's levels (section 4): an error red, a warning amber.
        if (line.size() > 1 && line[0] == 'E' && line[1] == ' ') {
            lv_obj_set_style_text_color(label, lv_palette_main(LV_PALETTE_RED), 0);
        } else if (line.size() > 1 && line[0] == 'W' && line[1] == ' ') {
            lv_obj_set_style_text_color(label, lv_palette_main(LV_PALETTE_AMBER), 0);
        }
        lv_label_set_text(label, fit(line, font_).c_str());
    }
    if (atEnd) lv_obj_scroll_to_y(box_, LV_COORD_MAX, LV_ANIM_OFF);
}

}  // namespace lcd
}  // namespace tesserui

#endif
