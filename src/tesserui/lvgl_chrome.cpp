// What surrounds a page: the header, messages, toasts, questions, the
// keyboard, the focus of an encoder, styles and the font's look-alikes.
#include "tesserui/lvgl_internal.h"

#if __has_include(<lvgl.h>)

namespace tesserui {

void LvglUi::chrome() {
    if (!font_) font_ = LV_FONT_DEFAULT;
    int32_t shortSide = lv_display_get_horizontal_resolution(display_);
    if (lv_display_get_vertical_resolution(display_) < shortSide) shortSide = lv_display_get_vertical_resolution(display_);
    if (shortSide < 200) {
        // A 135x240 screen: everything tighter.
        m_.compact = true;
        m_.header = 24;
        m_.row = 24;
        m_.entry = 28;
        m_.listRow = 26;
        m_.pad = 3;
        m_.cardPad = 4;
        m_.button = 24;
        m_.fieldPad = 2;
        m_.chart = 40;
        m_.segmented = 28;
    }
    initStyles();
    lv_theme_t* theme = lv_theme_default_init(display_, lv_palette_main(LV_PALETTE_BLUE), lv_palette_main(LV_PALETTE_ORANGE),
                                              true, font_);
    lv_display_set_theme(display_, theme);
    screen_ = lv_display_get_screen_active(display_);
    lv_obj_clean(screen_);
    lv_obj_set_style_text_font(screen_, font_, 0);
    lv_obj_set_flex_flow(screen_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(screen_, 0, 0);
    lv_obj_set_style_pad_row(screen_, 0, 0);
    lv_obj_set_scrollable(screen_, false);

    header_ = lv_obj_create(screen_);
    lv_obj_set_size(header_, LV_PCT(100), m_.header);
    lv_obj_set_flex_flow(header_, LV_FLEX_FLOW_ROW);
    lv_obj_set_flex_align(header_, LV_FLEX_ALIGN_START, LV_FLEX_ALIGN_CENTER, LV_FLEX_ALIGN_CENTER);
    lv_obj_set_style_pad_hor(header_, 4, 0);
    lv_obj_set_style_pad_ver(header_, 0, 0);
    lv_obj_set_style_pad_column(header_, 6, 0);
    lv_obj_set_style_radius(header_, 0, 0);
    lv_obj_set_style_border_width(header_, 0, 0);
    lv_obj_set_scrollable(header_, false);

    backButton_ = lv_button_create(header_);
    lv_obj_set_size(backButton_, m_.compact ? 30 : 40, m_.header - 8);
    lv_obj_t* arrow = lv_label_create(backButton_);
    setLabel(arrow, LV_SYMBOL_LEFT);
    lv_obj_center(arrow);
    lv_obj_add_event_cb(backButton_, onChrome, LV_EVENT_CLICKED, this);
    lv_obj_set_hidden(backButton_, true);

    title_ = lv_label_create(header_);
    lv_obj_set_flex_grow(title_, 1);
    lv_label_set_long_mode(title_, LV_LABEL_LONG_MODE_DOTS);
#if LV_FONT_MONTSERRAT_16
    if (!m_.compact) lv_obj_set_style_text_font(title_, &lv_font_montserrat_16, 0);
#endif
    setLabel(title_, "");

    signIn_ = lv_button_create(header_);
    lv_obj_set_height(signIn_, m_.header - 8);
    lv_obj_set_style_pad_hor(signIn_, m_.compact ? 4 : 8, 0);
    lv_obj_set_style_pad_ver(signIn_, 0, 0);
    lv_obj_t* si = lv_label_create(signIn_);
    lv_obj_center(si);
    lv_obj_add_event_cb(signIn_, onChrome, LV_EVENT_CLICKED, this);
    lv_obj_set_hidden(signIn_, true);

    dot_ = lv_obj_create(header_);
    lv_obj_set_size(dot_, 10, 10);
    lv_obj_set_style_radius(dot_, LV_RADIUS_CIRCLE, 0);
    lv_obj_set_style_border_width(dot_, 0, 0);
    lv_obj_set_style_margin_right(dot_, 4, 0);
    connection(true);

    content_ = lv_obj_create(screen_);
    lv_obj_set_width(content_, LV_PCT(100));
    lv_obj_set_flex_grow(content_, 1);
    lv_obj_set_flex_flow(content_, LV_FLEX_FLOW_COLUMN);
    lv_obj_set_style_pad_all(content_, m_.pad, 0);
    lv_obj_set_style_pad_row(content_, m_.pad, 0);
    lv_obj_set_style_radius(content_, 0, 0);
    lv_obj_set_style_border_width(content_, 0, 0);
    lv_obj_set_scroll_dir(content_, LV_DIR_VER);

    keyboard_ = lv_keyboard_create(screen_);
    lv_obj_set_ignore_layout(keyboard_, true);
    lv_obj_set_hidden(keyboard_, true);
    lv_obj_set_size(keyboard_, LV_PCT(100), LV_PCT(50));
    lv_obj_align(keyboard_, LV_ALIGN_BOTTOM_MID, 0, 0);

    toast_ = lv_obj_create(lv_display_get_layer_top(display_));
    lv_obj_set_size(toast_, LV_PCT(90), LV_SIZE_CONTENT);
    lv_obj_align(toast_, LV_ALIGN_BOTTOM_MID, 0, -8);
    lv_obj_set_style_pad_all(toast_, 8, 0);
    lv_obj_set_scrollable(toast_, false);
    lv_obj_set_clickable(toast_, false);
    toastLabel_ = lv_label_create(toast_);
    lv_obj_set_width(toastLabel_, LV_PCT(100));
    lv_label_set_long_mode(toastLabel_, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_hidden(toast_, true);
}

// Text in the UI's font: characters it has no glyph for become their ASCII
// look-alikes (a minus sign, dashes, curly quotes, accented letters), so a
// device's "Jog −" doesn't show a box. A font that has them keeps them.
std::string LvglUi::fit(std::string_view t) const {
    bool ascii = true;
    for (char c : t) {
        if (static_cast<uint8_t>(c) >= 0x80) ascii = false;
    }
    if (ascii || !font_) return std::string(t);
    std::string out;
    for (size_t i = 0; i < t.size();) {
        uint8_t c = static_cast<uint8_t>(t[i]);
        size_t n = c < 0x80 ? 1 : c >> 5 == 6 ? 2 : c >> 4 == 14 ? 3 : c >> 3 == 30 ? 4 : 1;
        if (i + n > t.size()) n = 1;
        uint32_t cp = n == 1 ? c : n == 2 ? c & 0x1F : n == 3 ? c & 0x0F : c & 0x07;
        for (size_t k = 1; k < n; k++) cp = (cp << 6) | (static_cast<uint8_t>(t[i + k]) & 0x3F);
        lv_font_glyph_dsc_t dsc;
        if (n == 1 || lv_font_get_glyph_dsc(font_, &dsc, cp, 0)) {
            out.append(t.substr(i, n));
        } else {
            out += lookalike(cp, t.substr(i, n));
        }
        i += n;
    }
    return out;
}

std::string LvglUi::lookalike(uint32_t cp, std::string_view original) {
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

void LvglUi::setLabel(lv_obj_t* label, const char* text) {
    std::string t = fit(text ? text : "");
    lv_label_set_text(label, t.c_str());
}

// Into the page's group, once an encoder or a keypad uses it (group()): on
// a touchscreen alone, the group's focus would show a cursor in a field.
void LvglUi::focusable(lv_obj_t* obj) {
    if (!useGroup_) return;
    lv_group_add_obj(group_, obj);
    lv_obj_set_scroll_on_focus(obj, true);
    outline(obj);
    if (!firstFocus_) firstFocus_ = obj;
}

// Where the focus is, always: the theme outlines only what keys focused,
// not what the UI focuses itself (a page's first control).
void LvglUi::outline(lv_obj_t* obj) { lv_obj_add_style(obj, &outlineStyle_, LV_STATE_FOCUSED); }

void LvglUi::initStyles() {
    if (styled_) return;
    styled_ = true;
    for (lv_style_t* st : {&rowStyle_, &columnStyle_}) {
        lv_style_init(st);
        lv_style_set_width(st, LV_PCT(100));
        lv_style_set_height(st, LV_SIZE_CONTENT);
        lv_style_set_layout(st, LV_LAYOUT_FLEX);
        lv_style_set_flex_flow(st, st == &columnStyle_ ? LV_FLEX_FLOW_COLUMN : LV_FLEX_FLOW_ROW);
        lv_style_set_flex_main_place(st, LV_FLEX_ALIGN_START);
        lv_style_set_flex_cross_place(st, LV_FLEX_ALIGN_CENTER);
        lv_style_set_flex_track_place(st, LV_FLEX_ALIGN_CENTER);
        lv_style_set_pad_row(st, 4);
        lv_style_set_pad_column(st, 6);
    }
    lv_style_set_min_height(&rowStyle_, m_.row);
    // A list's element: a line under it.
    lv_style_init(&listRowStyle_);
    lv_style_set_min_height(&listRowStyle_, m_.listRow);
    lv_style_set_border_side(&listRowStyle_, LV_BORDER_SIDE_BOTTOM);
    lv_style_set_border_width(&listRowStyle_, 1);
    lv_style_set_border_color(&listRowStyle_, lv_palette_main(LV_PALETTE_GREY));
    lv_style_set_border_opa(&listRowStyle_, LV_OPA_30);
    // Its values after its name: dimmer, giving way to the name.
    lv_style_init(&summaryStyle_);
    lv_style_set_text_opa(&summaryStyle_, LV_OPA_70);
    lv_style_set_max_width(&summaryStyle_, LV_PCT(55));
    lv_style_init(&growStyle_);
    lv_style_set_flex_grow(&growStyle_, 1);
    lv_style_init(&outlineStyle_);
    lv_style_set_outline_width(&outlineStyle_, 2);
    lv_style_set_outline_color(&outlineStyle_, lv_palette_lighten(LV_PALETTE_ORANGE, 1));
    lv_style_set_outline_pad(&outlineStyle_, 1);
}

// The page's first control, rather than the back button.
void LvglUi::focusFirst() {
    if (useGroup_ && firstFocus_) lv_group_focus_obj(firstFocus_);
}

// A question's or the keyboard's controls, alone in the input's group
// until endModal(): the page behind can't take the focus.
void LvglUi::modal(lv_obj_t* const* objs, size_t n, bool editing) {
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

void LvglUi::endModal() {
    if (!indev_) return;
    if (modal_) lv_group_remove_all_objs(modal_);
    lv_indev_set_group(indev_, group_);
}

void LvglUi::escape() {
    if (msgbox_) {
        lv_msgbox_close(msgbox_);
        msgbox_ = nullptr;
        confirmed_ = nullptr;
        endModal();
        std::function<void()> no = std::move(declined_);
        declined_ = nullptr;
        if (no && confirmGen_ == gen_) no();
        return;
    }
    if (typing_ && typingArea_) {
        lv_obj_send_event(typingArea_, LV_EVENT_CANCEL, nullptr);  // as the keyboard's cancel key
        hideKeyboard();
        return;
    }
    if (useGroup_ && lv_group_get_editing(group_)) {
        lv_obj_t* f = lv_group_get_focused(group_);
        if (f && lv_obj_check_type(f, &lv_dropdown_class) && lv_dropdown_is_open(f)) lv_dropdown_close(f);
        lv_group_set_editing(group_, false);
        // A slider moved but not asked about yet (ui.confirm): back.
        for (auto& b : bound_) {
            if (b->unsent) restore(*b);
        }
        return;
    }
    back();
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

void LvglUi::onChrome(lv_event_t* e) {
    LvglUi* ui = static_cast<LvglUi*>(lv_event_get_user_data(e));
    lv_obj_t* target = lv_event_get_target_obj(e);
    if (target == ui->backButton_) {
        ui->back();
    } else if (target == ui->retry_) {
        ui->requestShow();
    } else if (target == ui->signIn_) {
        // The login action's fields and its button (TesserKIT hides it).
        NodeAuth* a = ui->authOf(ui->nodeRoot());
        if (!a || a->login.empty()) return;
        std::string root = ui->nodeRoot() == ui->root_ ? std::string() : ui->nodeRoot();
        Route r = Route::to(a->login, root);
        r.signIn = true;
        r.title = "Sign in";
        ui->route_.push_back(std::move(r));
        ui->requestShow();
    }
}

void LvglUi::setTitle(const std::string& title) {
    setLabel(title_, title.c_str());
    bool canGoBack = !route_.empty() && (menuShown_ || route_.size() > 1);
    if (useGroup_) {
        outline(backButton_);
        if (canGoBack) {
            lv_group_add_obj(group_, backButton_);
        } else {
            lv_group_remove_obj(backButton_);
        }
    }
    lv_obj_set_hidden(backButton_, !(canGoBack));
}

void LvglUi::message(const char* textToShow, bool retry) {
    lv_obj_t* l = lv_label_create(content_);
    lv_obj_set_width(l, LV_PCT(100));
    lv_label_set_long_mode(l, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_set_style_text_align(l, LV_TEXT_ALIGN_CENTER, 0);
    lv_obj_set_style_pad_top(l, 40, 0);
    setLabel(l, textToShow);
    retry_ = nullptr;
    if (retry) {
        retry_ = lv_button_create(content_);
        lv_obj_align(retry_, LV_ALIGN_CENTER, 0, 0);
        lv_obj_t* t = lv_label_create(retry_);
        setLabel(t, "Retry");
        lv_obj_add_event_cb(retry_, onChrome, LV_EVENT_CLICKED, this);
        focusable(retry_);
        focusFirst();
    }
}

void LvglUi::toast(const std::string& t, bool isError) {
    if (!toast_) return;
    setLabel(toastLabel_, t.c_str());
    lv_obj_set_style_bg_color(toast_, isError ? lv_palette_darken(LV_PALETTE_RED, 2) : lv_palette_darken(LV_PALETTE_GREY, 3), 0);
    lv_obj_set_hidden(toast_, false);
    toastUntil_ = lv_tick_get() + 3000;
}

void LvglUi::toast(const std::string& t, model::Toast kind) {
    toast(t, kind == model::Toast::Error);
    lv_color_t c = kind == model::Toast::Ok     ? lv_palette_darken(LV_PALETTE_GREEN, 2)
                   : kind == model::Toast::Warn ? lv_palette_darken(LV_PALETTE_AMBER, 3)
                   : kind == model::Toast::Error ? lv_palette_darken(LV_PALETTE_RED, 2)
                                                 : lv_palette_darken(LV_PALETTE_GREY, 3);
    lv_obj_set_style_bg_color(toast_, c, 0);
}

void LvglUi::error(const std::string& what, Status s, JsonVariantConst body) {
    if (s == Status::Timeout) connection(false);
    const char* msg = body["message"];
    std::string t = what.empty() ? std::string() : what + ": ";
    t += msg ? msg : tesser::toString(s);
    NodeAuth* a = authOf(nodeRoot());
    if (s == Status::Unauthorized && a && !a->login.empty()) t += " (sign in)";
    toast(t, true);
}

void LvglUi::connection(bool ok) {
    online_ = ok;
    lv_obj_set_style_bg_color(dot_, ok ? lv_palette_main(LV_PALETTE_GREEN) : lv_palette_main(LV_PALETTE_RED), 0);
}

void LvglUi::keyboard(Bound& b, lv_obj_t* textarea, bool numeric) {
    typing_ = &b;
    typingArea_ = textarea;
    lv_obj_t* keys = keyboard_;
    modal(&keys, 1, true);  // the encoder types on the keyboard
    lv_keyboard_set_textarea(keyboard_, textarea);
    lv_keyboard_set_mode(keyboard_, numeric ? LV_KEYBOARD_MODE_NUMBER : LV_KEYBOARD_MODE_TEXT_LOWER);
    lv_obj_set_hidden(keyboard_, false);
    lv_obj_move_foreground(keyboard_);
    // Room for the field above the keyboard.
    int32_t h = lv_display_get_vertical_resolution(display_);
    lv_obj_set_style_pad_bottom(content_, h / 2, 0);
    lv_obj_update_layout(content_);
    lv_obj_scroll_to_view_recursive(textarea, LV_ANIM_OFF);
}

void LvglUi::hideKeyboard() {
    bool was = typing_ != nullptr;
    typing_ = nullptr;
    typingArea_ = nullptr;
    if (!keyboard_) return;
    if (was) {
        endModal();
        if (useGroup_) lv_group_set_editing(group_, false);  // the field is done
    }
    lv_keyboard_set_textarea(keyboard_, nullptr);
    lv_obj_set_hidden(keyboard_, true);
    if (content_) lv_obj_set_style_pad_bottom(content_, m_.pad, 0);
}

// A question (ui.confirm) with Cancel and OK; `yes` runs on OK, on the same
// page only.
void LvglUi::ask(const std::string& question, std::function<void()> yes, std::function<void()> no) {
    if (msgbox_) return;  // one at a time
    confirmed_ = std::move(yes);
    declined_ = std::move(no);
    confirmGen_ = gen_;
    msgbox_ = lv_msgbox_create(nullptr);
    lv_msgbox_add_text(msgbox_, fit(question).c_str());
    lv_obj_t* cancel = lv_msgbox_add_footer_button(msgbox_, "Cancel");
    confirmOk_ = lv_msgbox_add_footer_button(msgbox_, "OK");
    lv_obj_t* answers[2] = {cancel, confirmOk_};
    modal(answers, 2, false);
    auto onAnswer = [](lv_event_t* e) {
        LvglUi* ui = static_cast<LvglUi*>(lv_event_get_user_data(e));
        bool ok = lv_event_get_target_obj(e) == ui->confirmOk_;
        lv_msgbox_close(ui->msgbox_);
        ui->msgbox_ = nullptr;
        ui->endModal();
        std::function<void()> then = std::move(ok ? ui->confirmed_ : ui->declined_);
        ui->confirmed_ = nullptr;
        ui->declined_ = nullptr;
        if (then && ui->confirmGen_ == ui->gen_) then();
    };
    lv_obj_add_event_cb(cancel, onAnswer, LV_EVENT_CLICKED, this);
    lv_obj_add_event_cb(confirmOk_, onAnswer, LV_EVENT_CLICKED, this);
}

}  // namespace tesserui

#endif
